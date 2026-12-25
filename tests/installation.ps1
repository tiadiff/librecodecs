<#
.SYNOPSIS
    Installs LibreCodecs the way a user does, decodes a few files and removes it again.

.DESCRIPTION
    For the computers that build the project: it needs an administrator, and afterwards LibreCodecs is not
    installed any more. Nothing else may be left either.

.EXAMPLE
    .\tests\installation.ps1 dist
#>
[CmdletBinding()]
param(
    # What build.ps1 has made, or an extracted release.
    [Parameter(Mandatory)][string]$Folder,

    # The test suite, which can also play files the way a Store app does.
    [string]$TestProgram = (Join-Path $PSScriptRoot '..\build\x64\bin\lc_tests.exe')
)

$ErrorActionPreference = 'Stop'

function Assert-Success([string]$step) {
    if ($LASTEXITCODE -ne 0) { throw "$step failed with exit code $LASTEXITCODE." }
}

$programFolder = Join-Path $env:ProgramFiles 'LibreCodecs'
$tool = Join-Path $programFolder 'lcctl.exe'
$listEntry = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\LibreCodecs'

# The input is the key that install.cmd waits for in the end.
'' | & (Join-Path (Resolve-Path $Folder) 'install.cmd')
Assert-Success 'The installation'
$command = (Get-ItemProperty $listEntry).UninstallString
if ($command -ne "`"$tool`" uninstall --all-users") { throw "The settings of Windows would run: $command" }

& $tool version
& $tool status | Tee-Object -Variable status
Assert-Success 'lcctl status'
if ("$status" -notmatch 'Store apps +supported') { throw 'Store apps are not supported.' }
foreach ($file in 'hevc-main.mp4', 'av1-main.mkv', 'mpeg2.mpg', 'movie-flv.flv', 'dts-51.dts', 'h264-422-10.mp4') {
    & $tool probe (Join-Path $PSScriptRoot "media\$file")
    Assert-Success "Decoding $file"
}
# Windows plays the first of these itself, and that has to stay so. With the others it is silent.
foreach ($file in 'flac.flac', 'aac-51-side.mp4', 'aac-51-side.ts') {
    & $tool probe (Join-Path $PSScriptRoot "media\$file") | Tee-Object -Variable result
    Assert-Success "Decoding $file"
    if ("$result" -notmatch '(0\.9|1\.0)\d s of sound') { throw "Something is missing from $file." }
}
foreach ($file in 'picture.heic', 'picture.jxl', 'picture.psd', 'picture.exr', 'picture-half.tga') {
    & $tool probe (Join-Path $PSScriptRoot "media\$file") | Tee-Object -Variable result
    Assert-Success "Decoding $file"
    if ("$result" -notmatch 'LibreCodecs') { throw "$file was opened by somebody else." }
}
& $TestProgram '--gtest_also_run_disabled_tests' '--gtest_filter=StoreApp.*' '--gtest_brief=1'
Assert-Success 'Playing files in a Store app'

& $tool uninstall --all-users
Assert-Success 'The removal'
$left = @(
    Get-Item $programFolder, $listEntry -ErrorAction Ignore
    Get-Item 'HKCU:\Software\Classes\MediaFoundation' -ErrorAction Ignore
    Get-Item 'HKCU:\Software\Microsoft\Windows Media Foundation' -ErrorAction Ignore
    Get-ChildItem 'HKLM:\SOFTWARE\Classes\CLSID', 'HKLM:\SOFTWARE\Classes\WOW6432Node\CLSID' -ErrorAction Ignore |
        Where-Object { $_.GetValue('') -like 'LibreCodecs*' }
    Get-ChildItem 'HKLM:\SOFTWARE\Classes' | Where-Object { $_.GetValue('') -like 'LibreCodecs*' }
    Get-Item 'HKLM:\SOFTWARE\Classes\.qoi', 'HKLM:\SOFTWARE\Classes\LibreCodecs.Picture' -ErrorAction Ignore
)
if ($left) { throw "Still there: $($left -join ', ')" }
Write-Host 'Nothing is left.'
