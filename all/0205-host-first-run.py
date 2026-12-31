
"""Programs that enter themselves when they are started, and what Windows shows about that."""
import time
checks = machine.checks
code, output = machine.run("user", r"""
foreach ($program in 'C:\Program Files\PowerToys\PowerToys.exe', 'C:\Program Files\Microsoft Office\root\Office16\WINWORD.EXE') {
    if (Test-Path $program) { Start-Process $program; "Started $program" } else { "Not there: $program" }
}
Start-Sleep 45
Get-Process PowerToys*, WINWORD -ErrorAction Ignore | Format-Table Name, Id, MainWindowTitle | Out-String
""")
print(code, output)
machine.photograph(name + "-started")
print(machine.run("user", "Get-Process WINWORD, PowerToys.Settings -ErrorAction Ignore | Stop-Process -Force")[1])
