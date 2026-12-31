VERSION = '0.15.0'

print(machine.run("admin", r"""
& 'C:\Check\VERSION\lcctl.exe' install --all-users
"Exit code: $LASTEXITCODE"
""".replace("VERSION", VERSION))[1])
print(machine.run("user", r"""
& 'C:\Program Files\LibreCodecs\lcctl.exe' install
"Exit code: $LASTEXITCODE"
""")[1])
