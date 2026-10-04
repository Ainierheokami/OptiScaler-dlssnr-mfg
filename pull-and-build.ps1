[CmdletBinding()]
param(
    [string]$Remote = 'origin',
    [string]$Branch = 'main',
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release',
    [ValidateSet('Win32', 'x64')]
    [string]$Platform = 'x64',
    [switch]$NoPull
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSCommandPath
$solution = Join-Path $repoRoot 'OptiScaler.sln'

function Invoke-Native {
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [Parameter(Mandatory = $false)][string[]]$ArgumentList = @()
    )

    & $FilePath @ArgumentList
    if ($LASTEXITCODE -ne 0) {
        throw "Command failed with exit code $LASTEXITCODE`: $FilePath $($ArgumentList -join ' ')"
    }
}

if (-not (Test-Path -LiteralPath $solution)) {
    throw "Solution not found: $solution"
}

Push-Location $repoRoot
try {
    $branchName = (git branch --show-current).Trim()
    if ([string]::IsNullOrWhiteSpace($branchName)) {
        throw 'The checkout is detached; check out a branch before running this script.'
    }

    if (-not $NoPull) {
        Write-Host "Pulling $Remote/$Branch ..." -ForegroundColor Cyan
        Invoke-Native 'git' @('pull', '--ff-only', $Remote, $Branch)
    }
    else {
        Write-Host 'Skipping git pull.' -ForegroundColor Yellow
    }

    $msbuild = $null
    $candidates = @(
        "$env:ProgramFiles\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe",
        "$env:ProgramFiles(x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe",
        "$env:ProgramFiles\Microsoft Visual Studio\18\BuildTools\MSBuild\Current\Bin\MSBuild.exe"
    )
    $msbuild = $candidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if (-not $msbuild) {
        $command = Get-Command MSBuild.exe -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($command) { $msbuild = $command.Source }
    }
    if (-not $msbuild) {
        throw 'MSBuild.exe was not found. Install Visual Studio 2022 or Build Tools.'
    }

    Write-Host "Building $Configuration/$Platform ..." -ForegroundColor Cyan
    Invoke-Native $msbuild @(
        $solution,
        "/p:Configuration=$Configuration",
        "/p:Platform=$Platform",
        '/m',
        '/v:minimal'
    )

    $outputDir = Join-Path $repoRoot "x64\$Configuration\a"
    $outputs = @(
        (Join-Path $outputDir 'OptiScaler.dll'),
        (Join-Path $outputDir 'nvngx.dll_dlssnr.dll')
    )
    $missing = $outputs | Where-Object { -not (Test-Path -LiteralPath $_) }
    if ($missing) {
        throw "Build completed but expected output is missing: $($missing -join ', ')"
    }

    Write-Host ''
    Write-Host 'Build succeeded:' -ForegroundColor Green
    Get-Item -LiteralPath $outputs | Select-Object FullName, Length, LastWriteTime | Format-Table -AutoSize
}
finally {
    Pop-Location
}
