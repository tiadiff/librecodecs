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
$product = 'HEVC, HEIC, & More LibreCodec'
$version = (Get-Content (Join-Path $PSScriptRoot '..\vcpkg.json') -Raw | ConvertFrom-Json).version

# The input is the key that install.cmd waits for in the end.
'' | & (Join-Path (Resolve-Path $Folder) 'install.cmd')
Assert-Success 'The installation'
$entry = Get-ItemProperty $listEntry
if ($entry.DisplayName -cne $product -or $entry.DisplayVersion -cne $version) {
    throw "Unexpected entry in Settings: $($entry.DisplayName) $($entry.DisplayVersion)"
}
$command = $entry.UninstallString
if ($command -ne "`"$tool`" uninstall --all-users") { throw "The settings of Windows would run: $command" }

foreach ($file in 'lcctl.exe', 'librecodecs.dll', 'x86\librecodecs.dll') {
    $info = (Get-Item (Join-Path $programFolder $file)).VersionInfo
    if ($info.FileVersion -cne $version -or $info.IsPreRelease -ne ($version -like '*-*')) {
        throw "Unexpected release channel in ${file}: $($info.FileVersion)"
    }
    if ($info.ProductName -cne $product -or $info.ProductVersion -cne $version) {
        throw "Unexpected product in ${file}: $($info.ProductName) $($info.ProductVersion)"
    }
}
& $tool version | Tee-Object -Variable reported
Assert-Success 'lcctl version'
if ("$reported" -cnotlike "$product $version with FFmpeg *") { throw "Unexpected version: $reported" }
& $tool status | Tee-Object -Variable status
Assert-Success 'lcctl status'
if ("$status" -notmatch 'Store apps +supported') { throw 'Store apps are not supported.' }
foreach ($file in 'hevc-main.mp4', 'av1-main.mkv', 'av2-main10.mp4', 'mpeg2.mpg', 'movie-flv.flv', 'dts-51.dts',
    'h264-422-10.mp4') {
    & $tool probe (Join-Path $PSScriptRoot "media\$file")
    Assert-Success "Decoding $file"
}
& (Join-Path $PSScriptRoot 'probe.ps1') -Tool $tool
# Keep FLAC with Windows. Check surround audio separately in each container.
foreach ($file in 'flac.flac', 'aac-51-side.mp4', 'aac-51-side.ts', 'opus-51.mkv', 'opus-51.opus') {
    & $tool probe (Join-Path $PSScriptRoot "media\$file") | Tee-Object -Variable result
    Assert-Success "Decoding $file"
    if ("$result" -notmatch '(0\.9|1\.0)\d s of sound') { throw "Something is missing from $file." }
    if ($file -like 'opus-51.*' -and "$result" -notmatch 'Opus, 48000 Hz, 6 channels') {
        throw "Expected six channels of Opus in $file."
    }
}
foreach ($file in 'picture.heic', 'picture.jxl', 'picture.psd', 'picture.exr', 'picture-half.tga', 'picture-phone.dng',
    'picture-half-mosaic.dng', 'picture.nef', 'picture.orf', 'picture.mrw', 'picture.raf', 'picture.cr3',
    'picture-half-film.dcm', 'picture-alpha.xcf', 'picture.kra', 'picture-half-blocks.dds', 'picture-shapes.ai') {
    & $tool probe (Join-Path $PSScriptRoot "media\$file") | Tee-Object -Variable result
    Assert-Success "Decoding $file"
    if ("$result" -notmatch 'LibreCodecs') { throw "$file was opened by somebody else." }
}
# In an older version of its format, Windows opens the first of the raw photos itself, and that has to stay so.
$latin = [Text.Encoding]::GetEncoding(28591)
$photo = $latin.GetString([IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'media\picture-phone.dng')))
$version = -join [char[]](0xC6, 0x13, 0, 1, 0, 0, 0, 4, 1) # the property of the oldest version that will do: 1.…
if (-not $photo.Contains($version + [char]7)) { throw 'The version of picture-phone.dng is not where it should be.' }
$older = Join-Path ([IO.Path]::GetTempPath()) 'older.dng'
[IO.File]::WriteAllBytes($older, $latin.GetBytes($photo.Replace($version + [char]7, $version + [char]4)))
& $tool probe $older | Tee-Object -Variable result
Assert-Success 'Decoding an older raw photo'
Remove-Item $older
if ("$result" -match 'LibreCodecs') { throw 'A raw photo was taken away from Windows.' }
& $TestProgram '--gtest_also_run_disabled_tests' '--gtest_filter=StoreApp.*' '--gtest_brief=1'
Assert-Success 'Playing files in a Store app'

# What Explorer shows about them.
$media = (New-Object -ComObject Shell.Application).NameSpace((Resolve-Path (Join-Path $PSScriptRoot 'media')).Path)
$expected = [ordered]@{
    'tagged.aiff'    = @{ 'System.Music.AlbumTitle' = 'The Album'; 'System.Media.Duration' = 2000000; 'System.Kind' = 'music' }
    'movie-flv.flv'  = @{ 'System.Video.FrameWidth' = 320; 'System.Audio.ChannelCount' = 2; 'System.Kind' = 'video' }
    'hevc-main.hevc' = @{ 'System.Video.FrameHeight' = 180; 'System.Kind' = 'video' }
    'av2-stereo.obu' = @{ 'System.Video.FrameWidth' = 320; 'System.Media.Duration' = 12000000; 'System.Kind' = 'video' }
    'picture.nef'    = @{ 'System.Photo.CameraModel' = 'Camera'; 'System.Image.HorizontalSize' = 320; 'System.Kind' = 'picture' }
}
foreach ($file in $expected.Keys) {
    foreach ($property in $expected[$file].Keys) {
        $value = $media.ParseName($file).ExtendedProperty($property)
        if ("$value" -ne "$($expected[$file][$property])") { throw "Explorer shows $property = '$value' for $file." }
    }
}
# Their files are read somewhere else than here, so that a damaged one cannot take Explorer with it.
$reader = '{8865A1CD-102F-44DF-BB87-EB1FCB1BD362}'
if (-not (Get-CimInstance Win32_Process -Filter "Name = 'dllhost.exe'" | Where-Object CommandLine -Like "*$reader*")) {
    throw 'The properties were not read in a process of their own.'
}

# A reader still has the second library open when the first one goes. No sharing for deletion or renaming.
$first = Join-Path $programFolder 'librecodecs.dll'
$readerHandle = [IO.File]::OpenRead((Join-Path $programFolder 'x86\librecodecs.dll'))
try {
    $removal = Start-Process $tool -ArgumentList 'uninstall', '--all-users' -PassThru -NoNewWindow
    $removal.Handle | Out-Null
    $limit = [Diagnostics.Stopwatch]::StartNew()
    while ([IO.File]::Exists($first) -and !$removal.HasExited -and $limit.Elapsed.TotalSeconds -lt 60) {
        Start-Sleep -Milliseconds 20
    }
    Start-Sleep -Milliseconds 150
} finally {
    $readerHandle.Dispose()
}
if (!$removal.WaitForExit(60000)) { throw 'The removal does not end.' }
if ($removal.ExitCode -ne 0) { throw "The removal failed with exit code $($removal.ExitCode)." }
$left = @(
    Get-Item $programFolder, $listEntry -ErrorAction Ignore
    Get-Item 'HKCU:\Software\Classes\MediaFoundation' -ErrorAction Ignore
    Get-Item 'HKCU:\Software\Microsoft\Windows Media Foundation', 'HKCU:\Software\Classes\.wv' -ErrorAction Ignore
    Get-ChildItem 'HKLM:\SOFTWARE\Classes\CLSID', 'HKLM:\SOFTWARE\Classes\WOW6432Node\CLSID' -ErrorAction Ignore |
        Where-Object { $_.GetValue('') -like 'LibreCodecs*' }
    Get-ChildItem 'HKLM:\SOFTWARE\Classes' | Where-Object { $_.GetValue('') -like 'LibreCodecs*' }
    Get-Item 'HKLM:\SOFTWARE\Classes\.qoi', 'HKLM:\SOFTWARE\Classes\LibreCodecs.Picture' -ErrorAction Ignore
    Get-Item "HKLM:\SOFTWARE\Classes\AppID\$reader", 'HKLM:\SOFTWARE\Classes\SystemFileAssociations\.flv' -ErrorAction Ignore
    Get-Item 'HKLM:\SOFTWARE\Classes\AppID\{5108C288-9CE2-443C-A2A3-A792325D36C1}' -ErrorAction Ignore
    Get-ScheduledTask -TaskPath '\LibreCodecs\' -ErrorAction Ignore
    Get-Item 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\PropertySystem\PropertyHandlers\.flv' -ErrorAction Ignore
    (Get-Item 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\KindMap').GetValue('.flv')
)
if ($left) {
    Get-ChildItem $programFolder -Recurse -Force -ErrorAction SilentlyContinue | ForEach-Object { Write-Host $_.FullName }
    throw "Still there: $($left -join ', ')"
}
Write-Host 'Nothing is left.'
