
checks = machine.checks
print(checks.must(machine.run("admin", r"""
$entry = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\LibreCodecs'
cmd.exe /d /c "$($entry.UninstallString)"
"Exit code: $LASTEXITCODE; folder left: $(Test-Path 'C:\Program Files\LibreCodecs')"
"Tasks left: $(@(Get-ScheduledTask -TaskPath '\LibreCodecs\' -ErrorAction Ignore).Count)"
""")))
