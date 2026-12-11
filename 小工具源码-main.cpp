// LG UltraFine 自动亮度小工具
// 读取显示器环境光传感器 (VID_043E, PID_9A63/9A40/9A70, MI_02) 的 HID 输入报告,
// 通过亮度接口 (MI_01) 的 HID Feature Report 调节背光 (原始值 400..54000)。
// 传感器接口需要先装 Apple 的 AppleDisplayNull64 空驱动才能被打开。
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <setupapi.h>
extern "C" {
#include <hidsdi.h> // MinGW 的 hidsdi.h 缺 extern "C"，须包一层，否则链接不到 hid.lib
}
#include <string>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include "resource.h"

static const wchar_t* APP_NAME = L"LG UltraFine 自动亮度";
static const int RAW_MIN = 400;
static const int RAW_MAX = 54000;

enum {
    IDC_STATUS = 1001, IDC_LUX, IDC_CUR,
    IDC_AUTO, IDC_STARTUP,
    IDC_OFFSET, IDC_OFFSET_VAL,
    IDC_MINB, IDC_MINB_VAL,
    IDC_MAXB, IDC_MAXB_VAL,
    IDC_MANUAL, IDC_MANUAL_VAL,
    IDC_RESCAN, IDC_LOG, IDC_HIDE
};
static const UINT WM_TRAY = WM_APP + 1;

static HWND g_hwnd = nullptr;
static HANDLE g_bright = INVALID_HANDLE_VALUE; // MI_01
static HANDLE g_als = INVALID_HANDLE_VALUE;    // MI_02
static USHORT g_brightFeatureLen = 0;
static USHORT g_alsInputLen = 0;
static bool g_auto = true;
static int g_offset = 0;      // -30..30
static int g_minPct = 10;
static int g_maxPct = 100;
static double g_luxSmooth = -1;
static int g_lastLux = -1;
static int g_curRaw = -1;
static int g_lastSetPct = -1;
static DWORD g_lastSetTick = 0;
static DWORD g_lastScanTick = 0;
static std::wstring g_lastAlsHex;
static NOTIFYICONDATAW g_nid = {};

static std::wstring AppDataDir() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    std::wstring dir = (n && n < MAX_PATH) ? buf : L".";
    dir += L"\\LGUltraFineAutoBrightness";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}
static std::wstring IniPath() { return AppDataDir() + L"\\settings.ini"; }
static std::wstring LogPath() { return AppDataDir() + L"\\log.txt"; }

static void Log(const std::wstring& msg) {
    HANDLE f = CreateFileW(LogPath().c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER sz; if (GetFileSizeEx(f, &sz) && sz.QuadPart > 1024 * 1024) {
        CloseHandle(f);
        f = CreateFileW(LogPath().c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
    }
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t head[64];
    swprintf(head, 64, L"[%04d-%02d-%02d %02d:%02d:%02d] ", st.wYear, st.wMonth, st.wDay,
             st.wHour, st.wMinute, st.wSecond);
    std::wstring line = std::wstring(head) + msg + L"\r\n";
    int bytes = WideCharToMultiByte(CP_UTF8, 0, line.c_str(), (int)line.size(), nullptr, 0, nullptr, nullptr);
    std::string utf8(bytes, 0);
    WideCharToMultiByte(CP_UTF8, 0, line.c_str(), (int)line.size(), &utf8[0], bytes, nullptr, nullptr);
    DWORD written; WriteFile(f, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
    CloseHandle(f);
}

static std::wstring ToLower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}
static std::wstring HexDump(const unsigned char* p, size_t n) {
    std::wstring out; wchar_t b[8];
    for (size_t i = 0; i < n; i++) { swprintf(b, 8, L"%02X ", p[i]); out += b; }
    return out;
}

// 枚举 HID 设备, 找 LG UltraFine 的亮度接口和环境光接口
static bool FindDevices() {
    if (g_bright != INVALID_HANDLE_VALUE) { CloseHandle(g_bright); g_bright = INVALID_HANDLE_VALUE; }
    if (g_als != INVALID_HANDLE_VALUE) { CloseHandle(g_als); g_als = INVALID_HANDLE_VALUE; }

    GUID hidGuid; HidD_GetHidGuid(&hidGuid);
    HDEVINFO devs = SetupDiGetClassDevsW(&hidGuid, nullptr, nullptr,
                                         DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devs == INVALID_HANDLE_VALUE) return false;

    SP_DEVICE_INTERFACE_DATA ifData = { sizeof(ifData) };
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(devs, nullptr, &hidGuid, i, &ifData); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(devs, &ifData, nullptr, 0, &need, nullptr);
        if (!need) continue;
        std::vector<unsigned char> buf(need);
        auto* detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)buf.data();
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(devs, &ifData, detail, need, nullptr, nullptr))
            continue;
        std::wstring path = ToLower(detail->DevicePath);
        bool isLG = path.find(L"vid_043e") != std::wstring::npos &&
                    (path.find(L"pid_9a63") != std::wstring::npos ||
                     path.find(L"pid_9a40") != std::wstring::npos ||
                     path.find(L"pid_9a70") != std::wstring::npos);
        if (!isLG) continue;
        if (path.find(L"&col") != std::wstring::npos) continue; // 跳过子集合

        HANDLE h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            Log(L"打开设备失败 err=" + std::to_wstring(GetLastError()) + L" path=" + path);
            continue;
        }
        PHIDP_PREPARSED_DATA pp = nullptr;
        HIDP_CAPS caps = {};
        if (HidD_GetPreparsedData(h, &pp)) {
            HidP_GetCaps(pp, &caps);
            HidD_FreePreparsedData(pp);
        }
        Log(L"发现 LG HID 接口 usagePage=0x" + HexDump((unsigned char*)&caps.UsagePage, 2) +
            L" usage=0x" + HexDump((unsigned char*)&caps.Usage, 2) +
            L" inputLen=" + std::to_wstring(caps.InputReportByteLength) +
            L" featureLen=" + std::to_wstring(caps.FeatureReportByteLength) +
            L" path=" + path);

        bool mi01 = path.find(L"mi_01") != std::wstring::npos;
        bool mi02 = path.find(L"mi_02") != std::wstring::npos;
        if ((mi01 || caps.UsagePage == 0x80) && g_bright == INVALID_HANDLE_VALUE) {
            g_bright = h; g_brightFeatureLen = caps.FeatureReportByteLength;
        } else if ((mi02 || caps.UsagePage == 0x20) && g_als == INVALID_HANDLE_VALUE) {
            g_als = h; g_alsInputLen = caps.InputReportByteLength;
        } else {
            CloseHandle(h);
        }
    }
    SetupDiDestroyDeviceInfoList(devs);
    Log(std::wstring(L"扫描结果: 亮度接口=") + (g_bright != INVALID_HANDLE_VALUE ? L"已连接" : L"未找到") +
        L", 环境光传感器=" + (g_als != INVALID_HANDLE_VALUE ? L"已连接" : L"未找到"));
    return g_bright != INVALID_HANDLE_VALUE || g_als != INVALID_HANDLE_VALUE;
}

static int RawToPct(int raw) {
    if (raw < RAW_MIN) raw = RAW_MIN;
    if (raw > RAW_MAX) raw = RAW_MAX;
    return (int)std::lround((raw - RAW_MIN) * 100.0 / (RAW_MAX - RAW_MIN));
}
static int PctToRaw(int pct) {
    pct = std::max(0, std::min(100, pct));
    return RAW_MIN + (int)std::lround(pct * (RAW_MAX - RAW_MIN) / 100.0);
}

static bool GetBrightnessRaw(int& raw) {
    if (g_bright == INVALID_HANDLE_VALUE || g_brightFeatureLen < 5) return false;
    std::vector<unsigned char> buf(g_brightFeatureLen, 0);
    buf[0] = 0;
    if (!HidD_GetFeature(g_bright, buf.data(), (ULONG)buf.size())) return false;
    raw = (int)(buf[1] | (buf[2] << 8) | (buf[3] << 16) | ((unsigned)buf[4] << 24));
    return raw >= 0 && raw <= RAW_MAX * 2;
}

static bool SetBrightnessPct(int pct, int durationMs = 600) {
    if (g_bright == INVALID_HANDLE_VALUE || g_brightFeatureLen < 7) return false;
    int raw = PctToRaw(pct);
    std::vector<unsigned char> buf(g_brightFeatureLen, 0);
    buf[0] = 0;
    buf[1] = raw & 0xFF; buf[2] = (raw >> 8) & 0xFF;
    buf[3] = (raw >> 16) & 0xFF; buf[4] = (raw >> 24) & 0xFF;
    buf[5] = durationMs & 0xFF; buf[6] = (durationMs >> 8) & 0xFF;
    if (!HidD_SetFeature(g_bright, buf.data(), (ULONG)buf.size())) {
        Log(L"设置亮度失败 err=" + std::to_wstring(GetLastError()));
        return false;
    }
    g_curRaw = raw; g_lastSetPct = pct; g_lastSetTick = GetTickCount();
    return true;
}

// 读环境光: 输入报告 = [报告ID][事件 2字节][照度 lux 4字节小端]
static bool ReadLux(int& lux) {
    if (g_als == INVALID_HANDLE_VALUE || g_alsInputLen < 6) return false;
    std::vector<unsigned char> buf(g_alsInputLen, 0);
    buf[0] = 0;
    if (!HidD_GetInputReport(g_als, buf.data(), (ULONG)buf.size())) return false;
    std::wstring hex = HexDump(buf.data(), buf.size());
    if (hex != g_lastAlsHex) { Log(L"环境光原始报告: " + hex); g_lastAlsHex = hex; }
    size_t off = (buf.size() >= 7) ? 3 : 2;
    lux = (int)(buf[off] | (buf[off + 1] << 8) | (buf[off + 2] << 16) |
                ((unsigned)buf[off + 3] << 24));
    return lux >= 0 && lux < 200000;
}

static int TargetPct(double lux) {
    double pct = 12.0 + 24.0 * std::log10(lux + 1.0) + g_offset;
    pct = std::max((double)g_minPct, std::min((double)g_maxPct, pct));
    return (int)std::lround(pct);
}

static void SetText(int id, const std::wstring& s) {
    SetWindowTextW(GetDlgItem(g_hwnd, id), s.c_str());
}

static void SaveSettings() {
    std::wstring ini = IniPath();
    auto put = [&](const wchar_t* k, int v) {
        WritePrivateProfileStringW(L"settings", k, std::to_wstring(v).c_str(), ini.c_str());
    };
    put(L"auto", g_auto ? 1 : 0); put(L"offset", g_offset);
    put(L"minPct", g_minPct); put(L"maxPct", g_maxPct);
}
static void LoadSettings() {
    std::wstring ini = IniPath();
    g_auto = GetPrivateProfileIntW(L"settings", L"auto", 1, ini.c_str()) != 0;
    g_offset = GetPrivateProfileIntW(L"settings", L"offset", 0, ini.c_str());
    g_minPct = GetPrivateProfileIntW(L"settings", L"minPct", 10, ini.c_str());
    g_maxPct = GetPrivateProfileIntW(L"settings", L"maxPct", 100, ini.c_str());
    g_offset = std::max(-30, std::min(30, g_offset));
    g_minPct = std::max(0, std::min(90, g_minPct));
    g_maxPct = std::max(10, std::min(100, g_maxPct));
}

static bool GetStartup() {
    HKEY key; bool on = false;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_READ, &key) == ERROR_SUCCESS) {
        on = RegQueryValueExW(key, L"LGUltraFineAutoBrightness", nullptr, nullptr,
                              nullptr, nullptr) == ERROR_SUCCESS;
        RegCloseKey(key);
    }
    return on;
}
static void SetStartup(bool on) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_WRITE, &key) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --tray";
        RegSetValueExW(key, L"LGUltraFineAutoBrightness", 0, REG_SZ,
                       (const BYTE*)cmd.c_str(), (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, L"LGUltraFineAutoBrightness");
    }
    RegCloseKey(key);
}

static void RefreshLabels() {
    SetText(IDC_OFFSET_VAL, std::to_wstring(g_offset));
    SetText(IDC_MINB_VAL, std::to_wstring(g_minPct) + L"%");
    SetText(IDC_MAXB_VAL, std::to_wstring(g_maxPct) + L"%");
    if (g_curRaw >= 0) {
        SetText(IDC_CUR, L"当前亮度: " + std::to_wstring(RawToPct(g_curRaw)) + L"%");
        SetText(IDC_MANUAL_VAL, std::to_wstring(RawToPct(g_curRaw)) + L"%");
    }
}

static void Poll() {
    DWORD now = GetTickCount();
    if ((g_bright == INVALID_HANDLE_VALUE || g_als == INVALID_HANDLE_VALUE) &&
        now - g_lastScanTick > 3000) {
        g_lastScanTick = now;
        FindDevices();
    }
    std::wstring status;
    status += (g_bright != INVALID_HANDLE_VALUE) ? L"亮度接口: 已连接   " : L"亮度接口: 未找到   ";
    status += (g_als != INVALID_HANDLE_VALUE) ? L"环境光传感器: 已连接" : L"环境光传感器: 未找到 (先装驱动)";
    SetText(IDC_STATUS, status);

    int raw;
    if (GetBrightnessRaw(raw)) g_curRaw = raw;

    int lux;
    if (ReadLux(lux)) {
        g_lastLux = lux;
        if (g_luxSmooth < 0) g_luxSmooth = lux;
        else g_luxSmooth = g_luxSmooth * 0.7 + lux * 0.3;
        SetText(IDC_LUX, L"环境光: " + std::to_wstring(lux) + L" lux");
        if (g_auto && g_bright != INVALID_HANDLE_VALUE) {
            int target = TargetPct(g_luxSmooth);
            int curPct = (g_curRaw >= 0) ? RawToPct(g_curRaw) : -1;
            if (curPct >= 0 && std::abs(target - curPct) >= 2 &&
                now - g_lastSetTick > 1500) {
                int step = std::max(-4, std::min(4, target - curPct));
                if (SetBrightnessPct(curPct + step))
                    Log(L"自动调节: lux=" + std::to_wstring(lux) +
                        L" 目标=" + std::to_wstring(target) + L"% 设为=" +
                        std::to_wstring(curPct + step) + L"%");
            }
        }
    } else if (g_als != INVALID_HANDLE_VALUE) {
        SetText(IDC_LUX, L"环境光: 读取失败 (看日志)");
    } else {
        SetText(IDC_LUX, L"环境光: --");
    }
    RefreshLabels();
}

static HWND AddLabel(HWND parent, const wchar_t* text, int x, int y, int w, int id = -1) {
    return CreateWindowW(L"STATIC", text, WS_CHILD | WS_VISIBLE, x, y, w, 22,
                         parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
}
static HWND AddCheck(HWND parent, const wchar_t* text, int x, int y, int w, int id, bool checked) {
    HWND h = CreateWindowW(L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                           x, y, w, 24, parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
    Button_SetCheck(h, checked ? BST_CHECKED : BST_UNCHECKED);
    return h;
}
static HWND AddTrack(HWND parent, int x, int y, int w, int id, int lo, int hi, int val) {
    HWND h = CreateWindowW(TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | TBS_HORZ,
                           x, y, w, 28, parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageW(h, TBM_SETRANGE, TRUE, MAKELONG(lo, hi));
    SendMessageW(h, TBM_SETPOS, TRUE, val);
    return h;
}
static HWND AddButton(HWND parent, const wchar_t* text, int x, int y, int w, int id) {
    return CreateWindowW(L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                         x, y, w, 30, parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
}

static void AddTray() {
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APPICON));
    wcscpy_s(g_nid.szTip, APP_NAME);
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_hwnd = hwnd;
        HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        auto setFont = [&](HWND h) { SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE); };
        int y = 14;
        setFont(AddLabel(hwnd, L"", 16, y, 430, IDC_STATUS)); y += 26;
        setFont(AddLabel(hwnd, L"环境光: --", 16, y, 210, IDC_LUX));
        setFont(AddLabel(hwnd, L"当前亮度: --", 240, y, 200, IDC_CUR)); y += 34;
        setFont(AddCheck(hwnd, L"自动调节亮度", 16, y, 160, IDC_AUTO, g_auto));
        setFont(AddCheck(hwnd, L"开机自动启动", 200, y, 160, IDC_STARTUP, GetStartup())); y += 38;
        setFont(AddLabel(hwnd, L"亮度偏好 (负=更暗, 正=更亮)", 16, y, 260));
        setFont(AddLabel(hwnd, L"0", 400, y, 40, IDC_OFFSET_VAL)); y += 24;
        AddTrack(hwnd, 16, y, 420, IDC_OFFSET, -30, 30, g_offset); y += 38;
        setFont(AddLabel(hwnd, L"自动亮度下限", 16, y, 160));
        setFont(AddLabel(hwnd, L"", 400, y, 40, IDC_MINB_VAL)); y += 24;
        AddTrack(hwnd, 16, y, 420, IDC_MINB, 0, 90, g_minPct); y += 38;
        setFont(AddLabel(hwnd, L"自动亮度上限", 16, y, 160));
        setFont(AddLabel(hwnd, L"", 400, y, 40, IDC_MAXB_VAL)); y += 24;
        AddTrack(hwnd, 16, y, 420, IDC_MAXB, 10, 100, g_maxPct); y += 38;
        setFont(AddLabel(hwnd, L"手动亮度 (拖动会关闭自动)", 16, y, 260));
        setFont(AddLabel(hwnd, L"", 400, y, 40, IDC_MANUAL_VAL)); y += 24;
        AddTrack(hwnd, 16, y, 420, IDC_MANUAL, 0, 100, 50); y += 44;
        setFont(AddButton(hwnd, L"重新检测设备", 16, y, 130, IDC_RESCAN));
        setFont(AddButton(hwnd, L"打开日志文件夹", 156, y, 140, IDC_LOG));
        setFont(AddButton(hwnd, L"隐藏到托盘", 306, y, 130, IDC_HIDE));
        AddTray();
        FindDevices();
        int raw; if (GetBrightnessRaw(raw)) {
            g_curRaw = raw;
            SendMessageW(GetDlgItem(hwnd, IDC_MANUAL), TBM_SETPOS, TRUE, RawToPct(raw));
        }
        RefreshLabels();
        SetTimer(hwnd, 1, 500, nullptr);
        return 0;
    }
    case WM_TIMER:
        Poll();
        return 0;
    case WM_HSCROLL: {
        HWND ctrl = (HWND)lp;
        int id = GetDlgCtrlID(ctrl);
        int pos = (int)SendMessageW(ctrl, TBM_GETPOS, 0, 0);
        if (id == IDC_OFFSET) { g_offset = pos; SaveSettings(); }
        else if (id == IDC_MINB) { g_minPct = pos; if (g_maxPct < g_minPct + 5) g_maxPct = g_minPct + 5; SaveSettings(); }
        else if (id == IDC_MAXB) { g_maxPct = pos; if (g_minPct > g_maxPct - 5) g_minPct = g_maxPct - 5; SaveSettings(); }
        else if (id == IDC_MANUAL) {
            if (g_auto) {
                g_auto = false;
                Button_SetCheck(GetDlgItem(hwnd, IDC_AUTO), BST_UNCHECKED);
                SaveSettings();
            }
            SetBrightnessPct(pos, 200);
        }
        RefreshLabels();
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == IDC_AUTO) {
            g_auto = Button_GetCheck(GetDlgItem(hwnd, IDC_AUTO)) == BST_CHECKED;
            SaveSettings();
            Log(std::wstring(L"自动调节: ") + (g_auto ? L"开" : L"关"));
        } else if (id == IDC_STARTUP) {
            SetStartup(Button_GetCheck(GetDlgItem(hwnd, IDC_STARTUP)) == BST_CHECKED);
        } else if (id == IDC_RESCAN) {
            g_lastScanTick = 0; FindDevices(); Poll();
        } else if (id == IDC_LOG) {
            ShellExecuteW(hwnd, L"open", AppDataDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (id == IDC_HIDE) {
            ShowWindow(hwnd, SW_HIDE);
        }
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_MINIMIZE) { ShowWindow(hwnd, SW_HIDE); return 0; }
        break;
    case WM_TRAY:
        if (lp == WM_LBUTTONDBLCLK) {
            ShowWindow(hwnd, SW_SHOW); SetForegroundWindow(hwnd);
        } else if (lp == WM_RBUTTONUP) {
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, 1, L"打开窗口");
            AppendMenuW(menu, MF_STRING, 2, L"退出");
            POINT pt; GetCursorPos(&pt);
            SetForegroundWindow(hwnd);
            int cmd = TrackPopupMenu(menu, TPM_RETURNCMD, pt.x, pt.y, 0, hwnd, nullptr);
            DestroyMenu(menu);
            if (cmd == 1) { ShowWindow(hwnd, SW_SHOW); SetForegroundWindow(hwnd); }
            else if (cmd == 2) DestroyWindow(hwnd);
        }
        return 0;
    case WM_DESTROY:
        SaveSettings();
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR cmdLine, int show) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"LGUltraFineAutoBrightnessSingle");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    (void)mutex;
    LoadSettings();
    Log(L"程序启动");
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);

    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APPICON));
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"LGUltraFineAutoBrightnessWnd";
    RegisterClassW(&wc);

    bool startTray = cmdLine && wcsstr(cmdLine, L"--tray") != nullptr;
    HWND hwnd = CreateWindowW(wc.lpszClassName, APP_NAME,
                              WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                              CW_USEDEFAULT, CW_USEDEFAULT, 470, 560,
                              nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;
    ShowWindow(hwnd, startTray ? SW_HIDE : show);
    UpdateWindow(hwnd);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
