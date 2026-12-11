# LG UltraFine 环境光传感器驱动安装脚本 (离线版)
# 驱动 AppleDisplayNull64 已从 Apple 官方 Boot Camp 6.1.17 包中提取好,
# 就在本文件夹的 AppleDisplayNull64 子文件夹里, 不需要联网下载。
$ErrorActionPreference = 'Stop'
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$DriverDir = Join-Path $ScriptDir 'AppleDisplayNull64'
$Inf = Join-Path $DriverDir 'AppleDisplayNull64.inf'
$Cat = Join-Path $DriverDir 'AppleDisplayNull64.cat'

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Write-Host '需要管理员权限, 正在请求提权...'
    Start-Process powershell.exe -Verb RunAs -ArgumentList @(
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$($MyInvocation.MyCommand.Path)`"")
    exit
}

try {
    if (-not (Test-Path $Inf)) { throw "找不到驱动文件: $Inf (请确认解压完整)" }
    $infText = Get-Content $Inf -Raw
    if ($infText -notmatch 'VID_043E&PID_9A40&MI_02') {
        throw '驱动 INF 里没有这台显示器的硬件 ID (VID_043E&PID_9A40&MI_02), 已中止。'
    }
    Write-Host 'INF 硬件 ID 核对 OK: HID\VID_043E&PID_9A40&MI_02'

    $sig = Get-AuthenticodeSignature -FilePath $Cat
    Write-Host ('驱动目录签名状态: ' + $sig.Status)
    Write-Host ('签名者: ' + $sig.SignerCertificate.Subject)
    if ($sig.Status -ne 'Valid') { throw '驱动签名校验失败, 已中止。' }

    Write-Host '安装驱动 (pnputil)...'
    $out = & pnputil.exe /add-driver $Inf /install 2>&1
    $out | ForEach-Object { Write-Host $_ }

    Start-Sleep -Seconds 2
    $dev = Get-PnpDevice -ErrorAction SilentlyContinue |
        Where-Object { $_.InstanceId -match 'VID_043E&PID_9A40&MI_02' }
    if ($dev) {
        Write-Host ''
        Write-Host ('传感器设备状态: ' + $dev.Status + ' / ' + $dev.FriendlyName)
        if ($dev.Status -eq 'OK') {
            Write-Host '驱动安装成功, 感叹号应该已经消失。'
        } else {
            Write-Host '设备状态还不是 OK, 可以重启电脑后再看设备管理器。'
        }
    } else {
        Write-Host '没找到传感器设备, 请确认显示器的 USB 数据线已接好, 然后重启再看。'
    }

    $app = Join-Path $ScriptDir 'LG-UltraFine-自动亮度.exe'
    if (Test-Path $app) {
        Write-Host '启动自动亮度小工具...'
        Start-Process $app
    }
} catch {
    Write-Host ''
    Write-Host ('出错: ' + $_.Exception.Message) -ForegroundColor Red
}
Write-Host ''
Read-Host '按回车关闭窗口'
