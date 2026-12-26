<#
.SYNOPSIS
    Asks Microsoft Defender about the files of a release, before anybody downloads them.

.DESCRIPTION
    For the computers that build the project: it needs an administrator, and makes Defender more suspicious than it
    usually is. Virus scanners distrust programs that nobody has seen before, and every new version is one. Defender
    then asks the servers of Microsoft, and sometimes they want to have a look at the file. That had better happen here
    than on the computer of somebody who wants to install LibreCodecs.

.EXAMPLE
    .\tests\defender.ps1 build\release, build\package
#>
[CmdletBinding()]
param(
    # Files, or folders with everything in them.
    [Parameter(Mandatory)][string[]]$Path,

    # How long to wait first: Microsoft needs some time for the files it wants to look at.
    [int]$Minutes = 0
)

$ErrorActionPreference = 'Stop'
$scanner = "$env:ProgramFiles\Windows Defender\MpCmdRun.exe"

# GitHub switches it off on its computers, and excludes all drives. One exclusion has to stay: Defender takes a program
# of GitHub that runs on all of them for a trojan (actions/runner-images#15272), and would end it.
$programOfGitHub = 'provjobd.exe'
$suspicious = @{
    ExclusionPath             = "$env:SystemDrive\Users\*\AppData\Local\Temp\$programOfGitHub*"
    DisableRealtimeMonitoring = $false
    DisableBehaviorMonitoring = $false
    DisableIOAVProtection     = $false
    DisableArchiveScanning    = $false
    DisableScriptScanning     = $false
    DisableBlockAtFirstSeen   = $false
    PUAProtection             = 'Enabled'
    MAPSReporting             = 'Advanced'
    SubmitSamplesConsent      = 'SendAllSamples'
    CloudBlockLevel           = 'High'
    CloudExtendedTimeout      = 50
}
Set-MpPreference @suspicious
& $scanner -SignatureUpdate | Out-Null
for ($i = 0; -not (Get-MpComputerStatus).RealTimeProtectionEnabled; ++$i) {
    if ($i -eq 60) { throw 'Defender does not start.' }
    Start-Sleep 1
}
Get-MpComputerStatus | Format-List AMProductVersion, AMEngineVersion, AntivirusSignatureVersion | Out-String | Write-Host

# It is most careful with files from the internet.
$files = @(Get-ChildItem $Path -File -Recurse)
foreach ($file in $files) {
    Set-Content -LiteralPath $file.FullName -Stream Zone.Identifier -Value '[ZoneTransfer]', 'ZoneId=3'
}
Start-Sleep ($Minutes * 60)

$suspects = @(foreach ($file in $files) {
    $result = & $scanner -Scan -ScanType 3 -File $file.FullName -DisableRemediation | Out-String
    if ($result -match 'found no threats') {
        Write-Host "Clean: $($file.FullName)"
    }
    else {
        Write-Host $result
        $file.Name
    }
})
# What it has noticed without being asked, for example during the installation.
foreach ($detection in Get-MpThreatDetection -ErrorAction Ignore) {
    $detection | Format-List InitialDetectionTime, ThreatID, ProcessName, Resources | Out-String | Write-Host
    $isOfGitHub = $detection.Resources -and -not ($detection.Resources -notlike "*\$programOfGitHub*")
    if (-not $isOfGitHub) { $suspects += "threat $($detection.ThreatID) in '$($detection.Resources)'" }
}

$uploads = @{ LogName = 'Microsoft-Windows-Windows Defender/Operational'; Id = 2050 }
foreach ($upload in Get-WinEvent -FilterHashtable $uploads -ErrorAction Ignore) {
    if ($upload.Message -match 'Filename: (.+)') { Write-Host "Microsoft wanted to look at $($Matches[1].Trim())" }
}
if ($suspects.Count) { throw "Defender does not like: $($suspects -join ', ')" }
