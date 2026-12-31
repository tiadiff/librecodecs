
checks = machine.checks
print(checks.must(machine.run("admin", r"""
& 'C:\Check\0.16.0\lcctl.exe' install --all-users
"Exit code: $LASTEXITCODE"
""")))
