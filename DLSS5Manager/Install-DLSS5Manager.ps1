param(
    [switch]$DesktopShortcut
)

$ErrorActionPreference = "Stop"
$sourceRoot = Split-Path -Parent $PSCommandPath
$installRoot = Join-Path $env:LOCALAPPDATA "DLSS5Manager"
New-Item -ItemType Directory -Force -Path $installRoot | Out-Null
Copy-Item -LiteralPath (Join-Path $sourceRoot "DLSS5Manager.exe") -Destination (Join-Path $installRoot "DLSS5Manager.exe") -Force
if (Test-Path (Join-Path $sourceRoot "web")) {
    Copy-Item -LiteralPath (Join-Path $sourceRoot "web") -Destination $installRoot -Recurse -Force
}
if (Test-Path (Join-Path $sourceRoot "manager.json")) {
    Copy-Item -LiteralPath (Join-Path $sourceRoot "manager.json") -Destination (Join-Path $installRoot "manager.json") -Force
}
if (Test-Path (Join-Path $sourceRoot "packages")) {
    Copy-Item -LiteralPath (Join-Path $sourceRoot "packages") -Destination $installRoot -Recurse -Force
}

$startMenu = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs"
$shortcutPath = Join-Path $startMenu "DLSS5 Manager.lnk"
$wsh = New-Object -ComObject WScript.Shell
$shortcut = $wsh.CreateShortcut($shortcutPath)
$shortcut.TargetPath = Join-Path $installRoot "DLSS5Manager.exe"
$shortcut.WorkingDirectory = $installRoot
$shortcut.Description = "管理多个游戏的 OptiScaler / DLSS 5 Neural Rendering 安装"
$shortcut.Save()

if ($DesktopShortcut) {
    $desktopShortcutPath = Join-Path ([Environment]::GetFolderPath("Desktop")) "DLSS5 Manager.lnk"
    $desktopShortcut = $wsh.CreateShortcut($desktopShortcutPath)
    $desktopShortcut.TargetPath = Join-Path $installRoot "DLSS5Manager.exe"
    $desktopShortcut.WorkingDirectory = $installRoot
    $desktopShortcut.Description = "管理多个游戏的 OptiScaler / DLSS 5 Neural Rendering 安装"
    $desktopShortcut.Save()
}

Write-Host "DLSS5 Manager 已安装到：$installRoot"
Write-Host "可从开始菜单启动。"
Start-Process -FilePath (Join-Path $installRoot "DLSS5Manager.exe")
