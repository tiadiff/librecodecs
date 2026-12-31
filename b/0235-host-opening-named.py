
"""The same for a type that has a name already, but no program: with a class that says nothing, and without one."""
def ask(title, script):
    code, output = machine.run("user", ". C:\\Check\\look.ps1\n. C:\\Check\\explorer.ps1\n" + script, 120)
    machine.photograph(name + "-" + title)
    print(f"#### {title}: {code}\n{output}")
ask("prepare", r"""
$classes = 'HKCU:\Software\Classes'
foreach ($extension in 'lcthree', 'lcfour') {
    Copy-Item C:\Check\media\picture.psd "C:\Check\user\sample.$extension"
    New-Item "$classes\.$extension" -Value "${extension}file" -Force | Out-Null
    New-Item "$classes\.$extension\OpenWithProgids" -Force | Out-Null
    New-ItemProperty "$classes\.$extension\OpenWithProgids" -Name 'LibreCodecs.Picture' -Value 'LibreCodecs' | Out-Null
}
New-Item "$classes\lcthreefile\DefaultIcon" -Value '%SystemRoot%\System32\imageres.dll,-72' -Force | Out-Null
Add-Type -Namespace Desk -Name Tell -MemberDefinition '[DllImport("shell32.dll")] public static extern void SHChangeNotify(int what, int flags, IntPtr a, IntPtr b);'
[Desk.Tell]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)
Start-Sleep 2
foreach ($extension in '.lcthree', '.lcfour', '.dds', '.ai', '.thm') {
    "$extension kind=[$([Look]::Association($extension, 20, $null))] command=[$([Look]::Association($extension, 1, $null))] key=[$((Get-Item "Registry::HKEY_CLASSES_ROOT\$extension" -ErrorAction Ignore).GetValue(''))]"
}
""")
for extension in ("lcthree", "lcfour"):
    ask("open-" + extension, r"""
Start-Process 'C:\Check\user\sample.EXTENSION'
Start-Sleep 6
Get-Process OpenWith, dllhost -ErrorAction Ignore | Where-Object MainWindowTitle | ForEach-Object { "$($_.ProcessName) [$($_.MainWindowTitle)]" }
"OpenWith: $(@(Get-Process OpenWith -ErrorAction Ignore).Count)"
""".replace("EXTENSION", extension))
    machine.run("user", "Get-Process OpenWith -ErrorAction Ignore | Stop-Process -Force; Get-Process dllhost -ErrorAction Ignore | Where-Object MainWindowTitle | Stop-Process -Force", 60)
machine.run("user", r"Remove-Item 'HKCU:\Software\Classes\.lcthree', 'HKCU:\Software\Classes\.lcfour', 'HKCU:\Software\Classes\lcthreefile' -Recurse", 60)
