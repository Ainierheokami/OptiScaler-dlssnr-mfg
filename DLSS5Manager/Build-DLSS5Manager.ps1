param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release',
    [string]$OutputRoot = 'artifacts',
    [switch]$IncludeOfflinePackage,
    [string]$OfflinePackagePath = '',
    [switch]$KeepStage
)

$ErrorActionPreference = 'Stop'
$scriptDirectory = Split-Path -Parent $PSCommandPath
$root = Split-Path -Parent $scriptDirectory
$root = [IO.Path]::GetFullPath($root)
$outputRootPath = if ([IO.Path]::IsPathRooted($OutputRoot)) {
    [IO.Path]::GetFullPath($OutputRoot)
}
else {
    [IO.Path]::GetFullPath((Join-Path $root $OutputRoot))
}
$project = Join-Path $root 'DLSS5Manager\DLSS5Manager.csproj'
$webRoot = Join-Path $root 'DLSS5Manager\WebUi'
$resource = Join-Path $root 'OptiScaler\resource.h'

$versionLine = Get-Content -LiteralPath $resource | Where-Object { $_ -match 'HEOKAMI_VERSION_STR' } | Select-Object -First 1
if ($versionLine -notmatch '"([^"]+)"') { throw "Unable to read HEOKAMI_VERSION_STR from $resource" }
$version = $Matches[1]

if (-not [string]::IsNullOrWhiteSpace($OfflinePackagePath)) {
    $IncludeOfflinePackage = $true
}

$packageSource = $null
if ($IncludeOfflinePackage) {
    if ([string]::IsNullOrWhiteSpace($OfflinePackagePath)) {
        $zipCandidate = Join-Path $root ('release\OptiScaler-core-' + $version + '.zip')
        $dirCandidate = Join-Path $root ('release\core\' + $version)
        $packageSource = if (Test-Path -LiteralPath $zipCandidate -PathType Leaf) { $zipCandidate } else { $dirCandidate }
    }
    elseif ([IO.Path]::IsPathRooted($OfflinePackagePath)) {
        $packageSource = [IO.Path]::GetFullPath($OfflinePackagePath)
    }
    else {
        $packageSource = [IO.Path]::GetFullPath((Join-Path $root $OfflinePackagePath))
    }

    if (-not (Test-Path -LiteralPath $packageSource)) {
        throw "Offline package not found: $packageSource"
    }
    if ((Test-Path -LiteralPath $packageSource -PathType Leaf) -and [IO.Path]::GetExtension($packageSource) -ne '.zip') {
        throw "OfflinePackagePath must be a Core package directory or .zip: $packageSource"
    }
}

if (-not (Get-Command npm -ErrorAction SilentlyContinue)) { throw 'npm is required to build the Element Plus interface.' }
Push-Location $webRoot
try {
    if (-not (Test-Path -LiteralPath (Join-Path $webRoot 'node_modules'))) {
        & npm ci
        if ($LASTEXITCODE -ne 0) { throw 'npm ci failed.' }
    }
    & npm run build
    if ($LASTEXITCODE -ne 0) { throw 'Element Plus interface build failed.' }
}
finally {
    Pop-Location
}

$csprojXml = [xml](Get-Content -LiteralPath $project)
$managerVersion = ($csprojXml.Project.PropertyGroup.Version | Where-Object { -not [string]::IsNullOrWhiteSpace($_) } | Select-Object -First 1)
if ([string]::IsNullOrWhiteSpace($managerVersion)) { $managerVersion = '1.1.0' }

$publishRoot = Join-Path $root ('DLSS5Manager\bin\' + $Configuration + '\net8.0-windows\win-x64\publish')
$packageSuffix = if ($IncludeOfflinePackage) { '-offline-' + $version } else { '' }
$stage = Join-Path $outputRootPath ('DLSS5Manager-v' + $managerVersion + $packageSuffix)
$archive = Join-Path $outputRootPath ('DLSS5Manager-v' + $managerVersion + $packageSuffix + '.zip')

if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path $stage | Out-Null

# 清掉上次的发布结果，避免旧文件混进安装包
if (Test-Path -LiteralPath $publishRoot) { Remove-Item -LiteralPath $publishRoot -Recurse -Force }
& dotnet publish $project -c $Configuration -r win-x64 --self-contained false -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true -p:DebugType=None -p:DebugSymbols=false
if ($LASTEXITCODE -ne 0) { throw 'DLSS5Manager publish failed.' }

Copy-Item -LiteralPath (Join-Path $publishRoot 'DLSS5Manager.exe') -Destination $stage
$webPublishRoot = Join-Path $publishRoot 'web'
if (-not (Test-Path -LiteralPath (Join-Path $webPublishRoot 'index.html'))) {
    throw 'Published Element Plus interface was not found.'
}
Copy-Item -LiteralPath $webPublishRoot -Destination (Join-Path $stage 'web') -Recurse -Force
Copy-Item -LiteralPath (Join-Path $root 'DLSS5Manager\Install-DLSS5Manager.ps1') -Destination $stage
Copy-Item -LiteralPath (Join-Path $root 'DLSS5Manager\Install-DLSS5Manager.bat') -Destination $stage
Copy-Item -LiteralPath (Join-Path $root 'DLSS5Manager\README.md') -Destination (Join-Path $stage 'README.md')
foreach ($notice in @('LICENSE', 'NOTICE.md', 'THIRD_PARTY_NOTICES.md')) {
    Copy-Item -LiteralPath (Join-Path $root $notice) -Destination $stage
}

$packageMode = 'independent-core'
if ($IncludeOfflinePackage) { $packageMode = 'offline-core' }
$sourceConfig = [ordered]@{
    managerVersion = $managerVersion
    defaultGitHubApi = 'https://api.github.com/repos/Ainierheokami/OptiScaler-dlssnr-mfg/releases?per_page=20'
    packageMode = $packageMode
    offlinePackage = if ($IncludeOfflinePackage) { 'packages/' + $version } else { $null }
} | ConvertTo-Json
$sourceConfig | Set-Content -LiteralPath (Join-Path $stage 'manager.json') -Encoding UTF8

if ($IncludeOfflinePackage) {
    $packagesDirectory = Join-Path $stage 'packages'
    $offlineDestination = Join-Path $packagesDirectory $version
    New-Item -ItemType Directory -Force -Path $offlineDestination | Out-Null

    if (Test-Path -LiteralPath $packageSource -PathType Container) {
        foreach ($item in Get-ChildItem -LiteralPath $packageSource -Force) {
            Copy-Item -LiteralPath $item.FullName -Destination $offlineDestination -Recurse -Force
        }
    }
    elseif (Test-Path -LiteralPath $packageSource -PathType Leaf) {
        Expand-Archive -LiteralPath $packageSource -DestinationPath $offlineDestination -Force
    }

    if (-not (Get-ChildItem -LiteralPath $offlineDestination -Filter 'OptiScaler.dll' -Recurse -File | Select-Object -First 1)) {
        throw "Offline Core package does not contain OptiScaler.dll: $packageSource"
    }
}

$externalRuntime = Get-ChildItem -LiteralPath $stage -Recurse -File -Force |
    Where-Object { $_.Name -match '^(nvngx_|sl\.|dlssg_sm86\.|amd_|libxess|libxell).*\.dll$' } |
    Select-Object -First 1
if ($externalRuntime) { throw "External runtime in Manager package: $($externalRuntime.Name)" }

$hash = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $stage 'DLSS5Manager.exe')).Hash
('DLSS5Manager.exe SHA256: ' + $hash) | Set-Content -LiteralPath (Join-Path $stage 'SHA256SUMS.txt') -Encoding UTF8
if (Test-Path -LiteralPath $archive) { Remove-Item -LiteralPath $archive -Force }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $archive -CompressionLevel Optimal
Write-Host ('Created: ' + $archive)
if (-not $KeepStage -and (Test-Path -LiteralPath $stage)) {
    Remove-Item -LiteralPath $stage -Recurse -Force
}
else {
    Write-Host ('Stage: ' + $stage)
}
