$ErrorActionPreference = 'Stop'

# The archive goes into a temporary folder, not into the package: Chocolatey would make a command of every program in
# there. lcctl.exe copies itself and the decoders into the folder for programs.
$folder = Join-Path $env:TEMP "librecodec-$env:ChocolateyPackageVersion"
$archive = @{
    PackageName    = $env:ChocolateyPackageName
    Url64bit       = 'https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/releases/download/v__VERSION__/HEVC-HEIC-and-More-LibreCodec-__VERSION__.zip'
    Checksum64     = '__SHA256__'
    ChecksumType64 = 'sha256'
    UnzipLocation  = $folder
}
Install-ChocolateyZipPackage @archive

# For all users, like install.cmd, so that Store apps such as the media player of Windows 11 can use it.
& (Join-Path $folder 'lcctl.exe') install --all-users
if ($LASTEXITCODE -ne 0) {
    throw "lcctl.exe install failed with exit code $LASTEXITCODE."
}
Remove-Item $folder -Recurse -Force

$programFiles = if ($env:ProgramW6432) { $env:ProgramW6432 } else { $env:ProgramFiles }
Install-BinFile -Name 'lcctl' -Path (Join-Path $programFiles 'LibreCodecs\lcctl.exe')
