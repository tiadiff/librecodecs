<#
.SYNOPSIS
    Rehearses the upgrade from the first release with automatic updates, using its original files.
.DESCRIPTION
    Only for a disposable Windows runner. The old version comes from GitHub. The candidate comes from
    a loopback server, not a tag. No version numbers in the programs or in the registry are changed.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Folder,
    # In the release job use the actual archive and manifest. CI just has the files of the build.
    [string]$Release
)

$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_OS -ne 'Windows' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'This test installs and removes software. Only run it on a fresh GitHub-hosted Windows runner.'
}
$root = Split-Path $PSScriptRoot
$dist = (Resolve-Path -LiteralPath $Folder).Path
$version = (Get-Content (Join-Path $root 'vcpkg.json') -Raw | ConvertFrom-Json).version
if ($version -like '*-*') {
    Write-Host 'Automatic updates do not install pre-releases.'
    return
}
. (Join-Path $PSScriptRoot 'support\update_test.ps1')

$baseline = '0.15.0'
# v0.15.0, commit 637fde0332bb1b8f021c0f2422a970940c2a35ad. Check before extraction or execution.
$baselineHash = 'cc16f95ae8802b816ed6a31e59d832db7d496eefb08febb55ae6450c2a30b2fa'
$repository = 'https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS'
$previous = Join-Path $work 'previous'
$target = Join-Path $work $version
$name = "$archivePrefix$version.zip"
$archive = Join-Path $target $name
$manifest = Join-Path $target 'SHA256SUMS.txt'
$classes = 'HKLM:\SOFTWARE\Classes'
$thumbnail = '{BC2ADA92-E683-4E61-A4C1-84D25B4B6587}'
$interface = '{E357FCCD-A995-4576-B01F-234630154E96}'
$foreignType = "$classes\.kicad_sch"
$foreignKey = "$foreignType\ShellEx\$interface"
$foreignOwner = $false

function Get-Choices {
    $provider = Get-Item -LiteralPath $foreignKey -ErrorAction Ignore
    if ($provider) { "Existing .kicad_sch provider=$($provider.GetValue(''))" }
    $key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts'
    foreach ($extension in '.mp4', '.heic', '.docx', '.xml', '.kicad_pcb', '.djvu', '.gbr') {
        $choice = Get-ItemProperty "$key\$extension\UserChoice" -ErrorAction Ignore
        "$extension=$($choice.ProgId)"
    }
}

function Assert-Binaries([string]$source, [string]$expected) {
    Assert-Equal (Get-InstalledVersion) $expected 'Installed version'
    Assert-Equal (Get-ItemProperty $listEntry).DisplayVersion $expected 'Version in Settings'
    foreach ($file in 'lcctl.exe', 'librecodecs.dll', 'x86\librecodecs.dll') {
        $reference = (Get-FileHash -LiteralPath (Join-Path $source $file)).Hash
        Assert-Equal (Get-FileHash -LiteralPath (Join-Path $programFolder $file)).Hash $reference $file
    }
    if (Test-Path -LiteralPath (Join-Path $programFolder 'Update')) { throw 'Update files left behind.' }
    Assert-Equal (Get-Choices) $choices 'Default applications'
}

function Assert-Candidate([string]$state) {
    Assert-Binaries $dist $version
    Assert-Tasks $state
    # An update by SYSTEM starts user setup asynchronously for the logged-on user.
    $limit = (Get-Date).AddMinutes(2)
    while ((Get-ItemProperty $userKey -ErrorAction Ignore).Approved -cne $version -and (Get-Date) -lt $limit) {
        Start-Sleep 2
    }
    Assert-Equal (Get-ItemProperty $userKey -ErrorAction Ignore).Approved $version 'Version for this user'
}

function Test-Playback([string]$file) {
    & $tool probe (Join-Path $PSScriptRoot "media\$file") | Tee-Object -Variable report
    Assert-Success "Decoding $file"
    $sounds = 'aac-51-side.ts', 'aac-51-side.mp4', 'flac.flac', 'opus-51.mkv', 'opus-51.opus'
    if ($file -in $sounds -and "$report" -notmatch '(0\.9|1\.0)\d s of sound') {
        throw "Something is missing from $file."
    }
    if ($file -like 'opus-51.*' -and "$report" -notmatch 'Opus, 48000 Hz, 6 channels') {
        throw "Expected six channels of Opus in $file."
    }
    if ($file -like 'picture-*' -or $file -like 'picture.*') {
        if ("$report" -notmatch 'LibreCodecs') { throw "$file was opened by somebody else." }
    }
}

function Install-Previous {
    & (Join-Path $previous 'lcctl.exe') install --all-users
    Assert-Success "Installing $baseline"
    Assert-Binaries $previous $baseline
    Assert-Tasks
    Test-Playback 'hevc-main.mp4'
}

function Remove-Product {
    & (Join-Path $dist 'lcctl.exe') uninstall --all-users
    Assert-Success 'Removing the installation'
    Assert-Removed
    foreach ($key in "$classes\CLSID\$thumbnail", "$classes\WOW6432Node\CLSID\$thumbnail") {
        if (Test-Path -LiteralPath $key) { throw "Registration left behind: $key" }
    }
    foreach ($extension in '.kicad_pcb', '.djvu', '.ipynb', '.gbr') {
        $key = Get-Item "$classes\$extension\ShellEx\$interface" -ErrorAction Ignore
        if ($key -and $key.GetValue('') -eq $thumbnail) { throw "Provider left behind for $extension" }
    }
    Assert-Equal (Get-Choices) $choices 'Default applications after removal'
}

function Copy-Candidate {
    Copy-Item -LiteralPath (Join-Path $Release $name) -Destination $archive -Force
    Copy-Item -LiteralPath (Join-Path $Release 'SHA256SUMS.txt') -Destination $manifest -Force
}

function Test-Rejections([string]$offered, [string]$installed, [string]$source) {
    # These are disposable server copies. Never edit the source archive or its manifest.
    $offer = Join-Path $work $offered
    $file = "$archivePrefix$offered.zip"
    $sums = Join-Path $offer 'SHA256SUMS.txt'
    $download = Join-Path $offer $file
    foreach ($problem in 'wrong checksum', 'missing manifest', 'truncated archive') {
        $code = '0x80070017'
        switch ($problem) {
            'wrong checksum' { [IO.File]::WriteAllText($sums, "$('0' * 64)  $file`n") }
            'missing manifest' {
                Remove-Item -LiteralPath $sums
                $code = '0x80190194'
            }
            'truncated archive' {
                [IO.File]::WriteAllText($sums, "$digest  $file`n")
                $stream = [IO.File]::OpenWrite($download)
                try { $stream.SetLength(1024) } finally { $stream.Dispose() }
            }
        }
        Assert-Equal (Invoke-Update $address) $code "$installed rejecting $problem"
        Assert-Binaries $source $installed
        Test-Playback 'hevc-main.mp4'
    }
}

Assert-Removed
$failure = $null
$server = $null
$ownsInstallation = $false
New-Item -ItemType Directory $target | Out-Null
try {
    Write-Host "1/7 Install the unmodified $baseline"
    $original = Join-Path $work 'baseline.zip'
    $url = "$repository/releases/download/v$baseline/$archivePrefix$baseline.zip"
    Invoke-WebRequest -Uri $url -OutFile $original -MaximumRetryCount 2 -RetryIntervalSec 5
    Assert-Equal (Get-FileHash $original).Hash.ToLowerInvariant() $baselineHash 'Baseline SHA256'
    Expand-Archive -LiteralPath $original -DestinationPath $previous
    # Start with another thumbnail handler already present, even on a new runner with no default apps.
    if (-not (Test-Path -LiteralPath $foreignType)) {
        $foreignOwner = $true
        New-Item -Path $foreignKey -Force -Value ([guid]::NewGuid().ToString('B')) | Out-Null
    }
    $choices = Get-Choices
    $ownsInstallation = $true
    Install-Previous

    Write-Host "2/7 Use the scheduled updater to install $version"
    if (-not $Release) {
        $Release = Join-Path $work 'candidate'
        New-Item -ItemType Directory $Release | Out-Null
        $ciZip = Join-Path $Release $name
        Compress-Archive (Join-Path $dist '*') $ciZip
        $sum = (Get-FileHash $ciZip).Hash.ToLowerInvariant()
        [IO.File]::WriteAllText((Join-Path $Release 'SHA256SUMS.txt'), "$sum  $name`n")
    }
    Copy-Candidate
    $digest = (Get-FileHash $archive).Hash.ToLowerInvariant()
    if ([IO.File]::ReadAllLines($manifest) -cnotcontains "$digest  $name") { throw 'Wrong candidate checksum.' }
    Write-Host "Candidate SHA256: $digest"
    $server = Start-Server $version
    & $tool update --check --from $address | Tee-Object -Variable check
    Assert-Success 'Finding the candidate'
    if ("$check" -notlike "*$version is available*") { throw 'No upgrade offered.' }
    Write-Host "Result of the scheduled update: $(Invoke-Update $address)"
    Assert-Candidate 'Ready'

    Write-Host '3/7 Keep user choices, including opting out of automatic updates'
    Remove-Product
    Install-Previous
    & $tool update --automatic off
    Assert-Success 'Turning updates off'
    Assert-Tasks 'Disabled'
    & $tool update --from $address
    Assert-Success 'Installing the candidate manually'
    Assert-Candidate 'Disabled'

    Write-Host '4/7 Decode files and use the registered thumbnail providers'
    foreach ($file in 'hevc-main.mp4', 'av1-main.mkv', 'av2-main10.mp4', 'mpeg2.mpg', 'dts-51.dts',
        'flac.flac', 'aac-51-side.ts', 'aac-51-side.mp4', 'opus-51.mkv', 'opus-51.opus',
        'picture.heic', 'picture-phone.dng') {
        Test-Playback $file
    }
    foreach ($extension in '.kicad_pcb', '.djvu', '.ipynb', '.gbr') {
        $key = Get-Item "$classes\$extension\ShellEx\$interface"
        Assert-Equal $key.GetValue('').ToUpperInvariant() $thumbnail "Thumbnail provider for $extension"
    }
    foreach ($arch in 'x64', 'x86') {
        $dll = if ($arch -eq 'x64') { 'librecodecs.dll' } else { 'x86\librecodecs.dll' }
        & "$root\build\$arch\bin\lc_preview_check.exe" (Join-Path $programFolder $dll) "$PSScriptRoot\media\previews" --installed
        Assert-Success "Thumbnails after the upgrade ($arch)"
    }

    Write-Host '5/7 Reject incomplete and damaged downloads, on both versions'
    & $tool update --automatic on
    Assert-Success 'Turning updates back on'
    Assert-Tasks
    Stop-Job $server
    Remove-Job $server -Force
    $server = $null
    # The candidate must also refuse a broken *future* release. Only its name has to be newer.
    $next = ([version]$version).ToString(2) + '.' + (([version]$version).Build + 1)
    New-Item -ItemType Directory (Join-Path $work $next) | Out-Null
    Copy-Item -LiteralPath $archive -Destination (Join-Path $work "$next\$archivePrefix$next.zip")
    $server = Start-Server $next
    Test-Rejections $next $version $dist
    Stop-Job $server
    Remove-Job $server -Force
    $server = $null
    Remove-Product
    Install-Previous
    $server = Start-Server $version
    Test-Rejections $version $baseline $previous

    Write-Host '6/7 Retry with the intact archive and remove the upgraded installation'
    Copy-Candidate
    Assert-Equal (Get-FileHash $archive).Hash.ToLowerInvariant() $digest 'Retry SHA256'
    Write-Host "Result of the retry: $(Invoke-Update $address)"
    Assert-Candidate 'Ready'
    Remove-Product
    $ownsInstallation = $false
    Write-Host 'Upgrade, recovery and removal passed. No product files, registration or tasks left.'
} catch {
    $failure = $_
    Show-UpdateFailure $failure
    throw $failure
} finally {
    try {
        Stop-UpdateTest $failure $ownsInstallation
    } finally {
        if ($foreignOwner) { Remove-Item -LiteralPath $foreignType -Recurse -ErrorAction Continue }
    }
}
