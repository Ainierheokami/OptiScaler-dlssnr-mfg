# Build and package OptiScaler into separate project-owned and external artifacts.
#
# Core is the fast-moving package: the project DLLs, installer scripts, docs and licenses.
# Steam/third-party runtime files are intentionally external. Pass -SteamPackagePath when a
# separately obtained archive or directory should be published as a companion artifact. The
# external input is copied as one file and is never merged into the core package.

[CmdletBinding()]
param(
    [string]$Version = "",
    [ValidateSet('Core', 'Steam', 'Both')]
    [string]$PackageSet = 'Core',
    [string]$SteamPackagePath = "",
    [string]$OutputRoot = "release",
    [switch]$SkipBuild,
    [switch]$Force,
    [switch]$IncludeConfig,
    [switch]$IncludeCoreModules,
    [switch]$KeepStage
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSCommandPath
$outputRootPath = Join-Path $root $OutputRoot

function Get-IntegrationVersion {
    if (-not [string]::IsNullOrWhiteSpace($Version)) {
        return $Version
    }

    $resourceFile = Join-Path $root "OptiScaler\resource.h"
    $versionMatch = Select-String -Path $resourceFile -Pattern '^\s*#define\s+HEOKAMI_VERSION_STR\s+"([^"]+)"' |
        Select-Object -First 1
    if (-not $versionMatch) {
        throw "Could not read HEOKAMI_VERSION_STR from $resourceFile. Pass -Version explicitly."
    }
    return $versionMatch.Matches[0].Groups[1].Value
}

function Remove-OutputIfRequested {
    param([Parameter(Mandatory = $true)][string[]]$Paths)

    foreach ($path in $Paths) {
        if ((Test-Path -LiteralPath $path) -and -not $Force) {
            throw "Package output already exists: $path. Pass -Force to replace only this version's output."
        }
    }

    if (-not $Force) { return }

    foreach ($path in $Paths) {
        if (Test-Path -LiteralPath $path) {
            Remove-Item -LiteralPath $path -Recurse -Force
        }
    }
}

function Find-MSBuild {
    $candidates = @(
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\18\BuildTools\MSBuild\Current\Bin\MSBuild.exe",
        "${env:ProgramFiles}\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe",
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe"
    )
    $msbuild = $candidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if (-not $msbuild) {
        $command = Get-Command MSBuild.exe -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($command) { $msbuild = $command.Source }
    }
    if (-not $msbuild) {
        throw "MSBuild.exe was not found. Install Visual Studio Build Tools or add MSBuild to PATH."
    }
    return $msbuild
}

function Invoke-ReleaseBuild {
    $msbuild = Find-MSBuild
    foreach ($project in @(
        (Join-Path $root 'OptiScaler\dlssnr\forwarder\dlssnr_forwarder.vcxproj'),
        (Join-Path $root 'OptiScaler.sln')
    )) {
        if (-not (Test-Path -LiteralPath $project)) {
            throw "Build project was not found: $project"
        }
        Write-Host ("Building {0} ..." -f $project) -ForegroundColor Cyan
        # Core 发布只构建原生项目，保留解决方案的 SolutionDir。
        $target = if ($project.EndsWith('.sln')) { '/t:OptiScaler' } else { '/t:Build' }
        $buildOutput = & $msbuild $project $target /p:Configuration=Release /p:Platform=x64 /v:minimal /m 2>&1
        $buildExitCode = $LASTEXITCODE
        $buildOutput | ForEach-Object { Write-Host $_ }
        if ($buildExitCode -ne 0) {
            throw "Build failed for $project (exit code $buildExitCode)."
        }
    }
    Write-Host 'Build completed.' -ForegroundColor Green
}

function Copy-RequiredFile {
    param(
        [Parameter(Mandatory = $true)][string]$Source,
        [Parameter(Mandatory = $true)][string]$DestinationRoot,
        [Parameter(Mandatory = $true)][string]$RelativePath
    )

    if (-not (Test-Path -LiteralPath $Source -PathType Leaf)) {
        throw "Required package file is missing: $Source"
    }
    $destination = Join-Path $DestinationRoot $RelativePath
    $destinationDirectory = Split-Path -Parent $destination
    New-Item -ItemType Directory -Force -Path $destinationDirectory | Out-Null
    Copy-Item -LiteralPath $Source -Destination $destination -Force
}

function Copy-RequiredDirectory {
    param(
        [Parameter(Mandatory = $true)][string]$Source,
        [Parameter(Mandatory = $true)][string]$DestinationRoot,
        [Parameter(Mandatory = $true)][string]$RelativePath
    )

    if (-not (Test-Path -LiteralPath $Source -PathType Container)) {
        throw "Required package directory is missing: $Source"
    }
    Copy-Item -LiteralPath $Source -Destination (Join-Path $DestinationRoot $RelativePath) -Recurse -Force
}

function Write-CoreManifest {
    param([Parameter(Mandatory = $true)][string]$Stage)

    $manifest = [ordered]@{
        packageType = 'core'
        integration = $packageVersion
        includesSteamPackage = $false
        steamPackage = 'provided separately by the user or release maintainer'
        generatedAt = [DateTimeOffset]::Now.ToString('o')
        artifacts = @('OptiScaler.dll', 'nvngx.dll_dlssnr.dll')
        runtimeCapabilities = [ordered]@{
            includesOptiScalerIni = [bool]$IncludeConfig
            includesD3D12Core = [bool]$IncludeCoreModules
            includesFfx = $false
            includesXeSS = $false
            includesStreamline = $false
        }
    }
    if ($IncludeCoreModules) {
        $manifest.artifacts += 'OptiScaler\D3D12_OptiScaler\D3D12Core.dll'
    }
    $manifest | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $Stage 'package.json') -Encoding UTF8
}

function New-CorePackage {
    param(
        [Parameter(Mandatory = $true)][string]$Stage,
        [Parameter(Mandatory = $true)][string]$Zip
    )

    $src = Join-Path $root 'x64\Release\a'
    if (-not (Test-Path -LiteralPath $src -PathType Container)) {
        throw "Build staging directory was not found: $src"
    }

    $forwarder = Join-Path $src 'nvngx.dll_dlssnr.dll'
    if (-not (Test-Path -LiteralPath $forwarder -PathType Leaf)) {
        throw "DLSS-NR forwarder was not found: $forwarder"
    }

    $forwarderBytes = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($forwarder))
    $exports = @('dlssnr_call_create', 'dlssnr_call_evaluate', 'dlssnr_call_set_extras', 'dlssnr_vk_evaluate_v2')
    $missingExports = @($exports | Where-Object { $forwarderBytes.IndexOf($_) -lt 0 })
    if ($missingExports.Count -gt 0) {
        throw "STALE forwarder: missing $($missingExports -join ', ')"
    }

    New-Item -ItemType Directory -Force -Path $Stage | Out-Null

    $rootFiles = @(
        'LICENSE',
        'NOTICE.md',
        'THIRD_PARTY_NOTICES.md',
        'setup_windows.bat',
        'Remove_OptiScaler.bat',
        'Collect-OptiScalerDiagnostics.bat',
        'Collect-OptiScalerDiagnostics.ps1',
        'Diagnose_Installer.bat',
        'set_menu_language.ps1',
        'setup_linux.sh'
    )
    foreach ($name in $rootFiles) {
        Copy-RequiredFile -Source (Join-Path $root $name) -DestinationRoot $Stage -RelativePath $name
    }

    Copy-RequiredFile -Source (Join-Path $src 'OptiScaler.dll') -DestinationRoot $Stage -RelativePath 'OptiScaler.dll'
    Copy-RequiredFile -Source $forwarder -DestinationRoot $Stage -RelativePath 'nvngx.dll_dlssnr.dll'
    Copy-RequiredFile -Source (Join-Path $src 'READ ME - DLSS Neural Rendering.txt') -DestinationRoot $Stage -RelativePath 'READ ME - DLSS Neural Rendering.txt'
    Copy-RequiredFile -Source (Join-Path $src '!! EXTRACT ALL FILES TO GAME FOLDER !!') -DestinationRoot $Stage -RelativePath '!! EXTRACT ALL FILES TO GAME FOLDER !!'
    Copy-RequiredDirectory -Source (Join-Path $src 'Licenses') -DestinationRoot $Stage -RelativePath 'Licenses'
    Copy-RequiredDirectory -Source (Join-Path $root 'docs') -DestinationRoot $Stage -RelativePath 'docs'

    if ($IncludeConfig) {
        $iniSource = Join-Path $src 'OptiScaler.ini'
        Copy-RequiredFile -Source $iniSource -DestinationRoot $Stage -RelativePath 'OptiScaler.ini'
        $iniPath = Join-Path $Stage 'OptiScaler.ini'
        $ini = Get-Content -LiteralPath $iniPath -Raw
        $ini = $ini -replace '(?m)^LogToFile=auto', 'LogToFile=true'
        $ini = $ini -replace '(?m)^LogLevel=auto', 'LogLevel=2'
        Set-Content -LiteralPath $iniPath -Value $ini -Encoding UTF8 -NoNewline

        $enabled = Select-String -Path $iniPath -Pattern '^Enabled=true'
        if ($enabled) {
            Write-Host 'REFUSING: the packaged ini has features switched on:' -ForegroundColor Red
            $enabled | ForEach-Object { Write-Host ("  line {0}: {1}" -f $_.LineNumber, $_.Line) }
            throw 'Packaged OptiScaler.ini enables a feature by default.'
        }
        foreach ($key in @('FinishedPicture', 'DeferredDLSS', 'ResidualFG', 'ResidualFGApproxCamera')) {
            if ($ini -match "(?mi)^$key=true\s*$") {
                throw "REFUSING: experimental option $key is enabled in the core package."
            }
        }
        Write-Host 'config: included with logging enabled and experimental features checked.'
    }
    else {
        Write-Host 'config: OptiScaler.ini omitted; existing game settings will be preserved.'
    }

    if ($IncludeCoreModules) {
        $moduleFiles = @(
            'OptiScaler\D3D12_OptiScaler\D3D12Core.dll',
            'OptiScaler\dlssg_sm86\dlssg_sm86.ini',
            'OptiScaler\dlssg_sm86\THIRD_PARTY_NOTICES.txt'
        )
        foreach ($relative in $moduleFiles) {
            Copy-RequiredFile -Source (Join-Path $src $relative) -DestinationRoot $Stage -RelativePath $relative
        }
    }

    Write-CoreManifest -Stage $Stage

    # The core package must never absorb a Steam/runtime payload through a stale staging folder.
    $forbidden = @(Get-ChildItem -LiteralPath $Stage -Recurse -File | Where-Object {
        $_.Name -match '^(nvngx_|sl\.|dlssg_sm86\.|amd_|libxess|libxell).*\.dll$'
    })
    if ($forbidden.Count -gt 0) {
        throw "Core package contains external runtime files: $($forbidden.FullName -join ', ')"
    }

    Compress-Archive -Path (Join-Path $Stage '*') -DestinationPath $Zip -CompressionLevel Optimal
    if (-not $KeepStage -and (Test-Path -LiteralPath $Stage)) {
        Remove-Item -LiteralPath $Stage -Recurse -Force
    }
    $size = (Get-Item -LiteralPath $Zip).Length / 1MB
    Write-Host ("Core package: {0} ({1:N1} MB)" -f $Zip, $size) -ForegroundColor Green
}

function New-SteamPackage {
    param(
        [Parameter(Mandatory = $true)][string]$Source,
        [Parameter(Mandatory = $true)][string]$Destination
    )

    $resolvedSource = (Resolve-Path -LiteralPath $Source).Path
    $sourceItem = Get-Item -LiteralPath $resolvedSource
    $destinationDirectory = Split-Path -Parent $Destination
    New-Item -ItemType Directory -Force -Path $destinationDirectory | Out-Null

    if ($sourceItem.PSIsContainer) {
        Compress-Archive -Path (Join-Path $resolvedSource '*') -DestinationPath $Destination -CompressionLevel Optimal
    }
    else {
        $extension = [IO.Path]::GetExtension($resolvedSource)
        if ($extension -notin @('.zip', '.7z', '.rar')) {
            throw "SteamPackagePath must be a .zip, .7z, .rar or a directory: $resolvedSource"
        }
        Copy-Item -LiteralPath $resolvedSource -Destination $Destination -Force
    }

    $item = Get-Item -LiteralPath $Destination
    $manifest = [ordered]@{
        packageType = 'steam-companion'
        integration = $packageVersion
        providedByProject = $false
        sourceName = $sourceItem.Name
        artifactName = $item.Name
        sizeBytes = $item.Length
        sha256 = (Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash
        generatedAt = [DateTimeOffset]::Now.ToString('o')
    }
    $manifestPath = [IO.Path]::ChangeExtension($Destination, '.json')
    $manifest | ConvertTo-Json | Set-Content -LiteralPath $manifestPath -Encoding UTF8
    Write-Host ("Steam companion: {0} ({1:N1} MB)" -f $Destination, ($item.Length / 1MB)) -ForegroundColor Green
    Write-Host ("Steam companion SHA-256: {0}" -f $manifest.sha256)
}

$packageVersion = Get-IntegrationVersion
if ($packageVersion -notmatch '^[A-Za-z0-9._-]+$') {
    throw 'Version must contain only letters, numbers, dots, underscores or hyphens.'
}

if (-not [string]::IsNullOrWhiteSpace($SteamPackagePath) -and $PackageSet -eq 'Core') {
    $PackageSet = 'Both'
}
if ($PackageSet -in @('Steam', 'Both') -and [string]::IsNullOrWhiteSpace($SteamPackagePath)) {
    throw "-SteamPackagePath is required when PackageSet is '$PackageSet'."
}
if (-not [string]::IsNullOrWhiteSpace($SteamPackagePath) -and -not (Test-Path -LiteralPath $SteamPackagePath)) {
    throw "Steam package input was not found: $SteamPackagePath"
}

$coreStage = Join-Path $outputRootPath (Join-Path 'core' $packageVersion)
$coreZip = Join-Path $outputRootPath ("OptiScaler-core-{0}.zip" -f $packageVersion)
$steamExtension = '.zip'
if (-not [string]::IsNullOrWhiteSpace($SteamPackagePath) -and (Test-Path -LiteralPath $SteamPackagePath -PathType Leaf)) {
    $steamExtension = [IO.Path]::GetExtension((Resolve-Path -LiteralPath $SteamPackagePath).Path).ToLowerInvariant()
}
$steamZip = Join-Path $outputRootPath ("OptiScaler-steam-{0}{1}" -f $packageVersion, $steamExtension)
$steamManifest = [IO.Path]::ChangeExtension($steamZip, '.json')

$outputsToReplace = @()
if ($PackageSet -in @('Core', 'Both')) { $outputsToReplace += @($coreStage, $coreZip) }
if ($PackageSet -in @('Steam', 'Both')) { $outputsToReplace += @($steamZip, $steamManifest) }
Remove-OutputIfRequested -Paths $outputsToReplace

if ($PackageSet -in @('Core', 'Both')) {
    if (-not $SkipBuild) { Invoke-ReleaseBuild }
    New-CorePackage -Stage $coreStage -Zip $coreZip
}

if ($PackageSet -in @('Steam', 'Both')) {
    New-SteamPackage -Source $SteamPackagePath -Destination $steamZip
}

Write-Host ''
Write-Host ("Package set '{0}' completed for {1}." -f $PackageSet, $packageVersion) -ForegroundColor Green

