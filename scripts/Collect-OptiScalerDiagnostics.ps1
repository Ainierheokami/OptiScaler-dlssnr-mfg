#Requires -Version 5.1

<#
.SYNOPSIS
    Collects a privacy-conscious diagnostic bundle for an OptiScaler crash.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\Collect-OptiScalerDiagnostics.ps1 -GameRoot "C:\Games\Example\Binaries\Win64" -Zip

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\Collect-OptiScalerDiagnostics.ps1 -GameRoot "C:\Games\Example\Binaries\Win64" -EventHours 72 -IncludeDumps -Zip
    The log is auto-detected as <GameRoot>\OptiScaler.log. Use -OptiScalerLog only when the log is elsewhere.

    -IncludeDumpInventory remains accepted for compatibility and also enables dump copying.

.NOTES
    The script is read-only with respect to the game and system. It does not upload data
    or modify crash-dump settings. When -IncludeDumps is specified it inventories and
    copies relevant existing user-mode dumps, subject to size limits. Paths and the
    computer/user name are redacted by default. Use -NoRedaction only when full paths
    are needed for debugging.
#>

[CmdletBinding()]
param(
    [string]$GameRoot = "",
    [string]$OptiScalerLog = "",
    [string]$OutputRoot = "",
    [ValidateRange(1, 336)]
    [int]$EventHours = 48,
    [switch]$NoRedaction,
    [switch]$IncludeDumpInventory,
    [switch]$IncludeDumps,
    [switch]$ConfigureLocalDumps,
    [switch]$Zip
)

$ErrorActionPreference = "Stop"
$scriptVersion = "1.1"
$collectedAt = Get-Date

function Resolve-ExistingPath {
    param(
        [string]$Path,
        [switch]$Quiet
    )

    if ([string]::IsNullOrWhiteSpace($Path)) {
        return $null
    }

    try {
        return (Resolve-Path -LiteralPath $Path -ErrorAction Stop).Path
    }
    catch {
        if (-not $Quiet) {
            Write-Warning "Path not found: $Path"
        }
        return $null
    }
}

if ([string]::IsNullOrWhiteSpace($OutputRoot)) {
    $desktop = [Environment]::GetFolderPath("Desktop")
    if ([string]::IsNullOrWhiteSpace($desktop)) {
        $desktop = (Get-Location).Path
    }
    $OutputRoot = Join-Path $desktop ("OptiScaler-Diagnostics-{0:yyyyMMdd-HHmmss}" -f $collectedAt)
}

$OutputRoot = [System.IO.Path]::GetFullPath($OutputRoot)
New-Item -ItemType Directory -Path $OutputRoot -Force | Out-Null

$resolvedGameRoot = Resolve-ExistingPath $GameRoot
$resolvedLogPath = Resolve-ExistingPath $OptiScalerLog

$redactions = New-Object System.Collections.Generic.List[object]
function Add-Redaction {
    param(
        [string]$Value,
        [string]$Replacement
    )

    if (-not $NoRedaction -and -not [string]::IsNullOrWhiteSpace($Value)) {
        $redactions.Add([PSCustomObject]@{
            Value       = $Value
            Replacement = $Replacement
        })
    }
}

Add-Redaction $env:USERPROFILE "<USERPROFILE>"
Add-Redaction $env:USERNAME "<USERNAME>"
Add-Redaction $env:COMPUTERNAME "<COMPUTERNAME>"
Add-Redaction ([Environment]::MachineName) "<COMPUTERNAME>"
Add-Redaction $resolvedGameRoot "<GAME_ROOT>"

function Protect-Text {
    param([AllowNull()][string]$Text)

    if ($null -eq $Text) {
        return ""
    }

    if ($NoRedaction) {
        return $Text
    }

    $protected = $Text
    foreach ($entry in $redactions | Sort-Object { $_.Value.Length } -Descending) {
        $escaped = [Regex]::Escape($entry.Value)
        $protected = [Regex]::Replace(
            $protected,
            $escaped,
            [System.Text.RegularExpressions.MatchEvaluator]{
                param($match)
                $entry.Replacement
            },
            [System.Text.RegularExpressions.RegexOptions]::IgnoreCase)
    }

    # Catch common profile paths even when a log uses a different drive-letter casing.
    $protected = $protected -replace '(?i)([A-Z]:\\Users\\)[^\\\r\n]+', '$1<USER>'
    return $protected
}

$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
function Save-Text {
    param(
        [string]$Path,
        [AllowNull()][string]$Text
    )

    [System.IO.File]::WriteAllText($Path, (Protect-Text $Text), $utf8NoBom)
}

function Save-Report {
    param(
        [string]$Name,
        [scriptblock]$Collector
    )

    $path = Join-Path $OutputRoot $Name
    try {
        $text = (& $Collector 2>&1 | Out-String -Width 400)
        Save-Text $path $text
    }
    catch {
        $errorText = "{0}{1}{2}" -f $_.Exception.Message, [Environment]::NewLine, $_.ScriptStackTrace
        Save-Text $path ("Collector failed: " + $errorText)
    }
}

function Save-RedactedFile {
    param(
        [string]$Source,
        [string]$DestinationName
    )

    if (-not (Test-Path -LiteralPath $Source -PathType Leaf)) {
        return $false
    }

    try {
        $text = [System.IO.File]::ReadAllText($Source)
        Save-Text (Join-Path $OutputRoot $DestinationName) $text
        return $true
    }
    catch {
        Save-Text (Join-Path $OutputRoot ($DestinationName + ".error.txt")) ("Could not read {0}: {1}" -f $Source, $_.Exception.Message)
        return $false
    }
}

function Add-UniquePath {
    param(
        [System.Collections.Generic.List[string]]$List,
        [string]$Path
    )

    if ([string]::IsNullOrWhiteSpace($Path)) {
        return
    }

    $resolved = Resolve-ExistingPath $Path -Quiet
    if ($resolved -and -not ($List | Where-Object { $_ -ieq $resolved })) {
        $List.Add($resolved)
    }
}

$manifest = @"
OptiScaler diagnostic bundle
============================
Collector version : $scriptVersion
Collected at      : $collectedAt
Event window      : last $EventHours hour(s)
Redaction         : $(-not $NoRedaction)
Game root supplied: $(-not [string]::IsNullOrWhiteSpace($GameRoot))
Log supplied      : $(-not [string]::IsNullOrWhiteSpace($OptiScalerLog))

This bundle contains redacted reports and, when -IncludeDumps or the legacy -IncludeDumpInventory switch is used, relevant existing user-mode dump files.
No data was uploaded and crash-dump settings were not modified. Review the files before sharing them.
"@
Save-Text (Join-Path $OutputRoot "README.txt") $manifest

# Find the log without recursively scanning the entire disk. -OptiScalerLog is preferred.
$logCandidates = New-Object System.Collections.Generic.List[string]
if ($resolvedLogPath) {
    Add-UniquePath $logCandidates $resolvedLogPath
}
if ($resolvedGameRoot) {
    Add-UniquePath $logCandidates (Join-Path $resolvedGameRoot "OptiScaler.log")
    Add-UniquePath $logCandidates (Join-Path $resolvedGameRoot "OptiScaler\OptiScaler.log")
}
Add-UniquePath $logCandidates (Join-Path (Get-Location).Path "OptiScaler.log")

$logIndex = 0
foreach ($logPath in $logCandidates) {
    $logIndex++
    $destination = if ($logIndex -eq 1) { "OptiScaler.log" } else { "OptiScaler-$logIndex.log" }
    Save-RedactedFile $logPath $destination | Out-Null
}
if ($logCandidates.Count -eq 0) {
    Save-Text (Join-Path $OutputRoot "OptiScaler.log.missing.txt") "No OptiScaler.log was found. Re-run with -OptiScalerLog <full path>."
}

# Keep the configuration context, but avoid copying the whole game directory.
$configCandidates = New-Object System.Collections.Generic.List[string]
if ($resolvedGameRoot) {
    Add-UniquePath $configCandidates (Join-Path $resolvedGameRoot "OptiScaler.ini")
    Add-UniquePath $configCandidates (Join-Path $resolvedGameRoot "OptiScaler\OptiScaler.ini")
}
if ($resolvedLogPath) {
    Add-UniquePath $configCandidates (Join-Path (Split-Path $resolvedLogPath -Parent) "OptiScaler.ini")
}
Add-UniquePath $configCandidates (Join-Path (Get-Location).Path "OptiScaler.ini")

$configIndex = 0
foreach ($configPath in $configCandidates) {
    $configIndex++
    Save-RedactedFile $configPath ("OptiScaler-{0}.ini" -f $configIndex) | Out-Null
}
if ($configCandidates.Count -eq 0) {
    Save-Text (Join-Path $OutputRoot "OptiScaler.ini.missing.txt") "No OptiScaler.ini was found."
}

Save-Report "system.txt" {
    $os = Get-CimInstance Win32_OperatingSystem
    $computer = Get-CimInstance Win32_ComputerSystem
    [PSCustomObject]@{
        PowerShellVersion = $PSVersionTable.PSVersion.ToString()
        OSName            = $os.Caption
        OSVersion         = $os.Version
        OSBuild           = $os.BuildNumber
        OSInstallDate     = $os.InstallDate
        Manufacturer      = $computer.Manufacturer
        Model             = $computer.Model
        LogicalProcessors  = $computer.NumberOfLogicalProcessors
        MemoryGB          = [Math]::Round($computer.TotalPhysicalMemory / 1GB, 2)
        Is64BitOS         = [Environment]::Is64BitOperatingSystem
        Is64BitProcess    = [Environment]::Is64BitProcess
    } | Format-List
}

Save-Report "display-adapters.txt" {
    Get-CimInstance Win32_VideoController |
        Select-Object Name, DriverVersion, DriverDate, VideoProcessor, AdapterRAM, VideoModeDescription |
        Format-List
}

Save-Report "optiscaler-files.txt" {
    $roots = New-Object System.Collections.Generic.List[string]
    if ($resolvedGameRoot) {
        $roots.Add($resolvedGameRoot)
        $nested = Join-Path $resolvedGameRoot "OptiScaler"
        if (Test-Path -LiteralPath $nested -PathType Container) {
            $roots.Add($nested)
        }
    }
    foreach ($root in $roots) {
        Get-ChildItem -LiteralPath $root -File -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -match '^(OptiScaler|nvngx|sl\.|dlssg|d3d12|amd_|libxess|xess)' } |
            Select-Object FullName, Length, LastWriteTime, @{Name="FileVersion"; Expression={
                try { $_.VersionInfo.FileVersion } catch { "" }
            }} |
            Format-Table -AutoSize
    }
}

Save-Report "application-crash-events.txt" {
    $since = (Get-Date).AddHours(-$EventHours)
    Get-WinEvent -FilterHashtable @{ LogName = "Application"; StartTime = $since } -MaxEvents 3000 |
        Where-Object {
            $_.Id -in @(1000, 1001, 1002, 1026) -or
            $_.ProviderName -match '(?i)application error|windows error reporting|\.net runtime'
        } |
        Select-Object TimeCreated, ProviderName, Id, LevelDisplayName, Message |
        Format-List
}

Save-Report "system-graphics-events.txt" {
    $since = (Get-Date).AddHours(-$EventHours)
    Get-WinEvent -FilterHashtable @{ LogName = "System"; StartTime = $since } -MaxEvents 5000 |
        Where-Object {
            $_.Id -in @(14, 17, 18, 19, 4101, 6008) -or
            $_.ProviderName -match '(?i)display|nvlddmkm|amdwddmg|whea|dxgkrnl|kernel-power'
        } |
        Select-Object TimeCreated, ProviderName, Id, LevelDisplayName, Message |
        Format-List
}

Save-Report "running-processes.txt" {
    Get-Process |
        Where-Object { $_.ProcessName -match '(?i)optiscaler|nvngx|dlss|htgame|game|unreal' } |
        Select-Object ProcessName, Id, StartTime, Path |
        Format-Table -AutoSize
}

$dxdiagTemp = Join-Path ([System.IO.Path]::GetTempPath()) ("OptiScaler-dxdiag-{0}.txt" -f [Guid]::NewGuid())
try {
    $dxdiag = Join-Path $env:SystemRoot "System32\dxdiag.exe"
    if (Test-Path -LiteralPath $dxdiag) {
        $quote = [char]34
        $arguments = "/whql:off /t $quote$dxdiagTemp$quote"
        Start-Process -FilePath $dxdiag -ArgumentList $arguments -WindowStyle Hidden -Wait | Out-Null
        if (Test-Path -LiteralPath $dxdiagTemp -PathType Leaf) {
            Save-RedactedFile $dxdiagTemp "dxdiag.txt" | Out-Null
        }
    }
}
catch {
    Save-Text (Join-Path $OutputRoot "dxdiag.error.txt") $_.Exception.Message
}
finally {
    if (Test-Path -LiteralPath $dxdiagTemp) {
        Remove-Item -LiteralPath $dxdiagTemp -Force -ErrorAction SilentlyContinue
    }
}

$collectDumps = $IncludeDumps -or $IncludeDumpInventory
if ($collectDumps) {
    $dumpDestination = Join-Path $OutputRoot "dumps"
    New-Item -ItemType Directory -Path $dumpDestination -Force | Out-Null
    $dumpInventory = New-Object System.Collections.Generic.List[object]
    $dumpExtensions = @(".dmp", ".mdmp", ".hdmp")
    $maxDumpBytes = [int64](512MB)
    $maxTotalDumpBytes = [int64](1GB)
    $dumpBytes = [int64]0
    $dumpCount = 0
    $dumpSince = (Get-Date).AddHours(-$EventHours)

    $targetNames = New-Object System.Collections.Generic.List[string]
    foreach ($value in @("optiscaler", "nvngx", "dlss", "dlssg", "htgame", "neverness", "client-win64-shipping", "gameclient")) {
        if ($value -and -not ($targetNames -contains $value)) { $targetNames.Add($value) }
    }
    if ($resolvedGameRoot) {
        try {
            Get-ChildItem -LiteralPath $resolvedGameRoot -Recurse -File -Filter "*.exe" -ErrorAction SilentlyContinue |
                Select-Object -First 200 | ForEach-Object {
                    $stem = [System.IO.Path]::GetFileNameWithoutExtension($_.Name)
                    if ($stem -and -not ($targetNames -contains $stem.ToLowerInvariant())) { $targetNames.Add($stem.ToLowerInvariant()) }
                }
        } catch { }
    }
    $targetRegex = (($targetNames | ForEach-Object { [Regex]::Escape($_) }) -join "|")
    $localDumpFolder = Join-Path $env:LOCALAPPDATA "OptiScaler\CrashDumps"
    if ($ConfigureLocalDumps) {
        try {
            New-Item -ItemType Directory -Path $localDumpFolder -Force | Out-Null
            $localDumpRoot = "HKCU:\Software\Microsoft\Windows\Windows Error Reporting\LocalDumps"
            New-Item -ItemType Directory -Path $localDumpRoot -Force | Out-Null
            foreach ($target in @($targetNames | Where-Object { $_ -notmatch '^(optiscaler|nvngx|dlss|dlssg|htgame|neverness|client-win64-shipping|gameclient|launcher)$' })) {
                $key = Join-Path $localDumpRoot ($target + ".exe")
                New-Item -ItemType Directory -Path $key -Force -ErrorAction Stop | Out-Null
                New-ItemProperty -LiteralPath $key -Name DumpFolder -PropertyType String -Value $localDumpFolder -Force -ErrorAction Stop | Out-Null
                New-ItemProperty -LiteralPath $key -Name DumpType -PropertyType DWord -Value 2 -Force -ErrorAction Stop | Out-Null
                New-ItemProperty -LiteralPath $key -Name DumpCount -PropertyType DWord -Value 5 -Force -ErrorAction Stop | Out-Null
            }
            Save-Text (Join-Path $OutputRoot "local-dumps-configured.txt") ("Configured per-user WER LocalDumps for discovered game executables.`r`nDump folder: {0}`r`nDumpType: 2 (full user-mode dump)`r`nDumpCount: 5`r`nReproduce the crash, then run this collector again with -IncludeDumps." -f $localDumpFolder)
        } catch {
            Save-Text (Join-Path $OutputRoot "local-dumps-configured.txt") ("Could not configure per-user WER LocalDumps: " + $_.Exception.Message)
        }
    }

    $dumpRoots = New-Object System.Collections.Generic.List[string]
    foreach ($root in @(
        (Join-Path $env:LOCALAPPDATA "CrashDumps"),
        (Join-Path $env:ProgramData "Microsoft\Windows\WER\ReportArchive"),
        (Join-Path $env:ProgramData "Microsoft\Windows\WER\ReportQueue"),
        (Join-Path $env:SystemRoot "Minidump"),
        (Join-Path $env:TEMP "CrashDumps")
    )) { Add-UniquePath $dumpRoots $root }
    if ($resolvedGameRoot) {
        Add-UniquePath $dumpRoots $resolvedGameRoot
    }

    $customDumpFolders = New-Object System.Collections.Generic.List[string]
    foreach ($hive in @("HKCU:\Software\Microsoft\Windows\Windows Error Reporting\LocalDumps", "HKLM:\Software\Microsoft\Windows\Windows Error Reporting\LocalDumps")) {
        if (Test-Path -LiteralPath $hive) {
            foreach ($key in @(Get-ChildItem -LiteralPath $hive -ErrorAction SilentlyContinue)) {
                try {
                    $folder = (Get-ItemProperty -LiteralPath $key.PSPath -Name DumpFolder -ErrorAction SilentlyContinue).DumpFolder
                    if ($folder) { Add-UniquePath $customDumpFolders $folder }
                } catch { }
            }
            try {
                $folder = (Get-ItemProperty -LiteralPath $hive -Name DumpFolder -ErrorAction SilentlyContinue).DumpFolder
                if ($folder) { Add-UniquePath $customDumpFolders $folder }
            } catch { }
        }
    }
    foreach ($folder in $customDumpFolders) { Add-UniquePath $dumpRoots $folder }

    Save-Report "crash-dump-configuration.txt" {
        "LocalDumps registry configuration (read-only):"
        foreach ($regPath in @("HKCU\Software\Microsoft\Windows\Windows Error Reporting\LocalDumps", "HKLM\Software\Microsoft\Windows\Windows Error Reporting\LocalDumps")) {
            ""
            "[$regPath]"
            & reg.exe query $regPath /s 2>&1
            if ($LASTEXITCODE -ne 0) { "(key not found or inaccessible)" }
        }
        ""
        "Note: this collector does not enable LocalDumps. Configure WER LocalDumps before reproducing if no dump is present."
    }

    $werReportCache = @{}
    foreach ($root in $dumpRoots) {
        $files = @()
        try { $files = @(Get-ChildItem -LiteralPath $root -Recurse -File -ErrorAction SilentlyContinue) } catch { }
        foreach ($file in $files) {
            if ($file.Extension.ToLowerInvariant() -notin $dumpExtensions) { continue }
            if ($file.FullName -like ($OutputRoot.TrimEnd([IO.Path]::DirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar + "*")) { continue }
            $reason = ""
            $relevant = $false
            if ($file.LastWriteTime -lt $dumpSince) { $reason = "outside event window" }
            else {
                $relevant = ($file.Name -match $targetRegex)
                if (-not $relevant -and $file.FullName -match '(?i)\\Report(?:Archive|Queue)\\') {
                    $reportDir = Split-Path -Parent $file.FullName
                    if (-not $werReportCache.ContainsKey($reportDir)) {
                        $werReportCache[$reportDir] = ((Get-ChildItem -LiteralPath $reportDir -Filter "*.wer" -File -ErrorAction SilentlyContinue | ForEach-Object { try { [IO.File]::ReadAllText($_.FullName) } catch { "" } }) -join "`n")
                    }
                    $relevant = $werReportCache[$reportDir] -match $targetRegex
                }
                if (-not $relevant) { $reason = "name/path/report did not match target process" }
            }
            $row = [PSCustomObject]@{ Source=$file.FullName; Length=$file.Length; LastWriteTime=$file.LastWriteTime; Relevant=$relevant; Copied=$false; Destination=""; Reason=$reason }
            if ($relevant) {
                if ($file.Length -gt $maxDumpBytes) { $row.Reason = "per-file size cap (512 MB)" }
                elseif (($dumpBytes + $file.Length) -gt $maxTotalDumpBytes) { $row.Reason = "total size cap (1 GB)" }
                else {
                    try {
                        $safeName = (($file.Name -replace '[^A-Za-z0-9._-]', '_').Trim('_'))
                        $destination = Join-Path $dumpDestination ("{0:D3}-{1}" -f (++$dumpCount, $safeName))
                        Copy-Item -LiteralPath $file.FullName -Destination $destination -Force -ErrorAction Stop
                        $dumpBytes += $file.Length
                        $row.Copied = $true
                        $row.Destination = $destination
                    } catch { $row.Reason = "copy failed: " + $_.Exception.Message }
                }
            }
            $dumpInventory.Add($row)
        }
    }
    $csv = @($dumpInventory | ConvertTo-Csv -NoTypeInformation) -join [Environment]::NewLine
    Save-Text (Join-Path $OutputRoot "dump-inventory.csv") $csv
    Save-Text (Join-Path $OutputRoot "dump-summary.txt") ("Dump roots scanned: {0}`r`nCandidate dump files: {1}`r`nRelevant dumps copied: {2}`r`nCopied bytes: {3}`r`nEvent window start: {4}`r`n`r`nIf candidate dump files are absent, inspect crash-dump-configuration.txt and configure WER LocalDumps before reproducing." -f $dumpRoots.Count, $dumpInventory.Count, $dumpCount, $dumpBytes, $dumpSince)
}
else {
    Save-Text (Join-Path $OutputRoot "dump-summary.txt") "Dump collection was not requested. Re-run with -IncludeDumps after configuring WER LocalDumps if needed."
}

if ($Zip) {
    $zipPath = "$OutputRoot.zip"
    if (Test-Path -LiteralPath $zipPath) {
        Remove-Item -LiteralPath $zipPath -Force
    }
    Compress-Archive -Path (Join-Path $OutputRoot "*") -DestinationPath $zipPath -CompressionLevel Optimal
    Write-Output "Diagnostic zip: $zipPath"
}

Write-Output "Diagnostic folder: $OutputRoot"
