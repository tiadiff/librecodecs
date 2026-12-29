<#
.SYNOPSIS
    Installs LibreCodec with Scoop, with install.ps1 or as an update, checks it and removes it again.

.DESCRIPTION
    For the computers that build the project, like tests\installation.ps1: it needs an administrator and changes the
    system, and afterwards LibreCodec is not installed any more. All ways download the archive of the release from
    GitHub as they do for users. Scoop takes the manifest that render.ps1 has made, and is installed first if it is
    missing. install.ps1 is run as the README shows it, but from this folder instead of from main, and installs the
    latest release. For the update, the version before this one is installed, and the task started that Windows starts
    every day. It installs the latest release as well.

.EXAMPLE
    .\packaging\test.ps1 -Method scoop -Version 0.13.0
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('scoop', 'script', 'update')][string]$Method,

    # The version that should end up installed.
    [Parameter(Mandatory)][string]$Version,

    # What render.ps1 has made, for Scoop.
    [string]$Packages = (Join-Path (Split-Path $PSScriptRoot) 'build/packages')
)

$ErrorActionPreference = 'Stop'

function Assert-Success([string]$step) {
    if ($LASTEXITCODE -ne 0) {
        throw "$step failed with exit code $LASTEXITCODE."
    }
}

# The archive of the newest stable version before this one. Nothing if that cannot update itself yet.
function Get-PreviousRelease {
    $repository = 'tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS'
    $headers = if ($env:GITHUB_TOKEN) { @{ Authorization = "Bearer $env:GITHUB_TOKEN" } } else { @{} }
    $releases = Invoke-RestMethod "https://api.github.com/repos/$repository/releases?per_page=100" -Headers $headers
    $previous = $releases | Where-Object { -not $_.prerelease -and -not $_.draft -and $_.tag_name -match '^v[\d.]+$' } |
        Sort-Object { [version]$_.tag_name.Substring(1) } -Descending |
        Where-Object { [version]$_.tag_name.Substring(1) -lt [version]($Version -replace '-.*$') } |
        Select-Object -First 1
    if (-not $previous -or [version]$previous.tag_name.Substring(1) -lt [version]'0.15.0') {
        return
    }
    $folder = Join-Path ([IO.Path]::GetTempPath()) "librecodec-$($previous.tag_name)"
    $name = "HEVC-HEIC-and-More-LibreCodec-$($previous.tag_name.Substring(1)).zip"
    $archive = $previous.assets | Where-Object name -eq $name
    Invoke-WebRequest $archive.browser_download_url -OutFile "$folder.zip"
    Expand-Archive "$folder.zip" -DestinationPath $folder -Force
    $folder
}

$way = @{ scoop = 'Scoop'; script = 'install.ps1'; update = 'the update' }[$Method]
$programFolder = Join-Path $env:ProgramFiles 'LibreCodecs'
$tool = Join-Path $programFolder 'lcctl.exe'
$listEntry = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\LibreCodecs'
$product = 'HEVC, HEIC, & More LibreCodec'

if (Test-Path $listEntry) {
    throw 'LibreCodec is installed already, so the test would prove nothing.'
}

if ($Method -eq 'scoop' -and -not (Get-Command scoop -ErrorAction Ignore)) {
    # Scoop refuses to be installed by an administrator unless it is asked to. On the computers of GitHub, everybody
    # is one.
    $installer = Join-Path ([IO.Path]::GetTempPath()) 'install-scoop.ps1'
    Invoke-RestMethod 'https://get.scoop.sh' -OutFile $installer
    & $installer -RunAsAdmin
    $env:PATH = "$env:USERPROFILE\scoop\shims;$env:PATH"
}

try {
    switch ($Method) {
        'scoop' {
            scoop install (Join-Path (Resolve-Path $Packages).Path 'scoop\librecodec.json')
            Assert-Success 'scoop install'
        }
        'script' {
            Get-Content (Join-Path (Split-Path $PSScriptRoot) 'install.ps1') -Raw | Invoke-Expression
        }
        'update' {
            $previous = Get-PreviousRelease
            if (-not $previous) {
                Write-Output 'No version before this one updates itself.'
                return
            }
            & (Join-Path $previous 'lcctl.exe') install --all-users
            Assert-Success 'The installation of the version before'
            Start-ScheduledTask -TaskPath '\LibreCodecs\' -TaskName 'Update'
            $limit = (Get-Date).AddMinutes(15)
            while ((Get-ItemProperty $listEntry).DisplayVersion -cne $Version -and (Get-Date) -lt $limit) {
                Start-Sleep 5
            }
        }
    }

    $entry = Get-ItemProperty $listEntry -ErrorAction Ignore
    if (-not $entry) {
        throw "After the installation with $way, Settings do not list LibreCodec."
    }
    if ($entry.DisplayName -cne $product -or $entry.DisplayVersion -cne $Version) {
        throw "Unexpected entry in Settings: $($entry.DisplayName) $($entry.DisplayVersion)"
    }
    & $tool status
    Assert-Success 'lcctl status'

    switch ($Method) {
        'scoop' {
            scoop uninstall librecodec
            Assert-Success 'scoop uninstall'
        }
        { $_ -in 'script', 'update' } {
            # What Settings > Apps runs.
            & $tool uninstall --all-users
            Assert-Success 'lcctl uninstall'
        }
    }
} catch {
    # Leaves the computer as it was, so that the next test starts from scratch.
    if (Test-Path $tool) {
        & $tool uninstall --all-users | Out-Null
    }
    throw
}

if (Test-Path $listEntry) {
    throw "$way has left LibreCodec in Settings."
}
if (Test-Path $programFolder) {
    throw "$way has left $programFolder behind."
}
Write-Output "$way has installed and removed LibreCodec $Version."
