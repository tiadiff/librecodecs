
"""Programs for construction that draw thumbnails of their files themselves."""
import concurrent.futures, hashlib, subprocess, time
checks = machine.checks
PROGRAMS = {
    "freecad.exe": ("https://github.com/FreeCAD/FreeCAD/releases/download/1.1.4/FreeCAD_1.1.4-Windows-x86_64-py311-installer.exe",
        "845F7101D33FAF257A82A0CADC5F4F3804441F46EE493EB32B92FCF9C7147A24"),
    "blender.msi": ("https://download.blender.org/release/Blender5.3/blender-5.3.1-windows-x64.msi",
        "7FEE8F729B655C758097C70800D0E9C582F7308B6C619647D1CF0BFBE423E8B0"),
    "edrawings.exe": ("https://dl-ak.solidworks.com/nonsecure/edrawings/e2027sp0/35.0.0.5100-YGGX055N/pfw/eDrawingsFullAllX64.exe",
        "75D9AC83235D055B244D37426C54EAD36A0CFA55A504ABD9A1160D5A1489DB05"),
    "sketchup.exe": ("https://download.sketchup.com/SketchUp-2027-0-300-211.exe",
        "B118C34E0B37DA76595C73DFCB85E1B0A153CCBE281C6E303CC7FEE975B7DABB"),
    "designreview.exe": ("https://dds.autodesk.com/NetSWDLD/ODIS/prd/2025/ADR/C1AF4762-AE0A-3B4E-836B-D4C091BF46F8/SFX/ADR_2018_en_win_db.sfx.exe",
        "25695765222EE86E03F28A23017442957C00D24B187CAFE3E8B1348C5663C99D"),
    "gimp.exe": ("https://download.gimp.org/gimp/v3.2/windows/gimp-3.2.6-setup.exe",
        "9337CCCBC01D4098EE7A3DAB215B3AFBE6ECE99C5287C92441D6F12CF541EBCA"),
}
folder = SHARE / "programs"
folder.mkdir(exist_ok=True)

def fetch(item):
    file, (address, checksum) = item
    if (folder / file).exists():
        return f"{file}: there already"
    done = subprocess.run(["curl", "-fsSL", "-A", "Mozilla/5.0 (Windows NT 10.0; Win64; x64)", "--retry", "4", "--max-time", "1500",
                           "-o", folder / file, address], capture_output=True, text=True)
    if done.returncode:
        return f"{file}: {done.stderr.strip()[-200:]}"
    found = hashlib.sha256((folder / file).read_bytes()).hexdigest().upper()
    if found != checksum:
        (folder / file).unlink()
        return f"{file}: {found}"
    return f"{file}: {(folder / file).stat().st_size // 1048576} MiB"

with concurrent.futures.ThreadPoolExecutor(6) as pool:
    for line in pool.map(fetch, PROGRAMS.items()):
        print(line)

INSTALL = r"""
$programs = [ordered]@{
    'freecad.exe' = '/AllUsers /S'
    'blender.msi' = '/qn /norestart ALLUSERS=1'
    'edrawings.exe' = '/S /V/quiet /V/norestart'
    'sketchup.exe' = '/silent'
    'designreview.exe' = '--quiet'
    'gimp.exe' = '/VERYSILENT /NORESTART /ALLUSERS /SUPPRESSMSGBOXES'
}
foreach ($file in $programs.Keys) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    try {
        $target = "C:\Check\programs\$file"
        Get-Shared "programs/$file" $target
        $process = if ($target -like '*.msi') {
            Start-Process msiexec.exe "/i `"$target`" $($programs[$file])" -PassThru
        } else {
            Start-Process $target $programs[$file] -PassThru
        }
        $process.Handle | Out-Null
        if (-not $process.WaitForExit(900000)) { "$file does not end"; Stop-Process -Id $process.Id -Force; continue }
        "$file ended with $($process.ExitCode) after $([int]$watch.Elapsed.TotalSeconds) s"
    } catch {
        "$file $_"
    }
}
Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*', 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*', 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*' -ErrorAction Ignore |
    Where-Object DisplayName | Sort-Object DisplayName | ForEach-Object { "  $($_.DisplayName) $($_.DisplayVersion)" }
"""
start = time.monotonic()
code, output = machine.run("admin", INSTALL, 5400)
print(code, f"{(time.monotonic() - start) / 60:.0f} min")
print(output)
