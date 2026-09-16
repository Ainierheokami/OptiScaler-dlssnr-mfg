# Keep CMD source ASCII-only. Localized text is decoded once into environment
# variables, never read as multibyte batch source. The table is embedded so
# each BAT remains standalone. Rerunning this script also accepts existing tables.
param([string]$Root = (Split-Path -Parent $PSScriptRoot))
$ErrorActionPreference = 'Stop'
$utf8 = New-Object System.Text.UTF8Encoding($false, $true)
$loader = @'
REM BEGIN LOCALIZED TEXT LOADER
set "OPTI_UI_SCRIPT=%~f0"
set "OS_UI_READY="
for /f "tokens=1,* delims==" %%A in ('%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe -NoLogo -NoProfile -Command "$ErrorActionPreference='Stop'; [Console]::OutputEncoding=[Text.Encoding]::UTF8; foreach ($line in [IO.File]::ReadAllLines($env:OPTI_UI_SCRIPT)) { if ($line.StartsWith('REM @ui ')) { $p=$line.Substring(8).Split(' '); [Console]::WriteLine('OS_UI_'+$p[0]+'='+[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($p[1]))) } }; [Console]::WriteLine('OS_UI_READY=1')"') do set "%%A=%%B"
if not defined OS_UI_READY (
    echo Failed to load installer language text. Windows PowerShell is required.
    if defined PREVIOUS_CODEPAGE chcp %PREVIOUS_CODEPAGE% >nul 2>&1
    popd
    endlocal
    exit /b 1
)
REM END LOCALIZED TEXT LOADER
'@
foreach ($name in @('setup_windows.bat', 'Remove_OptiScaler.bat')) {
    $path = Join-Path $Root $name
    $text = [IO.File]::ReadAllText($path, $utf8).Replace("`r`n", "`n")
    $existing = @{}
    foreach ($row in [regex]::Matches($text, '(?m)^REM @ui (\d+) ([A-Za-z0-9+/=]+)$')) {
        $existing[$row.Groups[1].Value] = $utf8.GetString([Convert]::FromBase64String($row.Groups[2].Value))
    }
    $text = [regex]::Replace($text, '%OS_UI_(\d+)%', {
        param($m)
        if (-not $existing.ContainsKey($m.Groups[1].Value)) { throw "Missing text: $m" }
        $existing[$m.Groups[1].Value]
    })
    $text = [regex]::Replace($text, '(?ms)^REM BEGIN LOCALIZED TEXT LOADER\n.*?^REM END LOCALIZED TEXT LOADER\n', '')
    $text = [regex]::Replace($text, '(?ms)\nREM BEGIN LOCALIZED TEXT DATA\n.*$', '')
    $translations = [ordered]@{}
    $text = [regex]::Replace($text, '[^\x00-\x7F]+', {
        param($m)
        if (-not $translations.Contains($m.Value)) {
            $translations[$m.Value] = '{0:D4}' -f ($translations.Count + 1)
        }
        '%OS_UI_' + $translations[$m.Value] + '%'
    })
    $anchor = "chcp 65001 >nul 2>&1`n"
    if (-not $text.Contains($anchor)) { throw "Missing codepage initialization in $name" }
    $text = $text.Replace($anchor, $anchor + $loader.Replace("`r`n", "`n") + "`n")
    $text = $text.TrimEnd() + "`n`nREM BEGIN LOCALIZED TEXT DATA`n"
    foreach ($entry in $translations.GetEnumerator()) {
        $text += 'REM @ui ' + $entry.Value + ' ' + [Convert]::ToBase64String($utf8.GetBytes($entry.Key)) + "`n"
    }
    if ($text -match '[^\x00-\x7F]') { throw "Non-ASCII command source in $name" }
    [IO.File]::WriteAllText($path, $text.Replace("`n", "`r`n"), [Text.Encoding]::ASCII)
    Write-Host "$name : $($translations.Count) localized text entries; ASCII / CRLF"
}
