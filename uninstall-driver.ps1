# 卸载 AppleDisplayNull64 传感器驱动 (卸载后环境光传感器感叹号会回来)
$ErrorActionPreference = 'Stop'
$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Start-Process powershell.exe -Verb RunAs -ArgumentList @(
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$($MyInvocation.MyCommand.Path)`"")
    exit
}
try {
    $text = (& pnputil.exe /enum-drivers) -join "`n"
    $blocks = $text -split "`r?`n`r?`n"
    $found = $false
    foreach ($b in $blocks) {
        if ($b -match 'AppleDisplayNull64\.inf' -and $b -match '(oem\d+\.inf)') {
            $oem = $Matches[1]
            Write-Host "卸载驱动包 $oem ..."
            & pnputil.exe /delete-driver $oem /uninstall /force
            $found = $true
        }
    }
    if (-not $found) { Write-Host '没有找到已安装的 AppleDisplayNull64 驱动包。' }
    else { Write-Host '卸载完成。重启后传感器会恢复成带感叹号的状态。' }
} catch {
    Write-Host ('出错: ' + $_.Exception.Message) -ForegroundColor Red
}
Read-Host '按回车关闭窗口'
