<#
.SYNOPSIS
    Lets the Task Scheduler update LibreCodecs, from releases made up for this and from the real one.

.DESCRIPTION
    For the computers that build the project, like installation.ps1: it needs an administrator, and afterwards
    LibreCodecs is not installed any more. The made-up releases come from a server in this script. They contain the
    same programs with another version written into them.

.EXAMPLE
    .\tests\updates.ps1 dist
#>
[CmdletBinding()]
param(
    # What build.ps1 has made, or an extracted release.
    [Parameter(Mandatory)][string]$Folder,

    # Leaves out the update to the latest release on GitHub.
    [switch]$SkipGitHub
)

$ErrorActionPreference = 'Stop'

$dist = (Resolve-Path $Folder).Path
$version = (Get-Content (Join-Path $PSScriptRoot '..\vcpkg.json') -Raw | ConvertFrom-Json).version
. (Join-Path $PSScriptRoot 'support\update_test.ps1')

# Writes another version into the programs. It must not be longer; the rest is filled with zeros, which end a text.
function New-Release([string]$newVersion) {
    $target = Join-Path $work $newVersion
    Copy-Item $dist (Join-Path $target 'files') -Recurse
    $latin1 = [Text.Encoding]::GetEncoding(28591) # a character for every byte
    $filled = $newVersion.PadRight($version.Length, [char]0)
    foreach ($file in 'lcctl.exe', 'librecodecs.dll', 'x86\librecodecs.dll') {
        $path = Join-Path $target "files\$file"
        $content = $latin1.GetString([IO.File]::ReadAllBytes($path))
        foreach ($encoding in [Text.Encoding]::Unicode, $latin1) {
            $content = $content.Replace($latin1.GetString($encoding.GetBytes($version)),
                                        $latin1.GetString($encoding.GetBytes($filled)))
        }
        [IO.File]::WriteAllBytes($path, $latin1.GetBytes($content))
    }
    $archive = Join-Path $target "$archivePrefix$newVersion.zip"
    Compress-Archive (Join-Path $target 'files\*') $archive
    $sum = (Get-FileHash $archive -Algorithm SHA256).Hash.ToLowerInvariant()
    [IO.File]::WriteAllText((Join-Path $target 'SHA256SUMS.txt'), "$sum  $archivePrefix$newVersion.zip`n")
}

New-Item -ItemType Directory $work | Out-Null
$server = $null
$failure = $null
try {
    & (Join-Path $dist 'lcctl.exe') install --all-users
    Assert-Success 'The installation'
    Assert-Equal (Get-InstalledVersion) $version 'The version'
    Assert-Tasks

    # A newer version. It replaces everything while a program is using the library.
    $newVersion = '9' + ($version -replace '^\d+' -replace '-.*$')
    New-Release $newVersion
    $server = Start-Server $newVersion
    & $tool update --check --from $address | Tee-Object -Variable check
    Assert-Success 'lcctl update --check'
    if ("$check" -notlike "*$newVersion is available*") { throw 'It does not find the newer version.' }
    $user = Start-Process $tool -ArgumentList 'probe', "`"$PSScriptRoot\media\hevc-main.mp4`"" -PassThru -NoNewWindow
    $result = Invoke-Update $address
    $user.WaitForExit()
    Write-Host "Result of the task: $result"
    Assert-Equal (Get-InstalledVersion) $newVersion 'The version after the update'
    Assert-Equal (Get-ItemProperty $listEntry).DisplayVersion $newVersion 'The version in Settings'
    foreach ($file in 'lcctl.exe', 'librecodecs.dll', 'x86\librecodecs.dll') {
        $expected = (Get-FileHash (Join-Path $work "$newVersion\files\$file")).Hash
        Assert-Equal (Get-FileHash (Join-Path $programFolder $file)).Hash $expected $file
    }
    if (Test-Path (Join-Path $programFolder 'Update')) { throw 'The folder for the update is still there.' }
    Assert-Tasks
    & $tool probe (Join-Path $PSScriptRoot 'media\hevc-main.mp4')
    Assert-Success 'Decoding after the update'
    & $tool update --from $address
    Assert-Success 'An update without a newer version'

    # Everybody who is logged on can use what is new.
    query session
    $limit = (Get-Date).AddMinutes(2)
    while ((Get-ItemProperty $userKey -ErrorAction Ignore).Approved -cne $newVersion -and (Get-Date) -lt $limit) {
        Start-Sleep 2
    }
    $result = '0x{0:X8}' -f (Get-ScheduledTaskInfo @tasks -TaskName 'User setup').LastTaskResult
    Write-Host "Result of the setup: $result"
    Assert-Equal (Get-ItemProperty $userKey -ErrorAction Ignore).Approved $newVersion 'The version for this user'

    # What is damaged or not there does not change anything.
    $newestVersion = '99' + $newVersion.Substring(1)
    Copy-Item (Join-Path $work $newVersion) (Join-Path $work $newestVersion) -Recurse
    Rename-Item (Join-Path $work "$newestVersion\$archivePrefix$newVersion.zip") "$archivePrefix$newestVersion.zip"
    [IO.File]::WriteAllText("$work\$newestVersion\SHA256SUMS.txt", "$('0' * 64)  $archivePrefix$newestVersion.zip`n")
    Stop-Job $server
    Remove-Job $server -Force
    $server = $null
    $server = Start-Server $newestVersion
    Assert-Equal (Invoke-Update $address) '0x80070017' 'The result with a wrong checksum'
    Assert-Equal (Get-InstalledVersion) $newVersion 'The version after a damaged download'
    Remove-Item "$work\$newestVersion\SHA256SUMS.txt"
    Assert-Equal (Invoke-Update $address) '0x80190194' 'The result without checksums'
    Assert-Equal (Get-InstalledVersion) $newVersion 'The version after an incomplete release'
    & $tool status | Select-Object -First 8 | Tee-Object -Variable status
    if ("$status" -notmatch 'the last check has failed') { throw 'lcctl status does not say so.' }

    # Whoever turns updates off keeps that.
    & $tool update --automatic off
    Assert-Success 'Turning updates off'
    Assert-Equal (Get-ScheduledTask @updateTask).State 'Disabled' 'The task'
    & (Join-Path $dist 'lcctl.exe') install --all-users
    Assert-Success 'The installation of another version'
    Assert-Equal (Get-ScheduledTask @updateTask).State 'Disabled' 'The task after another installation'
    & $tool update --automatic on
    Assert-Success 'Turning updates on'
    Assert-Tasks

    if (-not $SkipGitHub) {
        # The real one. This installation only has to believe that it is old.
        $headers = if ($env:GITHUB_TOKEN) { @{ Authorization = "Bearer $env:GITHUB_TOKEN" } } else { @{} }
        $repository = 'tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS'
        $latest = Invoke-RestMethod "https://api.github.com/repos/$repository/releases/latest" -Headers $headers
        $sums = Invoke-RestMethod ($latest.assets | Where-Object name -eq 'SHA256SUMS.txt').browser_download_url
        Set-ItemProperty $productKey Version '0.1.0'
        $result = Invoke-Update
        Write-Host "Result of the task: $result"
        Assert-Equal "v$(Get-InstalledVersion)" $latest.tag_name 'The version from GitHub'
        & $tool version
        Assert-Success 'lcctl version'
        & $tool probe (Join-Path $PSScriptRoot 'media\hevc-main.mp4')
        Assert-Success 'Decoding with the version from GitHub'
        if (-not $sums) { throw 'The release has no checksums.' }
    }
} catch {
    $failure = $_
    Show-UpdateFailure $failure
    throw $failure
} finally {
    # An older version from GitHub would not remove the tasks.
    Stop-UpdateTest $failure $true
}
Assert-Removed
Write-Host 'LibreCodecs keeps itself up to date, and nothing is left.'
