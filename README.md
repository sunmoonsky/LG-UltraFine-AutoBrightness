# LG UltraFine 自动亮度 (Windows 11)

让 LG UltraFine 24MD4KL 显示器的环境光传感器在 Windows 上真正工作：根据环境光自动调节亮度。

![icon](app.ico)

## 原理

- 显示器的环境光传感器是 HID 接口 `VID_043E&PID_9A40&MI_02`，Windows 自带驱动启动不了它（设备管理器里感叹号）。
- Apple 的 Boot Camp 里有一个空驱动 `AppleDisplayNull64`，正好支持这个硬件 ID。装上后传感器接口能启动，程序可以读它的光线数据（lux）。
- 亮度接口 `MI_01` 用 HID Feature Report 写背光值（400..54000）。
- 小工具每 0.5 秒读一次环境光，按对数曲线算目标亮度，平滑调节。

## 安装步骤

1. 双击 `1-安装传感器驱动.bat`
   - 会请求管理员权限，不需要联网。
   - 驱动 `AppleDisplayNull64` 已从 Apple 官方 Boot Camp 6.1.17 更新包（928MB）中提取好，就在 `AppleDisplayNull64` 文件夹里（只有 .inf + .cat 两个文件）。脚本会核对硬件 ID 和驱动签名，通过才安装。
   - 装完自动启动小工具。如果设备管理器里感叹号还在，重启一次电脑。
2. 以后直接双击 `LG-UltraFine-自动亮度.exe` 就行，不用再装驱动。
   - 窗口里能看到环境光 lux 和当前亮度。
   - 「亮度偏好」滑杆调整体明暗，「下限/上限」限制自动调节范围。
   - 拖「手动亮度」会关闭自动。
   - 可以勾「开机自动启动」，最小化会隐藏到托盘，双击托盘图标恢复。

## 编译

需要 Windows SDK（MSVC）或 MinGW-w64。

**MSVC（在 Visual Studio 开发者命令提示符里）：**

```bat
build.bat
```

**MinGW-w64（Linux 交叉编译）：**

```bash
x86_64-w64-mingw32-windres app.rc -O coff -o app.res
x86_64-w64-mingw32-g++ -O2 -mwindows -municode -static-libgcc -static-libstdc++ \
  -o "LG-UltraFine-自动亮度.exe" "小工具源码-main.cpp" app.res \
  -lsetupapi -lhid -lhidparse -lcomctl32 -lshell32 -ladvapi32
```

注意：MinGW 的 `hidsdi.h` 缺 `extern "C"`，源码里已把 `#include <hidsdi.h>` 包在 `extern "C" {}` 里，MSVC 下同样能编。

图标在 `app.ico`（16/32/48/256 四档），由 `app.rc` + `resource.h`（`IDI_APPICON`）引入，窗口标题栏和托盘都用它。

## 注意

- 驱动来自 Apple 官方包，目录文件由 Microsoft 硬件兼容发布者签名，但 Apple 只保证它在 Mac 的 Boot Camp 里用；在普通 PC 上是社区验证过的用法，不是 Apple 官方支持的场景。
- 小工具是新写的，协议按 HID 描述符和已有公开资料实现。第一次运行请看窗口里 lux 数值是否随环境光变化（用手遮住显示器边框上的传感器试试）。
- 如果 lux 一直是 0 或读不到，点「打开日志文件夹」，把 `log.txt` 发回来。
- 那个「未知 USB 设备（描述符请求失败）」跟这个无关，装这个驱动不会影响它。
- 设置和日志在 `%APPDATA%\LGUltraFineAutoBrightness\`。

## 卸载

- 小工具：直接删文件夹，并在窗口里取消「开机自动启动」（或删注册表 Run 里的 LGUltraFineAutoBrightness）。
- 驱动：双击 `卸载传感器驱动.bat`，重启后传感器恢复感叹号状态。

## License

MIT License。驱动文件（`AppleDisplayNull64/`）版权归 Apple 所有，仅随本项目分发以便安装。
