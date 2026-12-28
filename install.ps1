# Installs or updates HEVC, HEIC, & More LibreCodec for all users of this computer. In PowerShell:
#
#     irm https://raw.githubusercontent.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/main/install.ps1 | iex
#
# It takes the latest release from GitHub, compares the SHA-256 checksum of its archive with the one GitHub has
# computed, unpacks the archive into a temporary folder and starts "lcctl.exe install --all-users" from there, as
# install.cmd does. Windows asks for permission. Everything runs in a script block of its own, so the PowerShell that
# runs it keeps its settings, and an error does not close it.

& {
    Set-StrictMode -Off
    $ErrorActionPreference = 'Stop'
    # The progress bar makes downloads in Windows PowerShell very slow.
    $ProgressPreference = 'SilentlyContinue'
    try {
        # Windows PowerShell does not always offer TLS 1.2, which GitHub needs.
        [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor
            [Net.SecurityProtocolType]::Tls12
    } catch {
        # A restricted PowerShell may not change it. If it could download this script, it can do without.
    }

    $repository = 'tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS'
    $product = 'HEVC, HEIC, & More LibreCodec'

    $architecture = if ($env:PROCESSOR_ARCHITEW6432) { $env:PROCESSOR_ARCHITEW6432 } else { $env:PROCESSOR_ARCHITECTURE }
    if (-not [Environment]::Is64BitOperatingSystem -or $architecture -ne 'AMD64') {
        throw "$product needs a 64-bit Windows on a processor from Intel or AMD."
    }
    if ([Environment]::OSVersion.Version.Build -lt 17763) {
        throw "$product needs Windows 11, or Windows 10 from version 1809."
    }

    $release = Invoke-RestMethod "https://api.github.com/repos/$repository/releases/latest" -UseBasicParsing
    $version = $release.tag_name -replace '^v', ''
    $name = "HEVC-HEIC-and-More-LibreCodec-$version.zip"
    $asset = $release.assets | Where-Object { $_.name -eq $name }
    if (-not $asset) {
        throw "The release $($release.tag_name) has no $name."
    }

    $folder = Join-Path ([IO.Path]::GetTempPath()) "librecodec-$([Guid]::NewGuid().ToString('N'))"
    New-Item -ItemType Directory $folder | Out-Null
    try {
        # GitHub shows the checksum it has computed for every file of a release. Should it not, SHA256SUMS.txt of the
        # release has it.
        $expected = $null
        if ($asset.digest -match '^sha256:([0-9a-fA-F]{64})$') {
            $expected = $Matches[1]
        } else {
            $sums = $release.assets | Where-Object { $_.name -eq 'SHA256SUMS.txt' }
            if ($sums) {
                $sumsFile = Join-Path $folder 'SHA256SUMS.txt'
                Invoke-WebRequest $sums.browser_download_url -OutFile $sumsFile -UseBasicParsing
                foreach ($line in Get-Content $sumsFile) {
                    if ($line -match "^([0-9a-fA-F]{64})  $([regex]::Escape($name))$") {
                        $expected = $Matches[1]
                        break
                    }
                }
            }
        }
        if (-not $expected) {
            throw "GitHub does not show the checksum of $name, so the download could not be checked."
        }

        Write-Host "Downloading $product $version ..."
        $archive = Join-Path $folder $name
        Invoke-WebRequest $asset.browser_download_url -OutFile $archive -UseBasicParsing
        $actual = (Get-FileHash $archive -Algorithm SHA256).Hash
        if ($actual -ne $expected) {
            throw "The download is damaged: its SHA-256 checksum is $actual instead of $expected."
        }

        $files = Join-Path $folder 'files'
        Expand-Archive $archive -DestinationPath $files
        Write-Host 'Installing it for all users. Windows asks for permission.'
        & (Join-Path $files 'lcctl.exe') install --all-users
        if ($LASTEXITCODE -ne 0) {
            throw "The installation has failed: lcctl.exe ended with $LASTEXITCODE."
        }
    } finally {
        Remove-Item $folder -Recurse -Force -ErrorAction SilentlyContinue
    }

    Write-Host ''
    Write-Host "Done. To remove $product, look for it under Settings > Apps."
}
