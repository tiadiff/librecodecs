<#
.SYNOPSIS
    Puts the files of a release into the folder build\release.

.DESCRIPTION
    Takes the results of build.ps1, which has to run first. The workflow that publishes a version uses it.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$version = (Get-Content "$root\vcpkg.json" -Raw | ConvertFrom-Json).version
$archive = "HEVC-HEIC-and-More-LibreCodec-$version"
$release = "$root\build\release"
Remove-Item $release -Recurse -Force -ErrorAction Ignore
New-Item -ItemType Directory $release | Out-Null

Compress-Archive "$root\dist\*" "$release\$archive.zip"

# Without them, a report about a crash only contains addresses.
$symbols = "$root\build\symbols"
Remove-Item $symbols -Recurse -Force -ErrorAction Ignore
New-Item -ItemType Directory "$symbols\x86" | Out-Null
Copy-Item "$root\build\x64\bin\librecodecs.pdb", "$root\build\x64\bin\lcctl.pdb" $symbols
Copy-Item "$root\build\x86\bin\librecodecs.pdb" "$symbols\x86"
Compress-Archive "$symbols\*" "$release\$archive-symbols.zip"

# The LGPL wants the source code of four libraries in the same place as the programs. This is what vcpkg has compiled,
# before it has applied the patches in our ports.
$port = Get-Content "$root\ports\ffmpeg-decoders\portfile.cmake" -Raw
if ($port -notmatch '(?m)^\s+REF (\w+)') { throw 'The port of FFmpeg does not say which version it is.' }
foreach ($name in "FFmpeg-FFmpeg-$($Matches[1]).tar.gz", 'libgme-game-music-emu-*.tar.gz', 'mpg123-*.tar.bz2',
    'LibRaw-LibRaw-*.tar.gz') {
    $source = @(Get-ChildItem "$root\build\downloads\$name")
    if ($source.Count -ne 1) { throw "There should be one $name in build\downloads." }
    $source | Copy-Item -Destination $release
}

$section = "(?ms)^## \[$([regex]::Escape($version))\][^\n]*\n(.*?)(?=^## |^\[|\z)"
if ((Get-Content "$root\CHANGELOG.md" -Raw) -notmatch $section) { throw "CHANGELOG.md does not know $version." }
# A release shows every line break, so there must be none within a sentence. Those before items of a list stay.
$changes = $Matches[1].Trim() -replace '(?<=[^\r\n])\r?\n(?> *)(?!- |#|\r?\n)', ' '
$directions = if ($version -like '*-*') {
    "Download **$archive.zip** and extract it. To test the diagnostics, run ``lcctl.exe`` in that folder " +
        'without installing anything. Only start `install.cmd` if you want to replace your current installation. '
} else {
    "Download **$archive.zip**, extract it and start ``install.cmd``. "
}
$installation = $directions +
    'The [README](https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS#installation) says what to expect. ' +
    'The programs are not signed yet: ' +
    '[here](https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/blob/main/docs/code-signing.md) ' +
    'is how to check where they come from. ' +
    'The symbols are only useful for debuggers, and the licence of some libraries asks for their source code.'
Set-Content "$release\notes.md" "$changes`n`n### Installation`n`n$installation"

# They show that a download is complete; where it comes from, the attestation shows. In the format of sha256sum, with
# line feeds only, so that sha256sum --check reads it as well.
$sums = Get-ChildItem $release -File | Where-Object Name -ne 'notes.md' | Sort-Object Name | ForEach-Object {
    "$((Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant())  $($_.Name)`n"
}
[IO.File]::WriteAllText("$release\SHA256SUMS.txt", -join $sums, [Text.Encoding]::ASCII)

Get-ChildItem $release | Select-Object Name, Length
