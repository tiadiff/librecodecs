
checks = machine.checks
print(machine.run("admin", r"""
if (Test-Path 'C:\Program Files\LibreCodecs\lcctl.exe') { & 'C:\Program Files\LibreCodecs\lcctl.exe' uninstall --all-users }
""")[1])
checks.snapshot(machine, "F0-none")
print(machine.run("admin", r"""
& 'C:\Check\0.15.0\lcctl.exe' install --all-users | Out-Null
"Exit code: $LASTEXITCODE"
""")[1])
print(machine.run("user", r"& 'C:\Program Files\LibreCodecs\lcctl.exe' install | Out-Null; $LASTEXITCODE")[1])
checks.snapshot(machine, "F1-0.15.0")
