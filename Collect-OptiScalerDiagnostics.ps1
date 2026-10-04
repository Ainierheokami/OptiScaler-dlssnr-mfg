#Requires -Version 5.1
<#
.SYNOPSIS
Collect a privacy-conscious OptiScaler crash bundle without requiring arguments.
#>
[CmdletBinding()]
param(
    [string]$InstallRoot = "",
    [string]$GameRoot = "",
    [string]$OutputRoot = "",
    [ValidateRange(1, 336)][int]$EventHours = 1,
    [switch]$NoRedaction,
    [switch]$IncludeDumps,
    [switch]$ConfigureLocalDumps,
    [switch]$Zip
)
$ErrorActionPreference = "Stop"
$scriptVersion = "2.3"
$collectedAt = Get-Date
$since = $collectedAt.AddHours(-$EventHours)
if ([string]::IsNullOrWhiteSpace($InstallRoot)) { $InstallRoot = $GameRoot }
if ([string]::IsNullOrWhiteSpace($InstallRoot)) { $InstallRoot = (Split-Path -Parent $MyInvocation.MyCommand.Path) }
function Resolve-ExistingPath([string]$Path) { try { if ($Path) { return (Resolve-Path -LiteralPath $Path -ErrorAction Stop).Path } } catch {} return $null }
$resolvedInstallRoot = Resolve-ExistingPath $InstallRoot
if (-not $resolvedInstallRoot) { throw "Installation folder not found: $InstallRoot" }
if ([string]::IsNullOrWhiteSpace($OutputRoot)) {
    # Keep the bundle beside the shipped collector so the uninstaller can remove it.
    $OutputRoot = Join-Path $resolvedInstallRoot ("OptiScaler-Diagnostics-{0:yyyyMMdd-HHmmss}" -f $collectedAt)
}
$OutputRoot = [IO.Path]::GetFullPath($OutputRoot)
New-Item -ItemType Directory -Path $OutputRoot -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $OutputRoot "application-logs") -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $OutputRoot "dumps") -Force | Out-Null
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
$redactions = New-Object System.Collections.Generic.List[object]
function Add-Redaction([string]$Value,[string]$Replacement) { if (-not $NoRedaction -and $Value) { $redactions.Add([PSCustomObject]@{Value=$Value;Replacement=$Replacement}) } }
Add-Redaction $env:USERPROFILE "<USERPROFILE>"; Add-Redaction $env:USERNAME "<USERNAME>"; Add-Redaction $env:COMPUTERNAME "<COMPUTERNAME>"; Add-Redaction ([Environment]::MachineName) "<COMPUTERNAME>"; Add-Redaction $resolvedInstallRoot "<INSTALL_ROOT>"
function Protect-Text([AllowNull()][string]$Text) {
    if ($null -eq $Text) { return "" }; if ($NoRedaction) { return $Text }; $result=$Text
    foreach($entry in ($redactions | Sort-Object { $_.Value.Length } -Descending)) { $result=[Regex]::Replace($result,[Regex]::Escape($entry.Value),[System.Text.RegularExpressions.MatchEvaluator]{param($m) $entry.Replacement},[Text.RegularExpressions.RegexOptions]::IgnoreCase) }
    return ($result -replace '(?i)([A-Z]:\\Users\\)[^\\\r\n]+','$1<USER>')
}
function Save-Text([string]$Path,[AllowNull()][string]$Text) { [IO.File]::WriteAllText($Path,(Protect-Text $Text),$utf8NoBom) }
function Save-Report([string]$Name,[scriptblock]$Collector) { try { Save-Text (Join-Path $OutputRoot $Name) ((& $Collector 2>&1 | Out-String -Width 400)) } catch { Save-Text (Join-Path $OutputRoot $Name) ("Collector failed: " + $_.Exception.Message) } }
function SafeName([string]$Name) { return (($Name -replace '[^A-Za-z0-9._-]','_').Trim('_')) }
function Copy-RedactedText([string]$Source,[string]$Destination) { try { Save-Text $Destination ([IO.File]::ReadAllText($Source)); return $true } catch { Save-Text ($Destination+'.error.txt') $_.Exception.Message; return $false } }

# Scan the installation folder for executable names. These names drive log/dump matching.
$executables = @()
try { $executables = @(Get-ChildItem -LiteralPath $resolvedInstallRoot -Recurse -File -Filter *.exe -ErrorAction SilentlyContinue | Where-Object { $_.FullName -notlike "$OutputRoot*" } | Select-Object -First 500) } catch {}
$exeStems = New-Object System.Collections.Generic.List[string]
foreach($exe in $executables) { $stem=[IO.Path]::GetFileNameWithoutExtension($exe.Name); if($stem -and -not ($exeStems -contains $stem)) { $exeStems.Add($stem) } }
$keywords = @('optiscaler','htgame','client-win64-shipping','neverness','gameclient','launcher')
$matchNames = @($exeStems + $keywords) | Where-Object { $_ } | ForEach-Object { $_.ToLowerInvariant() } | Select-Object -Unique
$exeReport = @($executables | Select-Object FullName,Name,Length,LastWriteTime,@{N='FileVersion';E={try{$_.VersionInfo.FileVersion}catch{''}}})
Save-Text (Join-Path $OutputRoot 'discovered-executables.txt') (($exeReport | Format-List | Out-String -Width 400))

$manifest = @"
OptiScaler diagnostic bundle
===========================
Collector version : $scriptVersion
Collected at      : $collectedAt
Event window      : last $EventHours hour(s), since $since
Installation root : $resolvedInstallRoot
Executable scan   : $($executables.Count) executable(s), $($exeStems.Count) unique name(s)
Redaction enabled : $(-not $NoRedaction)

The bundle contains recent application logs, OptiScaler configuration context, Windows crash/event reports,
and recent relevant user-mode dump files. Complete MEMORY.DMP files are never copied. No data was uploaded.
Paths, usernames, and computer names are redacted by default. Review the bundle before sharing it.
"@
Save-Text (Join-Path $OutputRoot 'README.txt') $manifest

# Copy small text logs near each discovered executable and known OptiScaler files.
$copied = New-Object System.Collections.Generic.List[string]; $index=0
foreach($exe in $executables) {
    $dir=$exe.DirectoryName
    $files=@(Get-ChildItem -LiteralPath $dir -File -ErrorAction SilentlyContinue | Where-Object {
        (($_.Extension -eq '.ini') -or ($_.LastWriteTime -ge $since -and $_.Extension -in @('.log','.txt','.json'))) -and ($_.Name -match '(?i)optiscaler|nvngx|crash|error|fatal|log' -or $_.BaseName -ieq ([IO.Path]::GetFileNameWithoutExtension($exe.Name)))
    } | Sort-Object LastWriteTime -Descending | Select-Object -First 40)
    foreach($file in $files) {
        if($copied -contains $file.FullName) { continue }; $copied.Add($file.FullName); $index++
        Copy-RedactedText $file.FullName (Join-Path $OutputRoot ("application-logs\{0:D3}-{1}" -f $index,(SafeName $file.Name))) | Out-Null
    }
}
$known=@(Get-ChildItem -LiteralPath $resolvedInstallRoot -Recurse -File -ErrorAction SilentlyContinue | Where-Object { ($_.Name -match '(?i)^OptiScaler.*\.(log|ini|txt)$|^nvngx.*\.log$') -and ($_.Extension -eq '.ini' -or $_.LastWriteTime -ge $since) } | Select-Object -First 100)
foreach($file in $known) { if($copied -contains $file.FullName){continue}; $copied.Add($file.FullName);$index++; Copy-RedactedText $file.FullName (Join-Path $OutputRoot ("application-logs\{0:D3}-{1}" -f $index,(SafeName $file.Name))) | Out-Null }
Save-Text (Join-Path $OutputRoot 'application-log-index.txt') (($copied | ForEach-Object { $_ }) -join [Environment]::NewLine)
if($copied.Count -eq 0) { Save-Text (Join-Path $OutputRoot 'application-logs\none-found.txt') 'No matching recent application log files were found near scanned executables.' }

Save-Report 'system.txt' { Get-CimInstance Win32_OperatingSystem | Select-Object Caption,Version,BuildNumber,OSArchitecture,LastBootUpTime | Format-List; Get-CimInstance Win32_ComputerSystem | Select-Object Manufacturer,Model,@{N='MemoryGB';E={[Math]::Round($_.TotalPhysicalMemory/1GB,2)}} | Format-List }
Save-Report 'display-adapters.txt' { Get-CimInstance Win32_VideoController | Select-Object Name,DriverVersion,DriverDate,VideoProcessor,AdapterRAM,VideoModeDescription | Format-List }
Save-Report 'running-processes.txt' { Get-Process | Where-Object { $_.ProcessName -match '(?i)optiscaler|nvngx|dlss|game|unreal|htgame|client' } | Select-Object ProcessName,Id,StartTime,Path | Format-Table -AutoSize }
Save-Report 'application-crash-events.txt' { Get-WinEvent -FilterHashtable @{LogName='Application';StartTime=$since} -MaxEvents 3000 | Where-Object { $_.Id -in @(1000,1001,1002,1026) -or $_.ProviderName -match '(?i)application error|windows error reporting|\.net runtime' -or $_.Message -match ('(?i)'+(($matchNames | ForEach-Object {[Regex]::Escape($_)}) -join '|')) } | Select-Object TimeCreated,ProviderName,Id,LevelDisplayName,Message | Format-List }
Save-Report 'system-graphics-events.txt' { Get-WinEvent -FilterHashtable @{LogName='System';StartTime=$since} -MaxEvents 5000 | Where-Object { $_.Id -in @(14,17,18,19,4101,6008) -or $_.ProviderName -match '(?i)display|nvlddmkm|amdwddmg|whea|dxgkrnl|kernel-power' } | Select-Object TimeCreated,ProviderName,Id,LevelDisplayName,Message | Format-List }

# Inventory and copy relevant recent user-mode dumps; skip full memory dumps and cap size.
# WER often gives the dump a generic name, so matching only the dump filename misses the crash.
$dumpRoots = New-Object System.Collections.Generic.List[string]
$dumpCandidates = @(
    (Join-Path $env:LOCALAPPDATA 'CrashDumps'),
    (Join-Path $env:ProgramData 'CrashDumps'),
    (Join-Path $env:ProgramData 'Microsoft\Windows\WER\ReportArchive'),
    (Join-Path $env:ProgramData 'Microsoft\Windows\WER\ReportQueue'),
    (Join-Path $env:ProgramData 'Microsoft\Windows\WER\Temp'),
    (Join-Path $env:SystemRoot 'Minidump'),
    (Join-Path $env:SystemRoot 'LiveKernelReports'),
    (Join-Path $env:TEMP 'CrashDumps'),
    (Join-Path $env:USERPROFILE 'AppData\Local\CrashDumps'),
    $resolvedInstallRoot
)
foreach($root in $dumpCandidates) {
    try {
        $resolved = (Resolve-Path -LiteralPath $root -ErrorAction Stop).Path
        if(-not ($dumpRoots -contains $resolved)) { $dumpRoots.Add($resolved) }
    } catch {}
}
$customDumpFolders = New-Object System.Collections.Generic.List[string]
foreach($hive in @('HKCU:\Software\Microsoft\Windows\Windows Error Reporting\LocalDumps','HKLM:\Software\Microsoft\Windows\Windows Error Reporting\LocalDumps')) {
    if(Test-Path -LiteralPath $hive) {
        foreach($key in @(Get-ChildItem -LiteralPath $hive -ErrorAction SilentlyContinue)) {
            try {
                $folder=(Get-ItemProperty -LiteralPath $key.PSPath -Name DumpFolder -ErrorAction SilentlyContinue).DumpFolder
                if($folder) {
                    $resolved=(Resolve-Path -LiteralPath $folder -ErrorAction SilentlyContinue).Path
                    if($resolved -and -not ($customDumpFolders -contains $resolved)) { $customDumpFolders.Add($resolved) }
                }
            } catch {}
        }
        try {
            $folder=(Get-ItemProperty -LiteralPath $hive -Name DumpFolder -ErrorAction SilentlyContinue).DumpFolder
            if($folder) {
                $resolved=(Resolve-Path -LiteralPath $folder -ErrorAction SilentlyContinue).Path
                if($resolved -and -not ($customDumpFolders -contains $resolved)) { $customDumpFolders.Add($resolved) }
            }
        } catch {}
    }
}
foreach($root in $customDumpFolders) { if(-not ($dumpRoots -contains $root)) { $dumpRoots.Add($root) } }
Save-Text (Join-Path $OutputRoot 'dump-roots.txt') (($dumpRoots | ForEach-Object { $_ }) -join [Environment]::NewLine)
Save-Report 'crash-dump-configuration.txt' {
    'LocalDumps registry configuration (read-only):'
    foreach($regPath in @('HKCU\Software\Microsoft\Windows\Windows Error Reporting\LocalDumps','HKLM\Software\Microsoft\Windows\Windows Error Reporting\LocalDumps')) {
        ''
        "[$regPath]"
        & reg.exe query $regPath /s 2>&1
        if($LASTEXITCODE -ne 0) { '(key not found or inaccessible)' }
    }
    ''
    'This collector only changes registry settings when -ConfigureLocalDumps is supplied.'
}
$dumpRows=New-Object System.Collections.Generic.List[object]
$dumpCount=0
$dumpBytes=[int64]0
$maxDumpBytes=[int64](512MB)
$maxTotalDumpBytes=[int64]1GB
$dumpExtensions=@('.dmp','.mdmp','.hdmp')
$targetRegex=(($matchNames | ForEach-Object {[Regex]::Escape($_)}) -join '|')
$werReportCache=@{}
$copiedDumpKeys=@{}
$installPrefix=$resolvedInstallRoot.TrimEnd([IO.Path]::DirectorySeparatorChar,[IO.Path]::AltDirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar
$dumpScanErrors=New-Object System.Collections.Generic.List[string]
if($ConfigureLocalDumps) {
    try {
        $localDumpFolder=Join-Path $env:LOCALAPPDATA 'OptiScaler\CrashDumps'
        New-Item -ItemType Directory -Path $localDumpFolder -Force | Out-Null
        $localDumpRoot='HKCU:\Software\Microsoft\Windows\Windows Error Reporting\LocalDumps'
        New-Item -ItemType Directory -Path $localDumpRoot -Force | Out-Null
        foreach($exe in @($executables)) {
            $key=Join-Path $localDumpRoot $exe.Name
            New-Item -ItemType Directory -Path $key -Force -ErrorAction Stop | Out-Null
            New-ItemProperty -LiteralPath $key -Name DumpFolder -PropertyType String -Value $localDumpFolder -Force -ErrorAction Stop | Out-Null
            New-ItemProperty -LiteralPath $key -Name DumpType -PropertyType DWord -Value 2 -Force -ErrorAction Stop | Out-Null
            New-ItemProperty -LiteralPath $key -Name DumpCount -PropertyType DWord -Value 5 -Force -ErrorAction Stop | Out-Null
        }
        Save-Text (Join-Path $OutputRoot 'local-dumps-configured.txt') (('Configured per-user WER LocalDumps for discovered executables.`r`nDump folder: {0}`r`nDumpType: 2 (full user-mode dump)`r`nDumpCount: 5`r`nReproduce the crash, then run this collector again with -IncludeDumps.' -f $localDumpFolder))
    } catch {
        Save-Text (Join-Path $OutputRoot 'local-dumps-configured.txt') ('Could not configure per-user WER LocalDumps: '+$_.Exception.Message)
    }
}
foreach($root in $dumpRoots) {
    $files = @()
    try {
        $files = @(Get-ChildItem -LiteralPath $root -Recurse -File -ErrorAction Stop | Where-Object { $_.Extension.ToLowerInvariant() -in $dumpExtensions })
    } catch {
        $dumpScanErrors.Add(('{0}: {1}' -f $root, $_.Exception.Message))
        $files = @(Get-ChildItem -LiteralPath $root -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension.ToLowerInvariant() -in $dumpExtensions })
    }
    foreach($file in $files) {
        $outputPrefix=$OutputRoot.TrimEnd([IO.Path]::DirectorySeparatorChar,[IO.Path]::AltDirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar
        if($file.FullName.StartsWith($outputPrefix,[StringComparison]::OrdinalIgnoreCase)) { continue }
        # Earlier bundles sit beside this one and match the 'optiscaler' keyword; re-copying them
        # nested every previous run's dumps into the new bundle.
        if($file.FullName -match '(?i)[\\/]OptiScaler-Diagnostics-\d{8}-\d{6}[\\/]') { continue }
        $isWer = $file.FullName -match '(?i)\\Report(?:Archive|Queue|Temp)\\'
        $reportText=''
        $reportTime=$null
        $reportDirectoryTime=$null
        if($isWer) {
            $reportDir=Split-Path -Parent $file.FullName
            if(-not $werReportCache.ContainsKey($reportDir)) {
                $werFiles=@(Get-ChildItem -LiteralPath $reportDir -Filter '*.wer' -File -ErrorAction SilentlyContinue)
                $werReportCache[$reportDir]=[PSCustomObject]@{
                    Text=(($werFiles | ForEach-Object { try { [IO.File]::ReadAllText($_.FullName) } catch { '' } }) -join "`n")
                    Time=($werFiles | Sort-Object LastWriteTime -Descending | Select-Object -First 1).LastWriteTime
                    DirectoryTime=(Get-Item -LiteralPath $reportDir -ErrorAction SilentlyContinue).LastWriteTime
                }
            }
            $reportText=$werReportCache[$reportDir].Text
            $reportTime=$werReportCache[$reportDir].Time
            $reportDirectoryTime=$werReportCache[$reportDir].DirectoryTime
        }
        $eventTime=$file.LastWriteTime
        if($reportTime -and $reportTime -gt $eventTime) { $eventTime=$reportTime }
        if($reportDirectoryTime -and $reportDirectoryTime -gt $eventTime) { $eventTime=$reportDirectoryTime }
        $recent=($eventTime -ge $since)
        # Kernel and watchdog reports (GPU TDRs) are system-wide evidence for a graphics hang. The
        # per-user CrashDumps folder holds every application's dumps, so it needs a name match.
        $knownCrashFolder=($root -match '(?i)(?:Minidump|LiveKernelReports)$')
        # Dumps the game's own crash reporter writes inside the installation (CrashSight, Unreal
        # Saved\Crashes, ...) are named after the reporter rather than the executable.
        $insideInstall=$file.FullName.StartsWith($installPrefix,[StringComparison]::OrdinalIgnoreCase)
        $nameMatch=($targetRegex -and $file.Name -match $targetRegex)
        $pathMatch=($targetRegex -and $file.FullName -match $targetRegex)
        $reportMatch=($targetRegex -and $reportText -match $targetRegex)
        $relevant=$false
        $reason=''
        if(-not $recent) { $reason='outside event window' }
        elseif($nameMatch -or $pathMatch -or $reportMatch) { $relevant=$true; $reason='matched target process metadata' }
        elseif($insideInstall) { $relevant=$true; $reason='recent dump written inside the game installation' }
        elseif($knownCrashFolder) { $relevant=$true; $reason='recent kernel/watchdog report' }
        else { $reason='name/path/report did not match target process' }
        $row=[PSCustomObject]@{Source=$file.FullName;Length=$file.Length;LastWriteTime=$file.LastWriteTime;EvidenceTime=$eventTime;Relevant=$relevant;Copied=$false;Destination='';Reason=$reason}
        $dumpKey=('{0}|{1}|{2:o}' -f $file.Name.ToLowerInvariant(),$file.Length,$file.LastWriteTimeUtc)
        if($IncludeDumps -and $relevant) {
            if($copiedDumpKeys.ContainsKey($dumpKey)) { $row.Reason='duplicate of an already copied dump' }
            elseif($file.Length -gt $maxDumpBytes) { $row.Reason='per-file size cap (512 MB)' }
            elseif(($dumpBytes+$file.Length) -gt $maxTotalDumpBytes) { $row.Reason='total size cap (1 GB)' }
            else {
                try {
                    $dest=Join-Path $OutputRoot ("dumps\{0:D3}-{1}" -f (++$dumpCount,(SafeName $file.Name)))
                    Copy-Item -LiteralPath $file.FullName -Destination $dest -Force -ErrorAction Stop
                    $dumpBytes+=$file.Length
                    $copiedDumpKeys[$dumpKey]=$true
                    $row.Copied=$true
                    $row.Destination=$dest
                } catch { $row.Reason='copy failed: '+$_.Exception.Message }
            }
        }
        $dumpRows.Add($row)
    }
}
Save-Text (Join-Path $OutputRoot 'dump-scan-errors.txt') (($dumpScanErrors | ForEach-Object { $_ }) -join [Environment]::NewLine)
Save-Text (Join-Path $OutputRoot 'dump-inventory.csv') (($dumpRows | ConvertTo-Csv -NoTypeInformation) -join [Environment]::NewLine)
Save-Text (Join-Path $OutputRoot 'dump-summary.txt') (("Dump roots scanned: {0}`r`nCandidate dump files: {1}`r`nRelevant dumps copied: {2}`r`nCopied bytes: {3}`r`nDump copying requested: {4}`r`nLocalDumps configured this run: {5}`r`nIf no dump is present, run the collector with -ConfigureLocalDumps, reproduce the crash, then run it again with -IncludeDumps." -f $dumpRoots.Count,$dumpRows.Count,$dumpCount,$dumpBytes,$IncludeDumps,$ConfigureLocalDumps))

$dxdiagTemp=Join-Path ([IO.Path]::GetTempPath()) ("OptiScaler-dxdiag-{0}.txt" -f [Guid]::NewGuid()); try { $dxdiag=Join-Path $env:SystemRoot 'System32\dxdiag.exe'; if(Test-Path $dxdiag){Start-Process $dxdiag -ArgumentList "/whql:off /t `"$dxdiagTemp`"" -WindowStyle Hidden -Wait | Out-Null; if(Test-Path $dxdiagTemp){Copy-RedactedText $dxdiagTemp (Join-Path $OutputRoot 'dxdiag.txt')|Out-Null}} } catch {Save-Text (Join-Path $OutputRoot 'dxdiag.error.txt') $_.Exception.Message} finally {Remove-Item $dxdiagTemp -Force -ErrorAction SilentlyContinue}
if($Zip) { $zipPath="$OutputRoot.zip"; if(Test-Path $zipPath){Remove-Item $zipPath -Force}; Compress-Archive -Path (Join-Path $OutputRoot '*') -DestinationPath $zipPath -CompressionLevel Optimal; Write-Output "Diagnostic zip: $zipPath" }
Write-Output "Diagnostic folder: $OutputRoot"; Write-Output "Scanned executables: $($executables.Count)"; Write-Output "Copied application logs: $($copied.Count)"; Write-Output "Copied dumps: $dumpCount"
