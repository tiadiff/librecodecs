
"""The programs that people have beside LibreCodec, from their makers. The checksums are those of the WinGet catalogue."""
import concurrent.futures, hashlib, subprocess, time
checks = machine.checks
GITHUB = "https://github.com/"
PROGRAMS = {
    "libreoffice.msi": ("https://download.documentfoundation.org/libreoffice/stable/26.8.4/win/x86_64/LibreOffice_26.8.4_Win_x86-64.msi",
        "EE44CBDB322E78EB730CCC4F6A3363443F71918B8AC7970DD3297A44DA4588DB"),
    "freecad.exe": (GITHUB + "FreeCAD/FreeCAD/releases/download/1.1.4/FreeCAD_1.1.4-Windows-x86_64-py311-installer.exe",
        "845F7101D33FAF257A82A0CADC5F4F3804441F46EE493EB32B92FCF9C7147A24"),
    "kicad.exe": (GITHUB + "KiCad/kicad-source-mirror/releases/download/9.0.8/kicad-9.0.8-x86_64.exe",
        "F853F81DD6A90C769C521A35C438C5657FE39AAEBE9967C8A74E743540920EB5"),
    "blender.msi": ("https://download.blender.org/release/Blender5.3/blender-5.3.1-windows-x64.msi",
        "7FEE8F729B655C758097C70800D0E9C582F7308B6C619647D1CF0BFBE423E8B0"),
    "krita.exe": ("https://download.kde.org/stable/krita/5.3.5/krita-x64-5.3.5-setup.exe",
        "C21930C3D409519A873D3DE9793068DF954C21A4209C3AC42EF7732F82BEAF27"),
    "powertoys.exe": (GITHUB + "microsoft/PowerToys/releases/download/v0.103.3622/PowerToysSetup-0.103.3622.0-x64.exe",
        "85FD478A7BFE3AA88106881A099EB59895242035DCBA013C0167475CF556B8F7"),
    "sagethumbs.exe": ("https://sourceforge.net/projects/sagethumbs/files/sagethumbs_2.0.0.23_setup.exe/download",
        "705D743E28B487E34A4A7245A0DBC303A10E45BA0FD9E4DA4101C8CDF506839A"),
    "xnshell.exe": ("https://download.xnview.com/old_versions/XnShellEx/XnShellEx64-4.2.5.exe",
        "BC25141333A9E468612FB6091D8CF807D890743CF3CE22F77AB600ECD01511CA"),
    "paintdotnet.zip": (GITHUB + "paintdotnet/release/releases/download/v5.2.1/paint.net.5.2.1.winmsi.x64.zip",
        "7669A5579DA47DC9DD3094AFFE9E92E3C923A92018A5D231A0BD1BC8A5FF1D53"),
    "office.exe": ("https://officecdn.microsoft.com/pr/wsus/setup.exe", None),
}
folder = SHARE / "programs"
folder.mkdir(exist_ok=True)

def fetch(item):
    file, (address, checksum) = item
    done = subprocess.run(["curl", "-fsSL", "--retry", "4", "--max-time", "1500", "-o", folder / file, address],
                          capture_output=True, text=True)
    if done.returncode:
        return f"{file}: {done.stderr.strip()[-200:]}"
    found = hashlib.sha256((folder / file).read_bytes()).hexdigest().upper()
    if checksum and found != checksum:
        (folder / file).unlink()
        return f"{file}: {found}"
    return f"{file}: {(folder / file).stat().st_size // 1048576} MiB"

(folder / "office.xml").write_text("""<Configuration>
  <Add OfficeClientEdition="64" Channel="Current">
    <Product ID="O365ProPlusRetail"><Language ID="en-us" /><ExcludeApp ID="Groove" /><ExcludeApp ID="Lync" /><ExcludeApp ID="OneDrive" /><ExcludeApp ID="Teams" /></Product>
    <Product ID="VisioProRetail"><Language ID="en-us" /></Product>
    <Product ID="ProjectProRetail"><Language ID="en-us" /></Product>
  </Add>
  <Display Level="None" AcceptEULA="TRUE" />
  <Property Name="AUTOACTIVATE" Value="0" />
  <Updates Enabled="FALSE" />
</Configuration>
""")
with concurrent.futures.ThreadPoolExecutor(5) as pool:
    for line in pool.map(fetch, PROGRAMS.items()):
        print(line)

INSTALL = r"""
$programs = [ordered]@{
    'office.exe' = '/configure C:\Check\programs\office.xml'
    'libreoffice.msi' = '/qn /norestart ALLUSERS=1'
    'freecad.exe' = '/S /AllUsers'
    'kicad.exe' = '/S /allusers'
    'blender.msi' = '/qn /norestart ALLUSERS=1'
    'krita.exe' = '/S'
    'powertoys.exe' = '/quiet /norestart'
    'xnshell.exe' = '/VERYSILENT /NORESTART /SUPPRESSMSGBOXES'
    'sagethumbs.exe' = '/S'
    'paintdotnet.zip' = '/qn /norestart'
}
Get-Shared 'programs/office.xml' 'C:\Check\programs\office.xml'
foreach ($file in $programs.Keys) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    try {
        $target = "C:\Check\programs\$file"
        Get-Shared "programs/$file" $target
        if ($file -like '*.zip') {
            Expand-Archive $target "$target.files" -Force
            $target = (Get-ChildItem "$target.files" -Recurse -Filter *.msi | Select-Object -First 1).FullName
        }
        $process = if ($target -like '*.msi') {
            Start-Process msiexec.exe "/i `"$target`" $($programs[$file])" -PassThru
        } else {
            Start-Process $target $programs[$file] -PassThru
        }
        $process.Handle | Out-Null
        if (-not $process.WaitForExit(1500000)) { "$file does not end"; continue }
        "$file ended with $($process.ExitCode) after $([int]$watch.Elapsed.TotalSeconds) s"
    } catch {
        "$file $_"
    }
}
Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*', 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*' -ErrorAction Ignore |
    Where-Object DisplayName | Sort-Object DisplayName | ForEach-Object { "  $($_.DisplayName) $($_.DisplayVersion)" }
Get-PSDrive C | ForEach-Object { "Free: $([math]::Round($_.Free / 1GB)) GB" }
"""
start = time.monotonic()
code, output = machine.run("admin", INSTALL, 5400)
print(code, f"{(time.monotonic() - start) / 60:.0f} min")
print(output)
