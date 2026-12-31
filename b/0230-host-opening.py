
"""Does a type open at a double click if a program is only offered for it, without being entered as the kind of file?"""
checks = machine.checks
def ask(title, script):
    code, output = machine.run("user", ". C:\\Check\\look.ps1\n. C:\\Check\\explorer.ps1\n" + script, 120)
    machine.photograph(name + "-" + title)
    print(f"#### {title}: {code}\n{output}")
ask("prepare", r"""
Copy-Item C:\Check\media\picture.psd C:\Check\user\sample.lcone
Copy-Item C:\Check\media\picture.psd C:\Check\user\sample.lctwo
New-Item 'HKCU:\Software\Classes\.lcone\OpenWithProgids' -Force | Out-Null
New-ItemProperty 'HKCU:\Software\Classes\.lcone\OpenWithProgids' -Name 'LibreCodecs.Picture' -Value 'LibreCodecs' | Out-Null
New-Item 'HKCU:\Software\Classes\.lctwo' -Value 'LibreCodecs.Picture' -Force | Out-Null
Add-Type -Namespace Desk -Name Tell -MemberDefinition '[DllImport("shell32.dll")] public static extern void SHChangeNotify(int what, int flags, IntPtr a, IntPtr b);'
[Desk.Tell]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)
Start-Sleep 2
foreach ($extension in '.lcone', '.lctwo') {
    "$extension kind=[$([Look]::Association($extension, 20, $null))] name=[$([Look]::Association($extension, 4, $null))] command=[$([Look]::Association($extension, 1, $null))]"
}
""")
for extension in ("lcone", "lctwo"):
    ask("open-" + extension, r"""
Start-Process 'C:\Check\user\sample.EXTENSION'
Start-Sleep 6
Get-Process OpenWith, dllhost, rundll32 -ErrorAction Ignore | Where-Object MainWindowTitle | ForEach-Object { "$($_.ProcessName) [$($_.MainWindowTitle)]" }
"OpenWith: $(@(Get-Process OpenWith -ErrorAction Ignore).Count)"
""".replace("EXTENSION", extension))
    machine.run("user", "Get-Process OpenWith -ErrorAction Ignore | Stop-Process -Force; Get-Process dllhost -ErrorAction Ignore | Where-Object MainWindowTitle | Stop-Process -Force", 60)
machine.run("user", r"Remove-Item 'HKCU:\Software\Classes\.lcone', 'HKCU:\Software\Classes\.lctwo' -Recurse", 60)
