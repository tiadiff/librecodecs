<#
.SYNOPSIS
    Installs LibreCodec with a package manager, checks it and removes it again.

.DESCRIPTION
    For the computers that build the project, like tests\installation.ps1: it needs an administrator and changes the
    system, and afterwards LibreCodec is not installed any more. It takes the manifests that render.ps1 has made, so
    the package manager downloads the archive of the release from GitHub as it does for users.

.EXAMPLE
    .\packaging\test.ps1 -Manager scoop -Version 0.13.0
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('scoop', 'chocolatey', 'winget')][string]$Manager,

    # The version the manifests are for.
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

# WinGet starts lcctl.exe through the shell, and nobody answers if Windows asks something on the way. So this waits a
# few minutes at most, and then shows what is still running. If WinGet fails, it shows the end of its log.
function Invoke-WinGet([string[]]$arguments, [int]$minutes = 5) {
    $process = Start-Process winget -ArgumentList $arguments -NoNewWindow -PassThru
    $null = $process.Handle # without it, the exit code is lost
    $finished = $process.WaitForExit($minutes * 60 * 1000)
    if (-not $finished) {
        $names = 'winget.exe', 'WindowsPackageManagerServer.exe', 'lcctl.exe', 'consent.exe', 'smartscreen.exe'
        Get-CimInstance Win32_Process | Where-Object Name -in $names |
            Format-Table ProcessId, ParentProcessId, Name, CommandLine -AutoSize | Out-String -Width 400
        Get-Process | Where-Object MainWindowTitle |
            Format-Table Id, ProcessName, MainWindowTitle -AutoSize | Out-String -Width 400
    }
    if (-not $finished -or $process.ExitCode -ne 0) {
        $logs = Join-Path $env:LOCALAPPDATA 'Packages\Microsoft.DesktopAppInstaller_8wekyb3d8bbwe\LocalState\DiagOutputDir'
        Get-ChildItem $logs -Filter *.log -ErrorAction Ignore | Sort-Object LastWriteTime | Select-Object -Last 1 |
            Get-Content -Tail 40
    }
    if (-not $finished) {
        $process | Stop-Process -Force
        throw "winget $($arguments[0]) has not finished within $minutes minutes."
    }
    $global:LASTEXITCODE = $process.ExitCode
}

# What WinGet answers when it does not find an installed package for a manifest.
$noPackageFound = -1978335212

$Packages = (Resolve-Path $Packages).Path
$wingetManifest = Join-Path $Packages 'winget'
$programFolder = Join-Path $env:ProgramFiles 'LibreCodecs'
$tool = Join-Path $programFolder 'lcctl.exe'
$listEntry = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\LibreCodecs'
$product = 'HEVC, HEIC, & More LibreCodec'

if (Test-Path $listEntry) {
    throw 'LibreCodec is installed already, so the test would prove nothing.'
}

try {
    switch ($Manager) {
        'scoop' {
            if (-not (Get-Command scoop -ErrorAction Ignore)) {
                # Scoop refuses to be installed by an administrator unless it is asked to. On the computers of
                # GitHub, everybody is one.
                $installer = Join-Path ([IO.Path]::GetTempPath()) 'install-scoop.ps1'
                Invoke-RestMethod 'https://get.scoop.sh' -OutFile $installer
                & $installer -RunAsAdmin
                $env:PATH = "$env:USERPROFILE\scoop\shims;$env:PATH"
            }
            scoop install (Join-Path $Packages 'scoop\librecodec.json')
            Assert-Success 'scoop install'
        }
        'chocolatey' {
            $feed = Join-Path $Packages 'chocolatey-feed'
            choco pack (Join-Path $Packages 'chocolatey\librecodec.nuspec') --output-directory $feed
            Assert-Success 'choco pack'
            $options = @('--source', $feed, '--yes', '--no-progress')
            if ($Version.Contains('-')) {
                $options += '--prerelease'
            }
            choco install librecodec @options
            Assert-Success 'choco install'
        }
        'winget' {
            winget validate --manifest $wingetManifest
            Assert-Success 'winget validate'
            winget settings --enable LocalManifestFiles
            Assert-Success 'winget settings'
            Invoke-WinGet 'install', '--manifest', "`"$wingetManifest`"", '--silent', '--disable-interactivity',
                '--accept-package-agreements', '--accept-source-agreements', '--verbose-logs'
            Assert-Success 'winget install'
        }
    }

    $entry = Get-ItemProperty $listEntry -ErrorAction Ignore
    if (-not $entry) {
        throw "After the installation with $Manager, Settings do not list LibreCodec."
    }
    if ($entry.DisplayName -cne $product -or $entry.DisplayVersion -cne $Version) {
        throw "Unexpected entry in Settings: $($entry.DisplayName) $($entry.DisplayVersion)"
    }
    & $tool status
    Assert-Success 'lcctl status'
    if ($Manager -eq 'chocolatey') {
        # The command that Chocolatey adds for the installed tool.
        lcctl version
        Assert-Success 'lcctl version'
    }

    switch ($Manager) {
        'scoop' {
            scoop uninstall librecodec
            Assert-Success 'scoop uninstall'
        }
        'chocolatey' {
            choco uninstall librecodec --yes --no-progress
            Assert-Success 'choco uninstall'
        }
        'winget' {
            $options = '--silent', '--disable-interactivity', '--accept-source-agreements', '--verbose-logs'
            Invoke-WinGet (@('uninstall', '--manifest', "`"$wingetManifest`"") + $options)
            if ($LASTEXITCODE -eq $noPackageFound) {
                # If WinGet cannot match the manifest file with the installation, the product code still has to find
                # it: users who install from the WinGet source rely on that.
                $notice = 'WinGet found no installation for the manifest file, so the product code removes LibreCodec.'
                Write-Output "::warning::$notice"
                Invoke-WinGet (@('uninstall', '--product-code', 'LibreCodecs') + $options)
            }
            Assert-Success 'winget uninstall'
        }
    }
} catch {
    # Leaves the computer as it was, so that the test of the next package manager starts from scratch.
    if (Test-Path $tool) {
        & $tool uninstall --all-users | Out-Null
    }
    throw
}

if (Test-Path $listEntry) {
    throw "$Manager has left LibreCodec in Settings."
}
if (Test-Path $programFolder) {
    throw "$Manager has left $programFolder behind."
}
if ($Manager -eq 'chocolatey' -and (Get-Command lcctl -ErrorAction Ignore)) {
    throw 'Chocolatey has left the command lcctl behind.'
}
Write-Output "$Manager has installed and removed LibreCodec $Version."
