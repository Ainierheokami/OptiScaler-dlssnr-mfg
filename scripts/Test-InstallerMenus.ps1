param([string]$Root = (Split-Path -Parent $PSScriptRoot))
$ErrorActionPreference = 'Stop'
$fixture = Join-Path ([IO.Path]::GetTempPath()) ('OptiScaler menu 测试 ' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $fixture | Out-Null
foreach ($name in @('setup_windows.bat', 'Remove_OptiScaler.bat')) {
    $path = Join-Path $Root $name
    $bytes = [IO.File]::ReadAllBytes($path)
    if (@($bytes | Where-Object { $_ -gt 127 }).Count) { throw "$name is not ASCII-only" }
    $text = [Text.Encoding]::ASCII.GetString($bytes)
    if ($text -match '(?<!\r)\n') { throw "$name has bare LF" }
    Copy-Item -LiteralPath $path -Destination $fixture
}
# All installer tests use /diagnose; uninstaller tests cancel before cleanup.
function Invoke-Menu([string]$Name, [string]$Keys, [int]$ExpectedExit, [string]$ExpectedText, [int]$Codepage, [switch]$Install) {
    $start = New-Object Diagnostics.ProcessStartInfo
    $start.FileName = "$env:SystemRoot\System32\cmd.exe"
    $suffix = if ($Name -eq 'setup_windows.bat' -and -not $Install) { ' /diagnose' } else { '' }
    $start.Arguments = '/d /c "chcp ' + $Codepage + ' >nul & call ' + $Name + $suffix + '"'
    $start.WorkingDirectory = $fixture
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardInput = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $start.StandardOutputEncoding = [Text.Encoding]::UTF8
    $start.StandardErrorEncoding = [Text.Encoding]::UTF8
    $process = [Diagnostics.Process]::Start($start)
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    if ($Keys) { $process.StandardInput.Write($Keys) }
    $process.StandardInput.Close()
    if (-not $process.WaitForExit(20000)) {
        $process.Kill()
        throw "Menu test timed out: $Name"
    }
    $output = $stdout.Result + $stderr.Result
    if ($process.ExitCode -ne $ExpectedExit -or -not $output.Contains($ExpectedText) -or
        $output -match 'not recognized|不是内部或外部命令') {
        throw "Failed $Name CP$Codepage keys=$Keys exit=$($process.ExitCode)`n$output"
    }
    if (-not $output.Contains('简体中文')) { throw "Chinese language label missing: $output" }
    Write-Host "PASS $Name CP$Codepage keys='$Keys' exit=$ExpectedExit"
}
foreach ($cp in @(437, 936, 65001)) {
    Invoke-Menu 'setup_windows.bat' "1`r`nx" 0 'Selected installer language: en' $cp
    Invoke-Menu 'setup_windows.bat' "2`r`nx" 0 'Selected installer language: zh' $cp
    Invoke-Menu 'setup_windows.bat' '' 1 'Input failed or was cancelled.' $cp
    Invoke-Menu 'Remove_OptiScaler.bat' "13`r`nx" 0 'Cancelled. No files were removed.' $cp
    Invoke-Menu 'Remove_OptiScaler.bat' "23`r`nx" 0 '已取消，未删除任何文件。' $cp
    Invoke-Menu 'Remove_OptiScaler.bat' '' 1 'Input failed or was cancelled.' $cp
}
foreach ($language in @(1, 2)) {
    $fixture = Join-Path ([IO.Path]::GetTempPath()) ('OptiScaler install 测试 ' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $fixture | Out-Null
    foreach ($name in @('setup_windows.bat', 'Remove_OptiScaler.bat', 'set_menu_language.ps1', 'OptiScaler.ini')) {
        Copy-Item -LiteralPath (Join-Path $Root $name) -Destination $fixture
    }
    # Rename-only fixture: deliberately NOT a loadable DLL; no game is launched.
    Copy-Item -LiteralPath (Join-Path $Root 'setup_windows.bat') -Destination (Join-Path $fixture 'OptiScaler.dll')
    $success = if ($language -eq 1) { 'OptiScaler setup completed successfully.' } else { 'OptiScaler 安装完成。' }
    Invoke-Menu 'setup_windows.bat' "$language${language}52`r`nx" 0 $success 936 -Install
    if (-not (Test-Path -LiteralPath (Join-Path $fixture 'd3d12.dll')) -or
        (Test-Path -LiteralPath (Join-Path $fixture 'dxgi.dll'))) { throw 'Proxy choice was not preserved' }
    $ini = [IO.File]::ReadAllText((Join-Path $fixture 'OptiScaler.ini'))
    $expectedLanguage = $language - 1
    if ($ini -notmatch "(?m)^Language=$expectedLanguage\s*$") { throw 'Installed menu language was not saved' }
}
Write-Host "Non-destructive test fixture retained: $fixture"
