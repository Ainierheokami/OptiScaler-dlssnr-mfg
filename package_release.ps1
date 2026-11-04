# Assemble a release zip.
#
# The build output directory is not the release: it also holds import libraries, export files, debug
# symbols, and whatever earlier experiments left behind. Shipping that folder wholesale is how a
# release ends up containing a DLL nobody meant to publish, so this copies an explicit list and
# refuses anything not on it.
#
# What is deliberately NOT here: nvngx_dlssnr.dll. That is NVIDIA's, it is not ours to redistribute,
# and the user supplies their own copy per game folder. The small forwarder and the optional checked-in
# DLSS/Streamline compatibility runtimes are shipped separately.

param(
    [string]$Version = "",
    [switch]$SkipBuild,
    [switch]$Force,
    [switch]$IncludeConfig
)

$ErrorActionPreference = "Stop"

# Derived rather than hardcoded, so this packages whichever checkout it is sitting in. There is more
# than one now -- the experiment runs in a git worktree beside the main tree, and a hardcoded root
# silently packages the other one's build output while reporting success.
$root = Split-Path -Parent $PSCommandPath
if ([string]::IsNullOrWhiteSpace($Version)) {
    $resourceFile = Join-Path $root "OptiScaler\resource.h"
    $versionMatch = Select-String -Path $resourceFile -Pattern '^\s*#define\s+HEOKAMI_VERSION_STR\s+"([^"]+)"' |
        Select-Object -First 1
    if (-not $versionMatch) {
        throw "Could not read HEOKAMI_VERSION_STR from $resourceFile. Pass -Version explicitly."
    }
    $Version = $versionMatch.Matches[0].Groups[1].Value
}
if ($Version -notmatch '^[A-Za-z0-9._-]+$') {
    throw "Version must contain only letters, numbers, dots, underscores or hyphens."
}

$msbuildCandidates = @(
    "${env:ProgramFiles(x86)}\Microsoft Visual Studio\18\BuildTools\MSBuild\Current\Bin\MSBuild.exe",
    "${env:ProgramFiles}\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe",
    "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe"
)
$msb = $msbuildCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (-not $msb) {
    $msbuildCommand = Get-Command MSBuild.exe -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($msbuildCommand) { $msb = $msbuildCommand.Source }
}
if (-not $msb) {
    throw "MSBuild.exe was not found. Install Visual Studio Build Tools or add MSBuild to PATH."
}

$stage = "$root\release\$Version"
$zip = "$root\release\OptiScaler-dlssnr-mfg-$Version.zip"

if ((Test-Path -LiteralPath $stage) -or (Test-Path -LiteralPath $zip)) {
    if (-not $Force) {
        throw "Package output already exists. Choose a new -Version or pass -Force to replace only this version's stage and zip."
    }
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
    if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
}

if (-not $SkipBuild) {
    foreach ($proj in @("$root\OptiScaler\dlssnr\forwarder\dlssnr_forwarder.vcxproj", "$root\OptiScaler.sln")) {
        if (-not (Test-Path -LiteralPath $proj)) { throw "Build project was not found: $proj" }
        $buildOutput = & $msb $proj /p:Configuration=Release /p:Platform=x64 /v:minimal /m 2>&1
        $buildExitCode = $LASTEXITCODE
        $buildOutput | ForEach-Object { Write-Host $_ }
        if ($buildExitCode -ne 0) { throw "Build failed for $proj (exit code $buildExitCode)." }
    }
    Write-Host "built"
}

$src = "$root\x64\Release\a"
if (-not (Test-Path -LiteralPath $src)) { throw "Build staging directory was not found: $src" }

# The normal build output contains the checked-in development runtimes from external/. The test
# package deliberately overlays the newer upstream set from dist/ so a game can exercise the loader
# and Streamline compatibility changes without modifying its own files. Keep this list explicit:
# missing one is a packaging error, and an unrelated DLL cannot silently slip into the archive.
$runtimeFiles = @(
    @{ Source = "$root\dist\nvngx\nvngx_dlss.dll"; Destination = "$stage\OptiScaler\nvngx_dlss.dll" },
    @{ Source = "$root\dist\nvngx\nvngx_dlssd.dll"; Destination = "$stage\OptiScaler\nvngx_dlssd.dll" },
    @{ Source = "$root\dist\nvngx\nvngx_dlssg.dll"; Destination = "$stage\OptiScaler\nvngx_dlssg.dll" },
    @{ Source = "$root\dist\nvngx\nvngx_dlssg.dll"; Destination = "$stage\OptiScaler\streamline\nvngx_dlssg.dll" },
    @{ Source = "$root\dist\streamline\sl.common.dll"; Destination = "$stage\OptiScaler\streamline\sl.common.dll" },
    @{ Source = "$root\dist\streamline\sl.deepdvc.dll"; Destination = "$stage\OptiScaler\streamline\sl.deepdvc.dll" },
    @{ Source = "$root\dist\streamline\sl.dlss.dll"; Destination = "$stage\OptiScaler\streamline\sl.dlss.dll" },
    @{ Source = "$root\dist\streamline\sl.dlss_d.dll"; Destination = "$stage\OptiScaler\streamline\sl.dlss_d.dll" },
    @{ Source = "$root\dist\streamline\sl.dlss_g.dll"; Destination = "$stage\OptiScaler\streamline\sl.dlss_g.dll" },
    @{ Source = "$root\dist\streamline\sl.dlss_nr.dll"; Destination = "$stage\OptiScaler\streamline\sl.dlss_nr.dll" },
    @{ Source = "$root\dist\streamline\sl.interposer.dll"; Destination = "$stage\OptiScaler\streamline\sl.interposer.dll" },
    @{ Source = "$root\dist\streamline\sl.nis.dll"; Destination = "$stage\OptiScaler\streamline\sl.nis.dll" },
    @{ Source = "$root\dist\streamline\sl.pcl.dll"; Destination = "$stage\OptiScaler\streamline\sl.pcl.dll" },
    @{ Source = "$root\dist\streamline\sl.reflex.dll"; Destination = "$stage\OptiScaler\streamline\sl.reflex.dll" }
)
$runtimeLicenses = @(
    "nis.license.txt",
    "nvngx_dlss.license.txt",
    "reflex.license.txt"
)

# Both the standalone forwarder project and the solution write to the same repository-level
# staging directory. This prevents an older per-project copy from being packaged accidentally.
$forwarder = "$root\x64\Release\a\nvngx.dll_dlssnr.dll"

if (-not (Test-Path -LiteralPath $forwarder)) { throw "DLSS-NR forwarder was not found: $forwarder" }

$exports = @("dlssnr_call_create", "dlssnr_call_evaluate", "dlssnr_call_set_extras", "dlssnr_vk_evaluate_v2")
$bytes = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($forwarder))
$missing = @($exports | Where-Object { $bytes.IndexOf($_) -lt 0 })

if ($missing.Count -gt 0) {
    Write-Host "STALE forwarder: missing $($missing -join ', ')"
    exit 1
}

New-Item -ItemType Directory -Force -Path $stage | Out-Null

# Files, then folders. Anything not named here does not ship.
$files = @(
    "OptiScaler.dll",
    "setup_windows.bat",
    "Remove_OptiScaler.bat",
    "Collect-OptiScalerDiagnostics.bat",
    "Collect-OptiScalerDiagnostics.ps1",
    "Diagnose_Installer.bat",
    "set_menu_language.ps1",
    "setup_linux.sh",
    "!! EXTRACT ALL FILES TO GAME FOLDER !!",
    "READ ME - DLSS Neural Rendering.txt"
)

# Update packages preserve the game's existing OptiScaler.ini by default.
# Use -IncludeConfig only when a clean default configuration is wanted.
if ($IncludeConfig) {
    $files = @("OptiScaler.ini") + $files
}

foreach ($f in $files) {
    $fileSource = if ($f -in @("setup_windows.bat", "Remove_OptiScaler.bat", "Collect-OptiScalerDiagnostics.bat", "Collect-OptiScalerDiagnostics.ps1", "Diagnose_Installer.bat", "set_menu_language.ps1")) { "$root\$f" } else { "$src\$f" }
    if (-not (Test-Path -LiteralPath $fileSource)) { throw "Required package file is missing: $fileSource" }
    Copy-Item -LiteralPath $fileSource -Destination "$stage\$f" -Force
}

foreach ($d in @("Licenses", "OptiScaler")) {
    if (-not (Test-Path -LiteralPath "$src\$d")) { throw "Required package folder is missing: $src\$d" }
    Copy-Item -LiteralPath "$src\$d" -Destination "$stage\$d" -Recurse -Force
}

Copy-Item $forwarder "$stage\nvngx.dll_dlssnr.dll" -Force
Copy-Item -LiteralPath "$root\docs" -Destination "$stage\docs" -Recurse -Force

foreach ($runtime in $runtimeFiles) {
    if (-not (Test-Path -LiteralPath $runtime.Source)) {
        throw "Required runtime file is missing: $($runtime.Source)"
    }
    $destinationDir = Split-Path -Parent $runtime.Destination
    New-Item -ItemType Directory -Force -Path $destinationDir | Out-Null
    Copy-Item -LiteralPath $runtime.Source -Destination $runtime.Destination -Force
    $runtimeHash = (Get-FileHash -LiteralPath $runtime.Source -Algorithm SHA256).Hash
    Write-Host ("runtime: {0} ({1:N0} bytes, SHA-256 {2})" -f (Split-Path -Leaf $runtime.Destination), (Get-Item -LiteralPath $runtime.Source).Length, $runtimeHash)
}

foreach ($license in $runtimeLicenses) {
    $licenseSource = "$root\dist\streamline\$license"
    if (-not (Test-Path -LiteralPath $licenseSource)) {
        throw "Required runtime license is missing: $licenseSource"
    }
    Copy-Item -LiteralPath $licenseSource -Destination "$stage\OptiScaler\streamline\$license" -Force
}

# Logging on, in the release only. This applies only when a configuration file
# was explicitly requested; normal update packages preserve the game's existing
# OptiScaler.ini by omitting it entirely.
if ($IncludeConfig) {
    $iniPath = "$stage\OptiScaler.ini"
    $ini = Get-Content $iniPath -Raw
    $ini = $ini -replace '(?m)^LogToFile=auto', 'LogToFile=true'
    $ini = $ini -replace '(?m)^LogLevel=auto', 'LogLevel=2'
    Set-Content $iniPath $ini -Encoding utf8 -NoNewline

    $check = Select-String -Path $iniPath -Pattern '^LogToFile=|^LogLevel=' | ForEach-Object { $_.Line }
    Write-Host "log settings: $($check -join ', ')"
}
else {
    Write-Host "config: OptiScaler.ini omitted (use -IncludeConfig to add it)"
}

# Belt and braces: nothing that is a build artifact, and nothing from the abandoned warp work, may
# survive into the zip regardless of how it got into the staging folder.
Get-ChildItem $stage -Recurse -Include *.exp, *.lib, *.pdb, *.ilk, *latewarp* | Remove-Item -Force

# No feature may ship switched on by accident when a default configuration is
# explicitly included. Update packages omit the file and preserve existing settings.
if ($IncludeConfig) {
    # A global regex on "^Enabled=auto" once turned on five sections at once -- output scaling,
    # sharpening, the magnifier and two more -- while trying to enable one, because the ini has six keys
    # called Enabled in six sections. This checks the complete file.
    $on = Select-String -Path "$stage\OptiScaler.ini" -Pattern '^Enabled=true'

    if ($on) {
        Write-Host "REFUSING: the packaged ini has features switched on:"
        $on | ForEach-Object { "  line $($_.LineNumber): $($_.Line)" }
        exit 1
    }

    Write-Host "ini verified: nothing switched on by default"

    foreach ($key in @('FinishedPicture', 'DeferredDLSS', 'ResidualFG', 'ResidualFGApproxCamera')) {
        if ($ini -match "(?mi)^$key=true\s*$") {
            throw "REFUSING: experimental option $key is enabled in the portable package"
        }
    }
}

Compress-Archive -Path "$stage\*" -DestinationPath $zip -CompressionLevel Optimal

Write-Host ""
Write-Host "staged at $stage"
Get-ChildItem $stage | ForEach-Object { "  {0,-42} {1,10:N0}" -f $_.Name, $_.Length }
Write-Host ""
Write-Host ("zip: {0}  ({1:N1} MB)" -f $zip, ((Get-Item $zip).Length / 1MB))
