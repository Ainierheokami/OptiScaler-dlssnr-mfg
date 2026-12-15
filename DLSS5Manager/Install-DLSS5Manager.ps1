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

# 管理器不自带 .NET，缺少时给出官方下载地址，不代替用户安装
$dotnetRoot = (Get-ItemProperty -Path "HKLM:\SOFTWARE\WOW6432Node\dotnet\Setup\InstalledVersions\x64" -ErrorAction SilentlyContinue).InstallLocation
if (-not $dotnetRoot) { $dotnetRoot = Join-Path $env:ProgramFiles "dotnet" }
$desktopRuntime = Get-ChildItem -Path (Join-Path $dotnetRoot "shared\Microsoft.WindowsDesktop.App") -Directory -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -match '^(\d+)\.\d+\.\d+$' -and [int]$Matches[1] -ge 8 }
if (-not $desktopRuntime) {
    Write-Warning "没有找到 .NET 桌面运行时（Windows x64，8.0 或更高），管理器暂时无法启动。"
    Write-Host "请从微软官网下载并安装 .NET 10 的“.NET 桌面运行时 x64”，然后从开始菜单启动 DLSS5 Manager："
    Write-Host "https://dotnet.microsoft.com/zh-cn/download/dotnet/10.0"
    exit 1
}
Start-Process -FilePath (Join-Path $installRoot "DLSS5Manager.exe")
