$ErrorActionPreference = 'Stop'

Uninstall-BinFile -Name 'lcctl'

$programFiles = if ($env:ProgramW6432) { $env:ProgramW6432 } else { $env:ProgramFiles }
$tool = Join-Path $programFiles 'LibreCodecs\lcctl.exe'
if (Test-Path $tool) {
    & $tool uninstall --all-users
    if ($LASTEXITCODE -ne 0) {
        throw "lcctl.exe uninstall failed with exit code $LASTEXITCODE."
    }
} else {
    Write-Warning "$tool is gone already, so LibreCodec was removed in another way."
}
