param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('0', '1')]
    [string]$Language
)

$ErrorActionPreference = 'Stop'
$iniPath = Join-Path $PSScriptRoot 'OptiScaler.ini'
if (-not (Test-Path -LiteralPath $iniPath)) {
    throw "OptiScaler.ini was not found beside this script: $iniPath"
}

$content = [IO.File]::ReadAllText($iniPath)
$pattern = '(?ms)(^\[Menu\][^\r\n]*\r?\n(?:(?!^\[)[\s\S])*?^Language\s*=\s*)[^\r\n]*'
if (-not [regex]::IsMatch($content, $pattern)) {
    throw 'The Language setting was not found inside the [Menu] section.'
}

$updated = [regex]::Replace($content, $pattern, ('${1}' + $Language))
[IO.File]::WriteAllText($iniPath, $updated, [Text.UTF8Encoding]::new($false))
