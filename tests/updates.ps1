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
$programFolder = Join-Path $env:ProgramFiles 'LibreCodecs'
$tool = Join-Path $programFolder 'lcctl.exe'
$listEntry = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\LibreCodecs'
$productKey = 'HKLM:\SOFTWARE\LibreCodecs'
$userKey = 'HKCU:\Software\LibreCodecs'
$version = (Get-Content (Join-Path $PSScriptRoot '..\vcpkg.json') -Raw | ConvertFrom-Json).version
$archivePrefix = 'HEVC-HEIC-and-More-LibreCodec-'
$tasks = @{ TaskPath = '\LibreCodecs\' }
$updateTask = $tasks + @{ TaskName = 'Update' }
$work = Join-Path ([IO.Path]::GetTempPath()) "librecodec-updates-$PID"
$port = 8917

function Assert-Success([string]$step) {
    if ($LASTEXITCODE -ne 0) { throw "$step failed with exit code $LASTEXITCODE." }
}

function Assert-Equal($actual, $expected, [string]$what) {
    if ("$actual" -cne "$expected") { throw "$what is '$actual' instead of '$expected'." }
    Write-Host "$what`: $actual"
}

function Get-InstalledVersion { (Get-ItemProperty $productKey).Version }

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

# Answers like GitHub: the latest release and the files are redirections.
function Start-Server([string]$latest) {
    Start-Job -ArgumentList $latest, $work, $port {
        param($latest, $work, $port)
        $listener = New-Object Net.HttpListener
        $listener.Prefixes.Add("http://localhost:$port/")
        $listener.Start()
        while ($true) {
            $context = $listener.GetContext()
            $path = $context.Request.Url.AbsolutePath
            $response = $context.Response
            Write-Output "$($context.Request.HttpMethod) $path"
            $content = $null
            if ($path -eq '/releases/latest') {
                $response.Redirect("http://localhost:$port/releases/tag/v$latest")
            } elseif ($path -like '/releases/tag/*') {
                $content = [Text.Encoding]::ASCII.GetBytes('A page')
            } elseif ($path -match '^/releases/download/v(.+)$') {
                $response.Redirect("http://localhost:$port/files/$($Matches[1])")
            } elseif ($path -match '^/files/([^/]+)/([^/]+)$' -and (Test-Path "$work\$($Matches[1])\$($Matches[2])")) {
                $content = [IO.File]::ReadAllBytes("$work\$($Matches[1])\$($Matches[2])")
            } else {
                $response.StatusCode = 404
            }
            if ($content) {
                $response.ContentLength64 = $content.Length
                if ($context.Request.HttpMethod -ne 'HEAD') {
                    $response.OutputStream.Write($content, 0, $content.Length)
                }
            }
            $response.Close()
        }
    }
}

# Starts the task as Windows does it every day, and waits for its end. Returns the exit code, if Windows still knows
# it: a new version replaces the task.
function Invoke-Update([string]$address) {
    if ($address) {
        $action = New-ScheduledTaskAction -Execute $tool -Argument "update --scheduled --from $address"
        Set-ScheduledTask @updateTask -Action $action | Out-Null
    }
    Start-ScheduledTask @updateTask
    $limit = (Get-Date).AddMinutes(15)
    do {
        Start-Sleep 2
        if ((Get-Date) -gt $limit) { throw 'The update does not end.' }
    } while ((Get-ScheduledTask @updateTask).State -eq 'Running' -or (Get-Process lcctl -ErrorAction Ignore))
    '0x{0:X8}' -f (Get-ScheduledTaskInfo @updateTask).LastTaskResult
}

function Assert-Tasks {
    $update = Get-ScheduledTask @updateTask
    Assert-Equal $update.Principal.UserId 'SYSTEM' 'The user of the update'
    Assert-Equal $update.Actions[0].Execute $tool 'The program of the update'
    Assert-Equal $update.Actions[0].Arguments 'update --scheduled' 'Its arguments'
    Assert-Equal $update.State 'Ready' 'Its state'
    $setup = Get-ScheduledTask @tasks -TaskName 'User setup'
    Assert-Equal $setup.Actions[0].ClassId '{5108C288-9CE2-443C-A2A3-A792325D36C1}' 'The class for the users'
    Assert-Equal $setup.Principal.RunLevel 'Limited' 'Its rights'
}

New-Item -ItemType Directory $work | Out-Null
$server = $null
try {
    & (Join-Path $dist 'lcctl.exe') install --all-users
    Assert-Success 'The installation'
    Assert-Equal (Get-InstalledVersion) $version 'The version'
    Assert-Tasks

    # A newer version. It replaces everything while a program is using the library.
    $newVersion = '9' + ($version -replace '^\d+' -replace '-.*$')
    New-Release $newVersion
    $server = Start-Server $newVersion
    $address = "http://localhost:$port/releases/latest"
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
    if ($server) { Receive-Job $server -ErrorAction Continue }
    Get-ScheduledTask @tasks -ErrorAction Ignore | Get-ScheduledTaskInfo | Format-List
    throw
} finally {
    if ($server) {
        Stop-Job $server
        Remove-Job $server -Force
    }
    # An older version from GitHub would not remove the tasks.
    & (Join-Path $dist 'lcctl.exe') uninstall --all-users
    Remove-Item $work -Recurse -Force -ErrorAction Ignore
}
$left = @(
    Get-Item $programFolder, $listEntry, $productKey, $userKey -ErrorAction Ignore
    Get-ScheduledTask @tasks -ErrorAction Ignore
    Get-Item "$env:SystemRoot\System32\Tasks\LibreCodecs" -ErrorAction Ignore
)
if ($left) { throw "Still there: $($left -join ', ')" }
Write-Host 'LibreCodecs keeps itself up to date, and nothing is left.'
