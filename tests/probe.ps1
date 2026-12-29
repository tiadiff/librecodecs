# Read-only. An installed LibreCodecs and the control tool to test are needed.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Tool)

$ErrorActionPreference = 'Stop'
$film = Join-Path $PSScriptRoot 'media\hevc-422-10-large.mp4'
$plain = & $Tool probe $film
if ($LASTEXITCODE -or "$plain" -notmatch '12 frames in' -or "$plain" -match 'CPU work:|output frames:') {
    throw 'The ordinary probe has changed.'
}
foreach ($mode in 'auto', 'cpu') {
    $options = @('--details', '--p010')
    if ($mode -eq 'cpu') { $options += '--cpu' }
    $lines = & $Tool probe $film @options
    $failed = $LASTEXITCODE -ne 0
    # A graphics card may have no textures with 10 bits, like the one in software of Windows Server 2022. Then the probe
    # has to say so instead of measuring another format. In system memory, P010 is always possible.
    if ($mode -eq 'auto' -and $failed -and "$lines" -match 'cannot request P010' -and "$lines" -notmatch 'frames in') {
        Write-Host "The graphics card does not take P010: $lines"
        continue
    }
    if ($failed -or "$lines" -notmatch '12 frames in' -or "$lines" -notmatch 'final output format: P010') {
        throw "No P010 video in $mode mode: $lines"
    }
    if ("$lines" -notmatch 'output frames: (\d+) video memory, (\d+) system memory') {
        throw 'The output counts are missing.'
    }
    if (([int]$Matches[1] + [int]$Matches[2]) -ne 12) { throw 'A frame is missing.' }
    if ("$lines" -notmatch 'CPU work:' -or "$lines" -notmatch 'video decode (activity|counters):') {
        throw 'Metrics must be reported, even when unavailable.'
    }
}
$audio = & $Tool probe (Join-Path $PSScriptRoot 'media\movie-hevc-eac3.mkv') --details
if ($LASTEXITCODE -or "$audio" -notmatch 's of sound' -or "$audio" -notmatch '30 frames in') {
    throw 'A stream is missing.'
}
