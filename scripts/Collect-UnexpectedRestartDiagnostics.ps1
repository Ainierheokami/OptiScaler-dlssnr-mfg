#Requires -Version 5.1

<#
.SYNOPSIS
    Collects Windows diagnostics for an unexpected reboot, reset, or blue screen.

.DESCRIPTION
    The script is read-only. It collects event logs, hardware/driver information,
    power-state information, crash-dump configuration, Reliability Monitor records,
    and inventories/copies Windows minidumps when available.

    It does not upload anything, inspect browser history, collect documents, or copy
    the full MEMORY.DMP. Paths, computer name, and user name are redacted by default.

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Collect-UnexpectedRestartDiagnostics.ps1 -Zip

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Collect-UnexpectedRestartDiagnostics.ps1 -EventHours 336 -Zip

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Collect-UnexpectedRestartDiagnostics.ps1 -NoRedaction -SkipDumps

.NOTES
    Run from an elevated PowerShell window if possible. The script still collects
    useful information without administrator rights, but some event logs and dump
    files may be inaccessible.
#>

[CmdletBinding()]
param(
    [string]$OutputRoot = "",
    [ValidateRange(1, 720)]
    [int]$EventHours = 168,
    [switch]$NoRedaction,
    [switch]$SkipDumps,
    [switch]$IncludeFullSystemLog,
    [switch]$IncludeNetwork,
    [switch]$Zip
)

$ErrorActionPreference = "Continue"
$scriptVersion = "1.1"
$collectedAt = Get-Date
$since = $collectedAt.AddHours(-$EventHours)
$collectionErrors = New-Object System.Collections.Generic.List[string]

function Write-Status {
    param([string]$Message)
    Write-Host ("[{0:HH:mm:ss}] {1}" -f (Get-Date), $Message)
}

function Add-CollectionError {
    param([string]$Message)
    if (-not [string]::IsNullOrWhiteSpace($Message)) {
        $collectionErrors.Add($Message)
        Write-Warning $Message
    }
}

if ([string]::IsNullOrWhiteSpace($OutputRoot)) {
    $desktop = [Environment]::GetFolderPath("Desktop")
    if ([string]::IsNullOrWhiteSpace($desktop)) {
        $desktop = (Get-Location).Path
    }
    $OutputRoot = Join-Path $desktop ("UnexpectedRestart-Diagnostics-{0:yyyyMMdd-HHmmss}" -f $collectedAt)
}

$OutputRoot = [System.IO.Path]::GetFullPath($OutputRoot)
New-Item -ItemType Directory -Path $OutputRoot -Force | Out-Null

$utf8NoBom = New-Object System.Text.UTF8Encoding($false)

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

function Protect-Text {
    param([AllowNull()][string]$Text)

    if ($null -eq $Text) {
        return ""
    }

    if ($NoRedaction) {
        return $Text
    }

    $protected = $Text
    foreach ($entry in ($redactions | Sort-Object { $_.Value.Length } -Descending)) {
        try {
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
        catch {
            # A failed redaction must never stop collection.
        }
    }

    # Also catch profile paths when a log uses a different drive-letter casing.
    $protected = $protected -replace '(?i)([A-Z]:\\Users\\)[^\\\r\n]+', '$1<USER>'
    return $protected
}

function Save-Text {
    param(
        [string]$Path,
        [AllowNull()][string]$Text
    )

    try {
        [System.IO.File]::WriteAllText($Path, (Protect-Text $Text), $utf8NoBom)
    }
    catch {
        Add-CollectionError ("Could not write {0}: {1}" -f $Path, $_.Exception.Message)
    }
}

function Save-Report {
    param(
        [string]$Name,
        [scriptblock]$Collector
    )

    $path = Join-Path $OutputRoot $Name
    try {
        $text = (& $Collector 2>&1 | Out-String -Width 500)
        Save-Text $path $text
    }
    catch {
        Add-CollectionError ("Collector failed for {0}: {1}" -f $Name, $_.Exception.Message)
        Save-Text $path ("Collector failed: " + $_.Exception.Message)
    }
}

function Save-ObjectCsv {
    param(
        [string]$Name,
        [AllowNull()][object[]]$InputObject
    )

    $path = Join-Path $OutputRoot $Name
    try {
        if ($null -eq $InputObject -or $InputObject.Count -eq 0) {
            Save-Text $path "No matching records were found."
            return
        }

        $text = ($InputObject | ConvertTo-Csv -NoTypeInformation | Out-String -Width 1000)
        Save-Text $path $text
    }
    catch {
        Add-CollectionError ("Could not write CSV {0}: {1}" -f $Name, $_.Exception.Message)
        Save-Text $path ("CSV export failed: " + $_.Exception.Message)
    }
}

function Save-NativeCommand {
    param(
        [string]$Name,
        [string]$FilePath,
        [string[]]$Arguments = @()
    )

    $path = Join-Path $OutputRoot $Name
    try {
        if (-not (Get-Command $FilePath -ErrorAction SilentlyContinue)) {
            Save-Text $path ("Command not found: " + $FilePath)
            return
        }

        $output = (& $FilePath @Arguments 2>&1 | Out-String -Width 500)
        Save-Text $path $output
    }
    catch {
        Add-CollectionError ("Could not run {0}: {1}" -f $FilePath, $_.Exception.Message)
        Save-Text $path ("Command failed: " + $_.Exception.Message)
    }
}

function Get-IsAdministrator {
    try {
        $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
        $principal = New-Object Security.Principal.WindowsPrincipal($identity)
        return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    }
    catch {
        return $false
    }
}

function Get-SafeEvents {
    param(
        [string]$LogName,
        [datetime]$StartTime,
        [int]$MaxEvents = 5000,
        [int[]]$Ids = @()
    )

    $filter = @{
        LogName   = $LogName
        StartTime = $StartTime
    }
    if ($Ids.Count -gt 0) {
        $filter.Id = $Ids
    }

    $rawEvents = Get-WinEvent -FilterHashtable $filter -MaxEvents $MaxEvents -ErrorAction Stop
    foreach ($event in $rawEvents) {
        $message = ""
        try {
            $message = $event.Message
        }
        catch {
            $message = "<Event message unavailable>"
        }

        [PSCustomObject]@{
            TimeCreated       = $event.TimeCreated
            LogName           = $event.LogName
            RecordId          = $event.RecordId
            Id                = $event.Id
            Level             = $event.LevelDisplayName
            ProviderName      = $event.ProviderName
            Task              = $event.TaskDisplayName
            Opcode            = $event.OpcodeDisplayName
            Keywords          = ($event.KeywordsDisplayNames -join "; ")
            Message           = $message
        }
    }
}

Write-Status "Writing collection metadata."
$isAdmin = Get-IsAdministrator
$metadata = [ordered]@{
    ScriptVersion       = $scriptVersion
    CollectedAt         = $collectedAt.ToString("o")
    EventWindowStart    = $since.ToString("o")
    EventWindowHours    = $EventHours
    RunningAsAdmin      = $isAdmin
    PowerShellVersion   = $PSVersionTable.PSVersion.ToString()
    OSArchitecture      = $env:PROCESSOR_ARCHITECTURE
    OutputDirectory     = $OutputRoot
    RedactionEnabled    = (-not $NoRedaction)
    MinidumpsCopied     = (-not $SkipDumps)
}
Save-Report "collection-info.txt" {
    [PSCustomObject]$metadata | Format-List
}

Write-Status "Collecting operating system and hardware information."
Save-Report "system.txt" {
    $os = Get-CimInstance Win32_OperatingSystem -ErrorAction Stop
    $computer = Get-CimInstance Win32_ComputerSystem -ErrorAction Stop
    $bios = Get-CimInstance Win32_BIOS -ErrorAction SilentlyContinue
    $cpu = Get-CimInstance Win32_Processor -ErrorAction SilentlyContinue
    $board = Get-CimInstance Win32_BaseBoard -ErrorAction SilentlyContinue
    $product = Get-CimInstance Win32_ComputerSystemProduct -ErrorAction SilentlyContinue
    $installDate = $os.InstallDate
    $lastBoot = $os.LastBootUpTime

    [PSCustomObject]@{
        ComputerName           = $env:COMPUTERNAME
        UserName               = $env:USERNAME
        OSName                 = $os.Caption
        OSVersion              = $os.Version
        OSBuild                = $os.BuildNumber
        OSInstallDate          = $installDate
        LastBootUpTime         = $lastBoot
        Manufacturer           = $computer.Manufacturer
        Model                  = $computer.Model
        SystemFamily           = $product.Version
        BIOSManufacturer       = $bios.Manufacturer
        BIOSVersion            = ($bios.SMBIOSBIOSVersion -join "; ")
        BIOSReleaseDate        = $bios.ReleaseDate
        MotherboardManufacturer = $board.Manufacturer
        MotherboardProduct     = $board.Product
        CPU                    = ($cpu.Name -join "; ")
        LogicalProcessors      = $computer.NumberOfLogicalProcessors
        PhysicalMemoryGB       = [Math]::Round($computer.TotalPhysicalMemory / 1GB, 2)
        Is64BitOS              = [Environment]::Is64BitOperatingSystem
        Is64BitPowerShell      = [Environment]::Is64BitProcess
        CurrentPowerPlan       = ((powercfg /getactivescheme 2>&1) -join " ")
    } | Format-List
}

Save-Report "memory-modules.txt" {
    Get-CimInstance Win32_PhysicalMemory -ErrorAction Stop |
        Select-Object DeviceLocator, BankLabel, Capacity, Speed, ConfiguredClockSpeed, Manufacturer, PartNumber, SerialNumber |
        Format-Table -AutoSize
}

Save-Report "display-adapters.txt" {
    Get-CimInstance Win32_VideoController -ErrorAction Stop |
        Select-Object Name, DriverVersion, DriverDate, VideoProcessor, AdapterRAM, VideoModeDescription |
        Format-List
}

Save-Report "storage.txt" {
    $disks = Get-CimInstance Win32_DiskDrive -ErrorAction SilentlyContinue |
        Select-Object Model, Manufacturer, InterfaceType, MediaType, Size, Status, FirmwareRevision
    $disks | Format-Table -AutoSize

    if (Get-Command Get-PhysicalDisk -ErrorAction SilentlyContinue) {
        "`r`n--- Get-PhysicalDisk ---"
        Get-PhysicalDisk -ErrorAction SilentlyContinue |
            Select-Object FriendlyName, MediaType, HealthStatus, OperationalStatus, Size, BusType |
            Format-Table -AutoSize
    }
}

Save-Report "hotfixes.txt" {
    Get-HotFix -ErrorAction Stop |
        Sort-Object InstalledOn -Descending |
        Select-Object HotFixID, Description, InstalledOn, InstalledBy |
        Format-Table -AutoSize
}

Write-Status "Collecting event logs for the last $EventHours hour(s)."
$systemEvents = @()
try {
    $systemEvents = @(Get-SafeEvents -LogName "System" -StartTime $since -MaxEvents 12000)
}
catch {
    if ($_.Exception.Message -notmatch "No events were found") { Add-CollectionError ("Could not read System event log: " + $_.Exception.Message) }
}

$applicationEvents = @()
try {
    $applicationEvents = @(Get-SafeEvents -LogName "Application" -StartTime $since -MaxEvents 8000)
}
catch {
    if ($_.Exception.Message -notmatch "No events were found") { Add-CollectionError ("Could not read Application event log: " + $_.Exception.Message) }
}

$restartIds = @(12, 13, 41, 42, 43, 46, 1074, 1076, 6005, 6006, 6008, 1001, 17, 18, 19, 20, 21, 22, 25, 4101, 14, 15, 7031, 7034)
$restartProviderPattern = '(?i)kernel-power|eventlog|bugcheck|whea|volmgr|user32|display|nvlddmkm|amdwddmg|dxgkrnl|service control manager|windowsupdateclient'
$restartEvents = @(
    $systemEvents |
        Where-Object { ($_.Id -in $restartIds) -or ($_.ProviderName -match $restartProviderPattern) } |
        Sort-Object TimeCreated
)
Save-ObjectCsv "restart-relevant-system-events.csv" $restartEvents

$criticalEvents = @(
    $systemEvents |
        Where-Object { $_.Level -in @("Critical", "Error", "Warning") } |
        Sort-Object TimeCreated
)
Save-ObjectCsv "system-warning-error-critical-events.csv" $criticalEvents

$applicationCrashEvents = @(
    $applicationEvents |
        Where-Object {
            ($_.Id -in @(1000, 1001, 1002, 1026)) -or
            ($_.ProviderName -match '(?i)application error|windows error reporting|\.net runtime|application hang')
        } |
        Sort-Object TimeCreated
)
Save-ObjectCsv "application-crash-events.csv" $applicationCrashEvents

if ($IncludeFullSystemLog) {
    Save-ObjectCsv "system-events-full-window.csv" ($systemEvents | Sort-Object TimeCreated)
}

Save-Report "event-highlights.txt" {
    if ($restartEvents.Count -eq 0) {
        "No restart-relevant System events matched the built-in filter."
    }
    else {
        $restartEvents | Format-List
    }
}

Write-Status "Collecting Reliability Monitor records."
try {
    $reliability = @(Get-CimInstance -ClassName Win32_ReliabilityRecords -ErrorAction Stop |
        Where-Object { $_.TimeGenerated -ge $since } |
        Select-Object TimeGenerated, SourceName, EventIdentifier, ProductName, Message, User, Logfile |
        Sort-Object TimeGenerated)
    Save-ObjectCsv "reliability-monitor-records.csv" $reliability
}
catch {
    Add-CollectionError ("Could not read Reliability Monitor records: " + $_.Exception.Message)
    Save-Text (Join-Path $OutputRoot "reliability-monitor-records.csv") ("Unavailable: " + $_.Exception.Message)
}

Write-Status "Collecting power and boot-state information."
Save-NativeCommand "powercfg-lastwake.txt" "powercfg.exe" @("/lastwake")
Save-NativeCommand "powercfg-waketimers.txt" "powercfg.exe" @("/waketimers")
Save-NativeCommand "powercfg-requests.txt" "powercfg.exe" @("/requests")
Save-NativeCommand "powercfg-active-scheme.txt" "powercfg.exe" @("/getactivescheme")
Save-NativeCommand "powercfg-schemes.txt" "powercfg.exe" @("/list")
Save-NativeCommand "systeminfo.txt" "systeminfo.exe" @()

Save-Report "crash-dump-configuration.txt" {
    $crashControl = Get-ItemProperty -Path "HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl" -ErrorAction Stop
    $werLocalDumps = Get-ChildItem -Path "HKLM:\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps" -ErrorAction SilentlyContinue |
        ForEach-Object {
            Get-ItemProperty -LiteralPath $_.PSPath -ErrorAction SilentlyContinue |
                Select-Object PSPath, DumpCount, DumpFolder, DumpType, CustomDumpFlags
        }

    "--- CrashControl ---"
    $crashControl |
        Select-Object CrashDumpEnabled, DumpFile, MinidumpDir, AutoReboot, LogEvent, DisplayDisabled, AlwaysKeepMemoryDump |
        Format-List
    "--- WER LocalDumps ---"
    if ($null -eq $werLocalDumps -or $werLocalDumps.Count -eq 0) {
        "No per-application WER LocalDumps configuration found."
    }
    else {
        $werLocalDumps | Format-List
    }
}

Write-Status "Collecting driver inventory."
Save-NativeCommand "drivers.csv" "driverquery.exe" @("/v", "/fo", "csv", "/si")
Save-Report "signed-display-and-system-drivers.txt" {
    if (Get-Command Get-CimInstance -ErrorAction SilentlyContinue) {
        Get-CimInstance Win32_PnPSignedDriver -ErrorAction Stop |
            Where-Object { $_.DeviceClass -in @("DISPLAY", "SYSTEM", "SCSIAdapter", "Net") } |
            Select-Object DeviceName, DeviceClass, DriverVersion, DriverDate, Manufacturer, InfName, IsSigned |
            Sort-Object DeviceClass, DeviceName |
            Format-Table -AutoSize
    }
}

if ($IncludeNetwork) {
    Save-Report "network-adapters.txt" {
        Get-CimInstance Win32_NetworkAdapter -ErrorAction Stop |
            Where-Object { $_.PhysicalAdapter -eq $true -or $_.NetEnabled -eq $true } |
            Select-Object Name, Manufacturer, AdapterType, MACAddress, Speed, DriverVersion, NetConnectionStatus |
            Format-Table -AutoSize
    }
}
else {
    Save-Text (Join-Path $OutputRoot "network-adapters.txt") "Not collected. Re-run with -IncludeNetwork if network-driver diagnostics are needed."
}

Write-Status "Collecting Windows minidumps and dump inventories."
$dumpInventory = New-Object System.Collections.Generic.List[object]
$dumpRoots = @(
    @{ Name = "WindowsMinidump"; Path = (Join-Path $env:SystemRoot "Minidump") },
    @{ Name = "LiveKernelReports"; Path = (Join-Path $env:SystemRoot "LiveKernelReports") },
    @{ Name = "UserCrashDumps"; Path = (Join-Path $env:LOCALAPPDATA "CrashDumps") },
    @{ Name = "WERReportQueue"; Path = (Join-Path $env:ProgramData "Microsoft\Windows\WER\ReportQueue") }
)

foreach ($root in $dumpRoots) {
    if (Test-Path -LiteralPath $root.Path -PathType Container) {
        try {
            Get-ChildItem -LiteralPath $root.Path -Recurse -File -ErrorAction SilentlyContinue |
                Where-Object { $_.Extension -in @(".dmp", ".mdmp", ".wer") } |
                Sort-Object LastWriteTime -Descending |
                Select-Object -First 200 |
                ForEach-Object {
                    $dumpInventory.Add([PSCustomObject]@{
                        Category       = $root.Name
                        Path           = $_.FullName
                        Name           = $_.Name
                        Extension      = $_.Extension
                        Length         = $_.Length
                        LastWriteTime  = $_.LastWriteTime
                        Copied         = $false
                    })
                }
        }
        catch {
            Add-CollectionError ("Could not inventory {0}: {1}" -f $root.Path, $_.Exception.Message)
        }
    }
}

$memoryDumpPath = Join-Path $env:SystemRoot "MEMORY.DMP"
if (Test-Path -LiteralPath $memoryDumpPath -PathType Leaf) {
    try {
        $memoryDump = Get-Item -LiteralPath $memoryDumpPath -ErrorAction Stop
        $dumpInventory.Add([PSCustomObject]@{
            Category       = "FullMemoryDump"
            Path           = $memoryDump.FullName
            Name           = $memoryDump.Name
            Extension      = $memoryDump.Extension
            Length         = $memoryDump.Length
            LastWriteTime  = $memoryDump.LastWriteTime
            Copied         = $false
        })
    }
    catch {
        Add-CollectionError ("Could not inspect MEMORY.DMP: " + $_.Exception.Message)
    }
}

if (-not $SkipDumps) {
    $dumpDestination = Join-Path $OutputRoot "minidumps"
    New-Item -ItemType Directory -Path $dumpDestination -Force | Out-Null
    $toCopy = @($dumpInventory | Where-Object { $_.Category -eq "WindowsMinidump" -and $_.Extension -in @(".dmp", ".mdmp") } | Sort-Object LastWriteTime -Descending | Select-Object -First 20)
    foreach ($entry in $toCopy) {
        try {
            Copy-Item -LiteralPath $entry.Path -Destination (Join-Path $dumpDestination $entry.Name) -Force -ErrorAction Stop
            $entry.Copied = $true
        }
        catch {
            Add-CollectionError ("Could not copy minidump {0}: {1}" -f $entry.Path, $_.Exception.Message)
        }
    }
    if (Test-Path -LiteralPath $memoryDumpPath -PathType Leaf) {
        Add-CollectionError "MEMORY.DMP was found but was not copied because it can be very large."
    }
}
else {
    $skipDumpDirectory = Join-Path $OutputRoot "minidumps"
    New-Item -ItemType Directory -Path $skipDumpDirectory -Force | Out-Null
    Save-Text (Join-Path $skipDumpDirectory "README.txt") "Minidump copying was disabled with -SkipDumps."
}
Save-ObjectCsv "dump-inventory.csv" $dumpInventory.ToArray()

Write-Status "Collecting DirectX diagnostic information."
$dxdiagTemp = Join-Path ([System.IO.Path]::GetTempPath()) ("UnexpectedRestart-dxdiag-{0}.txt" -f [Guid]::NewGuid())
try {
    $dxdiag = Join-Path $env:SystemRoot "System32\dxdiag.exe"
    if (Test-Path -LiteralPath $dxdiag) {
        $quote = [char]34
        $arguments = "/whql:off /t $quote$dxdiagTemp$quote"
        Start-Process -FilePath $dxdiag -ArgumentList $arguments -WindowStyle Hidden -Wait | Out-Null
        if (Test-Path -LiteralPath $dxdiagTemp -PathType Leaf) {
            Save-Text (Join-Path $OutputRoot "dxdiag.txt") ([System.IO.File]::ReadAllText($dxdiagTemp))
        }
    }
    else {
        Save-Text (Join-Path $OutputRoot "dxdiag.txt") "dxdiag.exe was not found."
    }
}
catch {
    Add-CollectionError ("Could not collect dxdiag: " + $_.Exception.Message)
    Save-Text (Join-Path $OutputRoot "dxdiag.txt") ("dxdiag collection failed: " + $_.Exception.Message)
}
finally {
    if (Test-Path -LiteralPath $dxdiagTemp) {
        Remove-Item -LiteralPath $dxdiagTemp -Force -ErrorAction SilentlyContinue
    }
}

$summaryLines = New-Object System.Collections.Generic.List[string]
$summaryLines.Add("Unexpected restart diagnostic collection")
$summaryLines.Add(("Collected: {0}" -f $collectedAt.ToString("o")))
$summaryLines.Add(("Event window: {0} through {1}" -f $since.ToString("o"), $collectedAt.ToString("o")))
$summaryLines.Add(("Output: {0}" -f $OutputRoot))
$summaryLines.Add(("Administrator: {0}" -f $isAdmin))
$summaryLines.Add(("Redaction enabled: {0}" -f (-not $NoRedaction)))
$summaryLines.Add("")
$summaryLines.Add("Most useful files to send for analysis:")
$summaryLines.Add("  restart-relevant-system-events.csv")
$summaryLines.Add("  event-highlights.txt")
$summaryLines.Add("  reliability-monitor-records.csv")
$summaryLines.Add("  crash-dump-configuration.txt")
$summaryLines.Add("  dump-inventory.csv")
$summaryLines.Add("  minidumps\*.dmp (if present)")
$summaryLines.Add("  system.txt, display-adapters.txt, storage.txt, drivers.csv")
$summaryLines.Add("")
if ($collectionErrors.Count -gt 0) {
    $summaryLines.Add("Collection warnings/errors:")
    foreach ($errorText in $collectionErrors) {
        $summaryLines.Add("- " + $errorText)
    }
}
else {
    $summaryLines.Add("No collection errors were reported.")
}
Save-Text (Join-Path $OutputRoot "README.txt") ($summaryLines -join [Environment]::NewLine)

if ($Zip) {
    Write-Status "Creating ZIP archive."
    $zipPath = "$OutputRoot.zip"
    try {
        if (Test-Path -LiteralPath $zipPath) {
            Remove-Item -LiteralPath $zipPath -Force -ErrorAction Stop
        }
        Compress-Archive -Path (Join-Path $OutputRoot "*") -DestinationPath $zipPath -CompressionLevel Optimal -ErrorAction Stop
        Write-Host ("ZIP archive: {0}" -f $zipPath)
    }
    catch {
        Add-CollectionError ("Could not create ZIP archive: " + $_.Exception.Message)
    }
}

Write-Host ""
Write-Host ("Diagnostic folder: {0}" -f $OutputRoot) -ForegroundColor Green
if ($Zip -and (Test-Path -LiteralPath "$OutputRoot.zip")) {
    Write-Host ("Diagnostic ZIP:    {0}" -f "$OutputRoot.zip") -ForegroundColor Green
}
if ($collectionErrors.Count -gt 0) {
    Write-Host ("Completed with {0} warning(s). See README.txt." -f $collectionErrors.Count) -ForegroundColor Yellow
}
else {
    Write-Host "Completed without collection errors." -ForegroundColor Green
}
