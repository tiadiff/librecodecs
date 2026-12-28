<#
.SYNOPSIS
    Installs LibreCodec with Scoop, checks it and removes it again.

.DESCRIPTION
    For the computers that build the project, like tests\installation.ps1: it needs an administrator and changes the
    system, and afterwards LibreCodec is not installed any more. It takes the manifest that render.ps1 has made, so
    Scoop downloads the archive of the release from GitHub as it does for users. If Scoop is missing, it is installed
    first.

.EXAMPLE
    .\packaging\test.ps1 -Version 0.13.0
#>
[CmdletBinding()]
param(
    # The version the manifest is for.
    [Parameter(Mandatory)][string]$Version,

    # What render.ps1 has made.
    [string]$Packages = (Join-Path (Split-Path $PSScriptRoot) 'build/packages')
)

$ErrorActionPreference = 'Stop'

function Assert-Success([string]$step) {
    if ($LASTEXITCODE -ne 0) {
        throw "$step failed with exit code $LASTEXITCODE."
    }
}

$manifest = Join-Path (Resolve-Path $Packages).Path 'scoop\librecodec.json'
$programFolder = Join-Path $env:ProgramFiles 'LibreCodecs'
$tool = Join-Path $programFolder 'lcctl.exe'
$listEntry = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\LibreCodecs'
$product = 'HEVC, HEIC, & More LibreCodec'

if (Test-Path $listEntry) {
    throw 'LibreCodec is installed already, so the test would prove nothing.'
}

if (-not (Get-Command scoop -ErrorAction Ignore)) {
    # Scoop refuses to be installed by an administrator unless it is asked to. On the computers of GitHub, everybody
    # is one.
    $installer = Join-Path ([IO.Path]::GetTempPath()) 'install-scoop.ps1'
    Invoke-RestMethod 'https://get.scoop.sh' -OutFile $installer
    & $installer -RunAsAdmin
    $env:PATH = "$env:USERPROFILE\scoop\shims;$env:PATH"
}

try {
    scoop install $manifest
    Assert-Success 'scoop install'

    $entry = Get-ItemProperty $listEntry -ErrorAction Ignore
    if (-not $entry) {
        throw 'After the installation with Scoop, Settings do not list LibreCodec.'
    }
    if ($entry.DisplayName -cne $product -or $entry.DisplayVersion -cne $Version) {
        throw "Unexpected entry in Settings: $($entry.DisplayName) $($entry.DisplayVersion)"
    }
    & $tool status
    Assert-Success 'lcctl status'

    scoop uninstall librecodec
    Assert-Success 'scoop uninstall'
} catch {
    # Leaves the computer as it was.
    if (Test-Path $tool) {
        & $tool uninstall --all-users | Out-Null
    }
    throw
}

if (Test-Path $listEntry) {
    throw 'Scoop has left LibreCodec in Settings.'
}
if (Test-Path $programFolder) {
    throw "Scoop has left $programFolder behind."
}
Write-Output "Scoop has installed and removed LibreCodec $Version."
