
print(machine.run("admin", r"""
Get-CimInstance Win32_Process -Filter "Name = 'lcctl.exe' or Name = 'consent.exe'" | ForEach-Object { "$($_.Name) $($_.ProcessId) $($_.CreationDate) $($_.CommandLine)" }
Get-ScheduledTask -TaskPath '\LibreCodecs\' | ForEach-Object { $info = $_ | Get-ScheduledTaskInfo; "$($_.TaskName) $($_.State) last $($info.LastRunTime) result 0x$('{0:X8}' -f $info.LastTaskResult)" }
"Version: $((Get-ItemProperty 'HKLM:\SOFTWARE\LibreCodecs').Version)"
Get-Process lcctl, consent -ErrorAction Ignore | Stop-Process -Force
Start-Sleep 2
"Left: $(@(Get-Process lcctl -ErrorAction Ignore).Count)"
""")[1])
