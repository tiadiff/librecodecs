<#
.SYNOPSIS
    Fills in the manifests for WinGet, Scoop and Chocolatey for a release.

.DESCRIPTION
    Takes the templates in packaging\templates, puts in the version and the SHA-256 checksum of the archive of the
    release, and writes the results into a folder, with one folder in it for each package manager. The workflow
    packages.yml uses it, and so can a person, for example to submit a version to WinGet by hand.

.EXAMPLE
    .\packaging\render.ps1 -Version 0.13.0 -Sha256 b1b979d45b98727c29713441bfd204312b41574d6cb3233eb17c0d26a5a3269f
#>
[CmdletBinding()]
param(
    # The version without the v of its tag, like 0.13.0.
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+(-[0-9A-Za-z.]+)?$')][string]$Version,

    # The checksum of HEVC-HEIC-and-More-LibreCodec-<version>.zip, as Get-FileHash or sha256sum show it.
    [Parameter(Mandatory)][ValidatePattern('^[0-9A-Fa-f]{64}$')][string]$Sha256,

    # Where the manifests go. Whatever was there before is removed.
    [string]$OutDir = (Join-Path (Split-Path $PSScriptRoot) 'build/packages')
)

$ErrorActionPreference = 'Stop'
$templates = (Resolve-Path (Join-Path $PSScriptRoot 'templates')).Path
Remove-Item $OutDir -Recurse -Force -ErrorAction Ignore
New-Item -ItemType Directory $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path
# Without a byte order mark, and with the line breaks of the templates.
$encoding = New-Object System.Text.UTF8Encoding $false

foreach ($template in Get-ChildItem $templates -Recurse -File) {
    $relative = $template.FullName.Substring($templates.Length).TrimStart('\', '/')
    $target = Join-Path $OutDir $relative
    New-Item -ItemType Directory (Split-Path $target) -Force | Out-Null
    $text = [IO.File]::ReadAllText($template.FullName)
    $text = $text.Replace('__VERSION__', $Version).Replace('__SHA256__', $Sha256.ToLowerInvariant())
    [IO.File]::WriteAllText($target, $text, $encoding)
}

Get-ChildItem $OutDir -Recurse -File | ForEach-Object { $_.FullName.Substring($OutDir.Length + 1) }
