STAGE = 'P0-programs'

"""Opens files as a double click does, and says which program has come to the front."""
import json
checks = machine.checks
FILES = {
    "C:\\Check\\media\\hevc-main.mp4": 9, "C:\\Check\\media\\av1-main.mkv": 9, "C:\\Check\\media\\flac.flac": 8,
    "C:\\Check\\media\\movie-flv.flv": 9, "C:\\Check\\media\\dts-51.dts": 8,
    "C:\\Check\\media\\picture.heic": 10, "C:\\Check\\media\\picture.jxl": 8, "C:\\Check\\media\\picture.psd": 8,
    "C:\\Check\\media\\picture-phone.dng": 9, "C:\\Check\\media\\picture.nef": 9, "C:\\Check\\media\\picture.kra": 8,
    "C:\\Check\\media\\previews\\drawing.svg": 9, "C:\\Check\\media\\previews\\samples.xlsx": 14,
    "C:\\Check\\media\\previews\\paper.rtf": 12, "C:\\Check\\media\\previews\\notes.md": 6,
    "C:\\Check\\media\\previews\\invoice.xml": 9, "C:\\Check\\media\\previews\\board.kicad_pcb": 14,
    "C:\\Check\\media\\previews\\message.eml": 8, "C:\\Check\\media\\previews\\visit.ics": 8,
}
OPEN = r"""
. C:\Check\explorer.ps1
Add-Type -Namespace Desk -Name Front -MemberDefinition '[DllImport("user32.dll")] public static extern int GetWindowThreadProcessId(IntPtr window, out int process);'
$known = @(Get-Process | ForEach-Object Id)
$known -join ',' | Set-Content C:\Check\user\known.txt
Start-Process 'FILE'
Start-Sleep SECONDS
$window = [Desk.Window]::GetForegroundWindow()
$text = New-Object Text.StringBuilder 300
[Desk.Window]::GetWindowTextW($window, $text, 300) | Out-Null
$id = 0
[Desk.Front]::GetWindowThreadProcessId($window, [ref]$id) | Out-Null
$others = Get-Process | Where-Object { $_.Id -notin $known -and $_.ProcessName -notin 'cmd', 'conhost', 'powershell', 'dllhost', 'RuntimeBroker', 'svchost', 'backgroundTaskHost', 'WmiPrvSE' } | ForEach-Object ProcessName | Sort-Object -Unique
"front=$((Get-Process -Id $id -ErrorAction Ignore).ProcessName) title=[$text] new=$($others -join ',')"
"""
CLOSE = r"""
$known = (Get-Content C:\Check\user\known.txt) -split ','
Get-Process | Where-Object { "$($_.Id)" -notin $known -and $_.ProcessName -notin 'cmd', 'conhost', 'powershell', 'dllhost', 'svchost', 'WmiPrvSE', 'RuntimeBroker', 'explorer', 'sihost', 'ctfmon' } | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep 1
"""
for index, (path, seconds) in enumerate(FILES.items()):
    file = path.rsplit("\\", 1)[1]
    code, output = machine.run("user", OPEN.replace("FILE", path).replace("SECONDS", str(seconds)), 120)
    machine.photograph(f"{STAGE}/double-click/{index:02}-{file}")
    print(f"{file:22} {output.strip()[-400:]}")
    machine.run("user", CLOSE, 120)
