"""What is tried in the virtual machine, one step after the other.

Scenario a: the public 0.15.0 on a clean Windows, its automatic update to the candidate and the removal. Then try the
same beside the programs that other people have, and finally while nobody is signed in.
Scenario b: the candidate on a clean Windows, the other programs on top of it, and another update.

A step prints what it finds. run.check() says whether that is as it should be, and the steps go on in any case.
"""

import concurrent.futures
import hashlib
import json
import os
import re
import shutil
import statistics
import subprocess
import time
import wave

import checks
import fuji
import startup
from checks import LOOK, must

OLD = "0.15.0"
OLD_CHECKSUM = "cc16f95ae8802b816ed6a31e59d832db7d496eefb08febb55ae6450c2a30b2fa"
NEW = "0.16.0"
ARCHIVE = "HEVC-HEIC-and-More-LibreCodec-{}.zip"
STEPS = []


def step(scenarios):
    def add(function):
        STEPS.append((scenarios, function))
        return function
    return add


# --- What all steps need

def known_extensions(root):
    containers = (root / "src/setup/containers.cpp").read_text("utf-8")
    formats = (root / "src/image/picture_formats.cpp").read_text("utf-8")
    found = set(re.findall(r'\{L"(\.[^"]+)", L"[a-z]+/', containers))
    found |= set(re.findall(r'L"(\.[A-Za-z0-9_+\-]+)"', formats))
    return sorted(extension.lower() for extension in found)


def fetch(address, target, checksum=None, attempts=4):
    """Returns None, or what has gone wrong."""
    problem = ""
    # SourceForge serves an HTML page to browsers and the installer to a download client. All mirrors must supply
    # the same bytes; the checksum from the catalogue is mandatory on each attempt.
    sourceforge = address.startswith("https://sourceforge.net/projects/sagethumbs/files/")
    if sourceforge and not checksum:
        raise ValueError("A checksum is required for this installer")
    sources = [address]
    if sourceforge:
        sources += [f"https://{mirror}.sourceforge.net/project/sagethumbs/sagethumbs_2.0.0.23_setup.exe"
                    for mirror in ("downloads", "master.dl", "pilotfiber.dl")]
    agent = [] if sourceforge else ["-A", "Mozilla/5.0 (Windows NT 10.0; Win64; x64)"]
    for attempt in range(attempts):
        done = subprocess.run(["curl", "-fsSL", *agent, "--max-time", "1500", "-o", str(target),
                               sources[attempt % len(sources)]], capture_output=True, text=True)
        if done.returncode == 0:
            with target.open("rb") as source:
                found = hashlib.file_digest(source, "sha256").hexdigest()
            if not checksum or found == checksum.lower():
                return None
            problem = "another file: " + found
        else:
            problem = done.stderr.strip()[-160:]
        time.sleep(2)
    target.unlink(missing_ok=True)
    return problem


@step("ab")
def share(run):
    share = run.share
    tests = run.here.parent
    for name in ("look.ps1", "explorer.ps1", "sound.ps1", "observation.cs"):
        shutil.copy(run.here / name, share / name)
    (share / "extensions.txt").write_text("\n".join(known_extensions(tests.parent)) + "\n", "utf-8")
    for folder in ("media", "support"):
        shutil.copytree(tests / folder, share / folder, dirs_exist_ok=True)
    old = ARCHIVE.format(OLD)
    address = f"https://github.com/{os.environ['GITHUB_REPOSITORY']}/releases/download/v{OLD}/{old}"
    problem = fetch(address, share / old, OLD_CHECKSUM)
    if problem:
        raise RuntimeError(f"the public {OLD}: {problem}")
    run.check(True, f"the public {OLD} has its checksum {OLD_CHECKSUM}")

    real = share / "real"
    real.mkdir(exist_ok=True)
    entries = json.loads((run.here / "files.json").read_text("utf-8"))
    with concurrent.futures.ThreadPoolExecutor(8) as pool:
        problems = list(pool.map(lambda entry: fetch(entry["address"], real / entry["name"], entry["sha256"]), entries))
    failed = [entry["name"] for entry, problem in zip(entries, problems) if problem]
    run.check(not failed, f"{len(entries) - len(failed)} of {len(entries)} files from other collections; missing {failed}")
    run.report["files"] = [entry["name"] for entry in entries if entry["name"] not in failed]
    for name in ("media", "real"):
        shutil.make_archive(str(share / name), "zip", share / name)
    fuji.prepare(run, fetch)
    make_sounds(share / "sounds")
    if run.case == "a":
        import tones
        tones.generate(share / "sounds", run.results)
        shutil.make_archive(str(share / "sounds"), "zip", share / "sounds")


def make_sounds(folder):
    folder.mkdir(exist_ok=True)
    # Give the virtual endpoint a known silent last period. No Store app, file association or decoder is involved.
    with wave.open(str(folder / "digital-silence.wav"), "wb") as quiet:
        quiet.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
        quiet.writeframes(bytes(24000 * 4))
    tone = ["-f", "lavfi", "-i", "sine=frequency=440:duration=25:sample_rate=48000"]
    picture = ["-f", "lavfi", "-i", "testsrc2=size=1280x720:rate=30:duration=25", *tone, "-shortest"]
    strict = ["-strict", "-2"]
    for name, arguments in {
        "tone.mp3": [*tone, "-c:a", "libmp3lame"], "tone.wav": [*tone, "-c:a", "pcm_s16le"], "tone.m4a": [*tone, "-c:a", "aac"],
        "tone.flac": [*tone, "-c:a", "flac"], "tone.wv": [*tone, "-c:a", "wavpack"], "tone.tta": [*tone, "-c:a", "tta"],
        "tone.dts": [*tone, "-c:a", "dca", *strict],
        "around.opus": [*tone, "-ac", "6", "-c:a", "libopus", "-mapping_family", "1"],
        "film.mp4": [*picture, "-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "aac"],
        "film.mkv": [*picture, "-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "ac3"],
        "hevc.mkv": [*picture, "-c:v", "libx265", "-x265-params", "log-level=error", "-pix_fmt", "yuv420p", "-c:a", "dca", *strict],
        "flash.flv": [*picture, "-c:v", "flv1", "-ar", "44100", "-c:a", "libmp3lame"],
        "theora.ogv": [*picture, "-c:v", "libtheora", "-c:a", "libvorbis", "-ac", "2"],
        "dvd.mpg": [*picture, "-c:v", "mpeg2video", "-c:a", "mp2"],
        "prores.mov": [*picture, "-c:v", "prores_ks", "-c:a", "pcm_s16le"],
    }.items():
        subprocess.run(["ffmpeg", "-v", "error", "-y", *arguments, str(folder / name)], check=True)
    # Change the container without encoding the streams again. This is a short transport-stream sample, not a film.
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", str(folder / "film.mkv"), "-map", "0:v:0", "-map", "0:a:0",
                    "-c", "copy", "-mpegts_m2ts_mode", "1", str(folder / "remux.m2ts")], check=True)
    shutil.make_archive(str(folder), "zip", folder)


@step("ab")
def system(run):
    machine = run.machine
    print(must(machine.run("admin", r"""
$version = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
"$((Get-CimInstance Win32_OperatingSystem).Caption) $($version.DisplayVersion) $($version.CurrentBuild).$($version.UBR)"
"Processor: $((Get-CimInstance Win32_Processor).Name); memory: $([math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB)) GB"
"Defender: $((Get-MpComputerStatus).RealTimeProtectionEnabled); UAC: $((Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System').EnableLUA)"
Get-AppxPackage | Where-Object Name -Match 'Photos|Zune|Raw|HEIF|HEVC|AV1|VP9|WebMedia|Webp|MPEG2|Clipchamp|Store$' | Sort-Object Name | ForEach-Object { "  $($_.Name) $($_.Version)" }
'Choices of the user:'
foreach ($extension in '.mp4', '.mkv', '.flac', '.avi', '.tif', '.svg', '.jpg', '.pdf') {
    "  $extension $((Get-ItemProperty "HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$extension\UserChoice" -ErrorAction Ignore).ProgId)"
}
foreach ($name in 'look.ps1', 'explorer.ps1', 'sound.ps1', 'observation.cs', 'extensions.txt') { Get-Shared $name "C:\Check\$name" }
Get-Shared 'support/update_test.ps1' 'C:\Check\support\update_test.ps1'
foreach ($name in 'media', 'real', 'sounds') {
    Get-Shared "$name.zip" "C:\Check\$name.zip"
    Expand-Archive "C:\Check\$name.zip" "C:\Check\$name" -Force
}
Get-Shared 'HEVC-HEIC-and-More-LibreCodec-0.15.0.zip' 'C:\Check\old.zip'
Expand-Archive 'C:\Check\old.zip' 'C:\Check\old' -Force
# The first use of the old media player asks questions otherwise.
reg.exe add HKLM\SOFTWARE\Policies\Microsoft\WindowsMediaPlayer /v GroupPrivacyAcceptance /t REG_DWORD /d 1 /f | Out-Null
""", 900)))
    run.check(must(machine.run("admin", "@(Get-CimInstance Win32_SoundDevice | Where-Object Status -eq 'OK').Count")).strip() != "0",
              "the virtual sound card is available")
    machine.press("esc")  # Windows 11 begins with an open start menu
    time.sleep(2)
    machine.press("esc")


# --- LibreCodec comes, is updated and goes

def installed(run, folder, version):
    """Check all three binaries against the archive in the guest, not just the name in Settings."""
    output = must(run.machine.run("admin", r"""
$dist = 'C:\Check\FOLDER'
. C:\Check\support\update_test.ps1
$same = foreach ($file in 'lcctl.exe', 'librecodecs.dll', 'x86\librecodecs.dll') {
    (Get-FileHash (Join-Path $programFolder $file)).Hash -eq (Get-FileHash (Join-Path $dist $file)).Hash
}
"RESULT $(Get-InstalledVersion) $((Get-ItemProperty $userKey -ErrorAction Ignore).Approved) $($same -notcontains $false)"
""".replace("FOLDER", folder), 120)).strip()
    run.check(f"RESULT {version} {version} True" in output, f"installed versions and files of {version}: {output}")


def install_by_user(run, folder, version):
    """As people do it: a double click on install.cmd without the rights of an administrator, and Windows asks."""
    machine = run.machine
    if run.system == "win11":
        # The virtual display of 25H2 can stay on Start with the consent question on another desktop. This is the
        # elevated path of the same installer. Do not leave a blocked copy of lcctl running during the update.
        print(must(machine.run("admin", fr"""
'' | & 'C:\Check\{folder}\install.cmd'
if ($LASTEXITCODE -ne 0) {{ throw "The installation failed with $LASTEXITCODE." }}
""", 360)))
        print("Started as administrator: this does not test the consent question.")
        installed(run, folder, version)
        return
    machine.press("esc")
    time.sleep(1)
    job = machine.begin("user", fr"""
$process = Start-Process 'C:\Check\{folder}\install.cmd' -PassThru
$process.Handle | Out-Null
$process.WaitForExit(200000) | Out-Null
"install.cmd ended with $($process.ExitCode)"
""")
    asked = False
    for _ in range(25):
        if must(machine.run("admin", "@(Get-Process consent -ErrorAction Ignore).Count")).strip() != "0":
            asked = True
            break
        time.sleep(1)
    time.sleep(4)
    machine.photograph(f"{run.name}/permission")
    machine.press("alt", "y")
    for _ in range(40):
        time.sleep(2)
        if must(machine.run("admin", r"(Get-ItemProperty 'HKLM:\SOFTWARE\LibreCodecs' -ErrorAction Ignore).Version")).strip() == version:
            break
    time.sleep(8)
    machine.photograph(f"{run.name}/installed")
    machine.press("ret")
    job.finished.wait(210)
    print(job.output.decode("utf-8", "replace").strip())
    found = must(machine.run("user", r"""
"$((Get-ItemProperty 'HKLM:\SOFTWARE\LibreCodecs' -ErrorAction Ignore).Version) $((Get-ItemProperty 'HKCU:\Software\LibreCodecs' -ErrorAction Ignore).Approved)"
""")).strip()
    run.check(asked and found == f"{version} {version}" and job.code == 0,
              f"installed by the user after the question of Windows: {found}")
    installed(run, folder, version)


def update_by_windows(run):
    output = must(run.machine.run("admin", r"""
$dist = 'C:\Check\new'
. C:\Check\support\update_test.ps1
$version = '0.16.0'
$name = "$archivePrefix$version.zip"
$target = Join-Path $work $version
New-Item $target -ItemType Directory -Force | Out-Null
Copy-Item 'C:\Check\new.zip' (Join-Path $target $name)
Get-Shared 'release/SHA256SUMS.txt' (Join-Path $target 'SHA256SUMS.txt')
$job = Start-Server $version
try {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    "The scheduled update ended with $(Invoke-Update $address) after $([int]$watch.Elapsed.TotalSeconds) s"
} finally {
    Stop-Job $job
    Remove-Job $job -Force
    Remove-Item $work -Recurse -Force
}
$limit = (Get-Date).AddMinutes(3)
while ((Get-ItemProperty $userKey -ErrorAction Ignore).Approved -cne $version -and (Get-Date) -lt $limit) { Start-Sleep 1 }
$same = foreach ($file in 'lcctl.exe', 'librecodecs.dll', 'x86\librecodecs.dll') {
    (Get-FileHash (Join-Path $programFolder $file)).Hash -eq (Get-FileHash (Join-Path $dist $file)).Hash
}
"RESULT $(Get-InstalledVersion) $((Get-ItemProperty $userKey -ErrorAction Ignore).Approved) $($same -notcontains $false)"
""", 1300))
    print(output.strip())
    run.check(f"RESULT {NEW} {NEW} True" in output, "updated by the task of Windows, also for the user")
    installed(run, "new", NEW)


def remove(run):
    output = must(run.machine.run("admin", r"""
$entry = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\LibreCodecs'
cmd.exe /d /c "$($entry.UninstallString)"
"RESULT $LASTEXITCODE $(Test-Path 'C:\Program Files\LibreCodecs') $(@(Get-ScheduledTask -TaskPath '\LibreCodecs\' -ErrorAction Ignore).Count)"
"""))
    print(output.strip())
    run.check("RESULT 0 False 0" in output, "removed, with its folder and its tasks")


def look_back(run, before, after, removed=False, over_our_offer=False):
    """What is different for the user, and whether that is allowed."""
    for bits in (64, 32):
        offered = {"installed_after": "2-new", "clean": "0-before"} if over_our_offer else {}
        for line in checks.wrong_programs(run.results, before, after, bits, **offered):
            run.check(False, f"{bits} bits: {line}")
        for line in checks.wrong_thumbnails(run.results, before, after, bits, **offered):
            run.check(False, f"{bits} bits: {line}")
        changes = checks.compare_associations(run.results, before, after, bits)
        additions = checks.newly_registered_apps(run.results, before, after, bits, changes) if removed else set()
        if additions:
            print(f"{bits} bits: newly registered apps on unassigned extensions: {sorted(additions)}")
        unexplained = [change for change in changes if change[0] not in additions]
        run.check(not removed or not unexplained,
                  f"{before} to {after}, {bits} bits: {len(changes)} changes, {len(unexplained)} outside new apps")
    lines, restless = checks.compare_registry(run.results, before, after)
    (run.results / run.name).mkdir(exist_ok=True)
    (run.results / run.name / f"registry-{before}-{after}.txt").write_text("\n".join(lines), "utf-8")
    print(f"{len(lines)} differences in the registry; {restless} volatile entries left out")
    choices = [line for line in lines if "\\UserChoice" in line]
    run.check(not choices, f"the choices of the user are the same {choices[:3]}")
    lost = checks.lost_file_types(run.results, lines, before, after, over_our_offer)
    run.check(not lost, f"existing file kinds and MIME types stay the same: {lost[:4]}")
    if removed:
        left = [line for line in lines if checks.is_ours(line) and "\\Explorer\\FileExts\\" not in line]
        run.check(not left, f"nothing of LibreCodec is left in the registry {left[:4]}")


def names_in_lists(run):
    output = must(run.machine.run("user", r"""
$counts = foreach ($list in 'MediaSources', 'Transforms') {
    $key = Get-Item "HKCU:\Software\Classes\MediaFoundation\$list\Preferred" -ErrorAction Ignore
    if ($key) { $key.ValueCount } else { 0 }
}
"RESULT $($counts -join ' ')"
"""))
    counts = [int(text) for text in output.split("RESULT")[1].split()]
    run.check(0 < sum(counts) < 110, f"short lists for Store apps: {counts[0]} sources, {counts[1]} decoders")


# --- What people see and hear

def measure_players(run, label, files):
    """Milliseconds until something is heard, with the old player and with the one from the Store: the median of three."""
    load = label in ("candidate-load", "native-load")
    if load and (run.report.get("series") != "clock" or files != CLOCK_FILES):
        raise ValueError("No synthetic workload in the original trials")
    output = must(run.machine.run("user", r"""
. C:\Check\sound.ps1
$launches = [Collections.Generic.List[object]]::new()
[Sound]::StartObserver()
# A fresh endpoint can latch a nonzero reading indefinitely with no render packets.
# Submit 500 ms of digital silence to winmm once per block, before the normal quiet interval.
$quiet = [System.Media.SoundPlayer]::new('C:\Check\sounds\digital-silence.wav')
try {
    $quiet.Load()
    $quiet.PlaySync()
} finally {
    $quiet.Dispose()
}
Stop-Players
"QUIET $([Sound]::Peak() -le 0.0005)"
foreach ($player in 'wmplayer', $storePlayer) {
    if (LOAD_FLAG -and $player -eq $storePlayer) { [Sound]::StartAnalysis() }
    foreach ($file in 'FILES' -split ',') {
        if ($player -eq 'wmplayer' -and $file -notin 'tone.mp3', 'film.mp4') { continue }
        $times = foreach ($round in 1..3) {
            $trace = if ($player -eq $storePlayer) { [LaunchTrace]::new($file, $round) }
            Measure-Start $player "C:\Check\sounds\$file" -trace $trace
            Stop-Players
            if ($trace) { $launches.Add($trace) }
        }
        "TIME $(if ($player -eq 'wmplayer') { 'old' } else { 'store' }) $file $($times -join ' ')"
    }
}
[Sound]::StopObserver()
foreach ($launch in $launches) {
    [Sound]::Annotate($launch)
    'TRACE ' + ($launch | ConvertTo-Json -Depth 4 -Compress)
}
""".replace("FILES", ",".join(files)).replace("LOAD_FLAG", "$true" if load else "$false"), 1500))
    table = {}
    for line in output.splitlines():
        if line.startswith("TIME "):
            _, player, file, *times = line.split()
            table[f"{player} {file}"] = [int(value) for value in times]
    (run.results / f"players-{label}.json").write_text(json.dumps(table, indent=1))
    run.check(len(table) == len(files) + 2 and all(len(times) == 3 for times in table.values()),
              f"{len(table)} player and file pairs, three attempts each")
    for name, times in table.items():
        print(f"  {name:20} {' '.join(map(str, times))} ms")
    startup.record(run, label, files, table, output)
    return table


ALL_SOUNDS = ["tone.mp3", "tone.wav", "tone.m4a", "tone.flac", "film.mp4", "film.mkv", "hevc.mkv", "flash.flv", "theora.ogv", "dvd.mpg",
              "prores.mov", "tone.wv", "tone.tta", "tone.dts", "around.opus", "remux.m2ts"]


def raw_baseline(run):
    """Ask the shell before installing either version. Generated files do not come from real cameras."""
    output = must(run.machine.run("user", LOOK + r"""
$raw = Get-AppxPackage Microsoft.RawImageExtension
if ($raw) { "STORE $($raw.Version)" }
$dest = "C:\Users\$env:USERNAME\Pictures\baseline-raw"
New-Item $dest -ItemType Directory -Force | Out-Null
foreach ($path in 'media\picture.crw','media\picture.nef','real\z-canon-10d.crw','real\z-nikon-d70.nef') {
    $name = Split-Path $path -Leaf
    if (-not (Test-Path "C:\Check\$path")) { continue }
    Copy-Item "C:\Check\$path" $dest -Force
    $result = [Look]::Thumbnail("$dest\$name", 256, 8, "C:\Check\user\baseline-$name.png")
    "RAW $name 0x{0:X8}" -f $result
}
"""))
    print(output)
    table = dict(re.findall(r"RAW (\S+) (0x[0-9A-F]{8})", output))
    run.state["raw_store"] = "STORE " in output
    run.state["raw_before"] = table
    run.check(len(table) == 4, "four raw controls before installation")


@step("ab")
def before(run):
    run.state["without"] = measure_players(run, "without", ALL_SOUNDS)
    run.check(statistics.median(run.state["without"]["store tone.mp3"]) > 0, "the player starts on a clean Windows")


@step("ab")
def package(run):
    """While Windows was being installed, the workflow verified the commit and downloaded its release build."""
    reference = os.environ.get("REVISION", "local")
    build = os.environ.get("CANDIDATE", "local")
    release = run.share / "release"
    until = time.monotonic() + 100 * 60
    while not release.is_dir():
        if time.monotonic() >= until:
            raise TimeoutError(f"no archive of build {build}")
        time.sleep(5)
    # Do this only after the archive arrives. Store provisioning during the wait can change the installed decoders.
    # Exercise the same Windows 11 image with (A) and without (B) the Store package, for this disposable user only.
    if run.case == "b" and run.system == "win11":
        print(must(run.machine.run("user", r"""
if ($env:COMPUTERNAME -ne 'DESKTOP' -or $env:USERNAME -ne 'Tester' -or
    -not (Test-Path 'C:\Check\media\picture.nef')) { throw 'Not the disposable test account.' }
Get-AppxPackage Microsoft.RawImageExtension | Remove-AppxPackage -ErrorAction Stop
'Store RAW extension absent for the disposable test account'
""", 180)))
    raw_baseline(run)
    fuji.inspect(run, "before")
    if run.case == "b" and run.system == "win11":
        run.check(not run.state["raw_store"], "the second image has no Store RAW provider")
    checks.snapshot(run.machine, "0-before")  # after the Store has had time to provision its apps
    archive = release / ARCHIVE.format(NEW)
    checksum = hashlib.sha256(archive.read_bytes()).hexdigest()
    if f"{checksum}  {archive.name}" not in (release / "SHA256SUMS.txt").read_text("utf-8-sig").splitlines():
        raise ValueError(f"the candidate is not the one in the manifest: {checksum}")
    run.report.update(revision=reference, build=build, sha256=checksum)
    run.check(True, f"{reference}, release build {build}, SHA256 {checksum}")
    must(run.machine.run("admin", r"""
Get-Shared 'release/HEVC-HEIC-and-More-LibreCodec-0.16.0.zip' 'C:\Check\new.zip'
if ((Get-FileHash 'C:\Check\new.zip').Hash -ne 'CHECKSUM') { throw 'The archive did not arrive intact.' }
Expand-Archive 'C:\Check\new.zip' 'C:\Check\new' -Force
""".replace("CHECKSUM", checksum), 360))


def players(run, label):
    without = run.state["without"]
    table = measure_players(run, label, ALL_SOUNDS)
    usual = statistics.median(without["store tone.mp3"])
    for name, times in table.items():
        median = statistics.median(times)
        if name == "store around.opus" and median < 0 and run.system == "win10":
            print("  Movies & TV of Windows 10 does not play surround sound in Opus")
            continue
        most = usual + 900 if name.startswith("store") else statistics.median(without[name]) + 400
        run.check(0 < median < most, f"{name} is heard after {median:.0f} ms, "
                                     f"without LibreCodec {statistics.median(without[name]):.0f}")


def wic_pictures(run):
    """Ask Windows for the decoder, independently of Explorer's cache and whatever app a double click opens."""
    output = must(run.machine.run("user", r"""
$tool = 'C:\Program Files\LibreCodecs\lcctl.exe'
$rows = foreach ($path in 'media\picture.nef', 'media\picture-phone.dng', 'real\z-canon-10d.crw', 'real\z-nikon-d70.nef') {
    $lines = & $tool probe "C:\Check\$path"
    $code = $LASTEXITCODE
    [pscustomobject]@{ File = [IO.Path]::GetFileName($path); Exit = $code; Result = ($lines -join ' ').Trim() }
}
$json = 'C:\Check\user\wic.json'
[IO.File]::WriteAllText($json, (ConvertTo-Json @($rows) -Compress), (New-Object Text.UTF8Encoding $false))
Send-Result $json 'wic.json'
$rows | Format-Table -AutoSize | Out-String -Width 240
$provider = Get-AppxPackage Microsoft.RawImageExtension
if ($provider) { "STORE AFTER $($provider.Version)" } else { 'NO RAW PACKAGE' }
""", 240))
    print(output)
    rows = json.loads((run.results / "wic.json").read_text("utf-8-sig"))
    run.check(len(rows) == 4 and len({row["File"] for row in rows}) == 4, "four independent WIC probes")
    same_store = ("STORE AFTER " in output) == run.state["raw_store"]
    run.check(same_store and (run.state["raw_store"] or "NO RAW PACKAGE" in output),
              "the RAW extension state is unchanged between the baseline and the WIC probes")
    if not run.state["raw_store"]:
        decoded = {row["File"] for row in rows if row["Exit"] == 0 and "decoded in " in row["Result"]}
        run.check({"z-canon-10d.crw", "z-nikon-d70.nef"} <= decoded, "WIC decodes both camera originals")


def thumbnails(run, label, expected):
    """Every file alone, through Explorer, as programs ask for it."""
    output = must(run.machine.run("user", LOOK + r"""
. C:\Check\explorer.ps1
$begin = Get-Date
$pictures = "C:\Check\user\pictures-LABEL"
$results = foreach ($set in 'own', 'real') {
    $files = if ($set -eq 'real') { Get-ChildItem C:\Check\real -File } else {
        @(Get-ChildItem C:\Check\media\previews -File) + @(Get-ChildItem C:\Check\media -File -Filter 'picture*') }
    $place = "C:\Users\$env:USERNAME\Pictures\LABEL-$set"
    New-Copy $files.FullName $place
    New-Item "$pictures\$set" -ItemType Directory -Force | Out-Null
    foreach ($file in Get-ChildItem $place -File) {
        $watch = [Diagnostics.Stopwatch]::StartNew()
        $status = [Look]::Thumbnail($file.FullName, 256, 8, "$pictures\$set\$($file.Name).png")
        [pscustomobject]@{ Set = $set; Name = $file.Name; Status = '0x{0:X8}' -f $status; Milliseconds = [int]$watch.ElapsedMilliseconds }
    }
}
$json = 'C:\Check\user\thumbnails.json'
[IO.File]::WriteAllText($json, (ConvertTo-Json @($results) -Compress), (New-Object Text.UTF8Encoding $false))
Send-Result $json 'thumbnails-LABEL.json'
Compress-Archive "$pictures\*" "$pictures.zip" -Force
Send-Result "$pictures.zip" 'thumbnails-LABEL.zip'
"CRASHES $(@(Get-Crashes $begin).Count)"
Get-Crashes $begin
""".replace("LABEL", label), 1500))
    table = json.loads((run.results / f"thumbnails-{label}.json").read_text("utf-8-sig"))
    shown = [entry for entry in table if entry["Status"] == "0x00000000"]
    print(f"  {len(shown)} of {len(table)} files; {checks.summary([entry['Milliseconds'] for entry in shown])}")
    missing = sorted(entry["Name"] for entry in table if entry["Status"] != "0x00000000")
    real = [entry["Name"] for entry in table if entry["Set"] == "real"]
    run.check(sorted(real) == sorted(run.report["files"]) and len(table) - len(real) >= 98,
              f"read the {len(real)} downloaded and {len(table) - len(real)} own files")
    if expected is not None:
        failures = {entry["Name"]: entry["Status"] for entry in table if entry["Status"] != "0x00000000"}
        originals = {"z-canon-10d.crw", "z-nikon-d70.nef"}
        unchanged = checks.raw_refusals(run.state["raw_store"], run.state["raw_before"], failures)
        if run.state["raw_store"] and run.case == "a":
            # This is a non-regression comparison, not a claim of support. Case B requires actual thumbnails.
            previous = run.state["raw_before"]
            unchanged |= {name for name in originals if previous.get(name) == failures.get(name) == "0x80070490"}
            run.check(originals <= {item["Name"] for item in shown} | unchanged,
                      "no loss on real CRW and NEF with the Store provider")
        else:
            run.check(originals <= {item["Name"] for item in shown}, "a real Canon CRW and Nikon NEF are shown")
        if unchanged:
            print("Store RAW extension: no thumbnail either before or after installation", sorted(unchanged))
        run.check(set(missing) <= expected | unchanged, f"only without a thumbnail: {missing}")
    else:
        print("  without a thumbnail:", missing)
    run.check("CRASHES 0" in output, "no program has crashed " + output.split("CRASHES")[1][:400].strip())
    return {entry["Name"] for entry in shown}


def explorer(run, label, passes=10):
    """A folder with 100 files in Explorer itself, new to it and known to it in turns, page by page."""
    must(run.machine.run("user", LOOK + r"""
. C:\Check\explorer.ps1
$begin = Get-Date
$own = @(Get-ChildItem C:\Check\media\previews -File | Where-Object Name -ne 'other.xml')
$files = @($own.FullName) + @(Get-ChildItem C:\Check\real -File | Select-Object -First (100 - $own.Count) | ForEach-Object FullName)
$base = "C:\Users\$env:USERNAME\Pictures"
New-Copy $files "$base\LABEL-single"
$expected = Get-Expected "$base\LABEL-single"
$passes = foreach ($pass in 1..PASSES) {
    $place = "$base\LABEL-$([int][math]::Ceiling($pass / 2))"
    if ($pass % 2) { New-Copy $files $place }
    $result = Measure-Pages $place $expected
    $processes = @(Get-ShellProcesses)
    Close-Folders
    $provider = $processes | Where-Object { $_.Name -eq 'dllhost.exe' -and $_.Ours } | Select-Object -First 1
    $shell = $processes | Where-Object Name -eq 'explorer.exe' | Sort-Object Handles | Select-Object -Last 1
    [pscustomobject]@{ Pass = $pass; New = [bool]($pass % 2); Opened = $result.Opened; Total = $result.Total; Pages = @($result.Pages.Time)
        Missing = @($result.Pages.Missing | Where-Object { $_ }); Hung = $result.Hung; Answer = $result.Answer
        ProviderId = $provider.Id; ProviderHandles = $provider.Handles; ProviderMiB = $provider.PrivateMiB
        ShellId = $shell.Id; ShellHandles = $shell.Handles; ShellMiB = $shell.PrivateMiB }
}
$json = 'C:\Check\user\explorer.json'
$text = ConvertTo-Json ([pscustomobject]@{ Expected = $expected.Count; Passes = @($passes); Crashes = @(Get-Crashes $begin) }) -Depth 5 -Compress
[IO.File]::WriteAllText($json, $text, (New-Object Text.UTF8Encoding $false))
Send-Result $json 'explorer-LABEL.json'
""".replace("LABEL", label).replace("PASSES", str(passes)), 1700))
    data = json.loads((run.results / f"explorer-{label}.json").read_text("utf-8-sig"))
    new_pages = [value for entry in data["Passes"] if entry["New"] for value in entry["Pages"]]
    known_pages = [value for entry in data["Passes"] if not entry["New"] for value in entry["Pages"]]
    for entry in data["Passes"]:
        print(f"  pass {entry['Pass']:2} {'new  ' if entry['New'] else 'known'} window {entry['Opened']} ms, all {entry['Total'] / 1000:.1f} s, "
              f"slowest page {max(entry['Pages'])} ms, answers within {entry['Answer']} ms; provider {entry['ProviderId']} {entry['ProviderMiB']} MiB "
              f"{entry['ProviderHandles']} handles; Explorer {entry['ShellId']} {entry['ShellMiB']} MiB {entry['ShellHandles']} handles")
    print("  eight new files:", checks.summary(new_pages), "| known ones:", checks.summary(known_pages))
    missing = sorted({name for entry in data["Passes"] for name in entry["Missing"]})
    run.check(len(data["Passes"]) == passes and all(len(entry["Pages"]) == 13 for entry in data["Passes"]),
              f"visit 100 files in 13 groups, {passes} passes")
    if label == "clean":
        run.check(data["Expected"] == 100, f"all 100 files have a thumbnail alone, got {data['Expected']}")
    run.check(not missing, f"all {data['Expected']} expected thumbnails come in every pass {missing}")
    run.check(not data["Crashes"] and not any(entry["Hung"] for entry in data["Passes"]), f"Explorer never stands still or ends {data['Crashes'][:2]}")
    providers = [entry for entry in data["Passes"] if entry["ProviderHandles"]]
    if len(providers) > 2 and providers[1]["ProviderId"] == providers[-1]["ProviderId"]:
        run.check(providers[-1]["ProviderHandles"] - providers[1]["ProviderHandles"] < 40 and
                  providers[-1]["ProviderMiB"] - providers[1]["ProviderMiB"] < 40,
                  "less than 40 additional handles and 40 MiB after the first two passes")


DOUBLE_CLICKS = {
    "media\\hevc-main.mp4": 7, "media\\movie-flv.flv": 9, "media\\dts-51.dts": 8, "media\\picture.heic": 10, "media\\picture-phone.dng": 9,
    "media\\picture.nef": 9, "media\\picture.jxl": 8, "media\\picture.psd": 8, "media\\picture-half-blocks.dds": 8, "media\\picture.kra": 8,
    "media\\previews\\samples.xlsx": 12, "media\\previews\\board.kicad_pcb": 12, "media\\previews\\notes.md": 6,
    "real\\z-canon-10d.crw": 10, "real\\z-nikon-d70.nef": 10,
}


def double_click(run, label):
    """Opens files as a double click does. What comes to the front is in the pictures of the screen."""
    machine = run.machine
    observations = []
    for index, (path, seconds) in enumerate(DOUBLE_CLICKS.items()):
        file = path.rsplit("\\", 1)[1]
        # OpenWith can block ShellExecute until the dialog is dismissed. Keep an image of that dialog rather than
        # waiting for a timeout and capturing the next window. Dismiss a Start menu left open by a Store app.
        activation = machine.begin("user", fr"""
Add-Type -AssemblyName System.Windows.Forms
[System.Windows.Forms.SendKeys]::SendWait('{{ESC}}')
Start-Sleep -Milliseconds 250
$known = @(Get-Process | ForEach-Object Id)
$known -join ',' | Set-Content C:\Check\user\known.txt
Start-Process 'C:\Check\{path}'
Start-Sleep {seconds}
$others = Get-Process | Where-Object {{ $_.Id -notin $known -and $_.ProcessName -notmatch '^(cmd|conhost|powershell|RuntimeBroker|svchost|backgroundTaskHost|WmiPrvSE|Search.*|sppsvc|MoUso.*|Usoc.*|wermgr|consent|OpenConsole|WindowsTerminal)$' }} | ForEach-Object ProcessName | Sort-Object -Unique
$others -join ', '
""", timeout=75)
        returned = activation.finished.wait(seconds + 8)
        machine.photograph(f"double-click-{label}/{index:02}-{file}")
        if not returned:
            print(f"  {file} still in ShellExecute, closing any open dialog after the photograph")
            machine.press("esc")
            returned = activation.finished.wait(60)
        code = activation.code if returned else None
        output = activation.output.decode("utf-8", "replace")
        print(f"  {file:26} {output.strip()[-200:]}")
        observations.append({"file": file, "exit": code, "output": output.strip()[-600:]})
        machine.run("user", r"""
$known = (Get-Content C:\Check\user\known.txt) -split ','
Get-Process | Where-Object { "$($_.Id)" -notin $known -and $_.ProcessName -match '^(OpenWith|Video\.UI|Music\.UI|Microsoft\.(Photos|Media\.Player|Lightbox)|PhotosApp|wmplayer|krita|EXCEL|soffice.*|pcbnew|kicad|paintdotnet|Clipchamp|msedge|notepad|Notepad|dllhost|ApplicationFrameHost)$' } | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep 1
""", 60)


    (run.results / f"double-click-{label}.json").write_text(json.dumps(observations, indent=2))
    run.check(all(entry["exit"] not in (None, 124) for entry in observations), "all double-click observations returned")


# --- The steps

CLEAN = {"other.xml", "picture-half.pfm"}  # no invoice, and a name that stands for fonts


@step("a")
def old_version(run):
    install_by_user(run, "old", OLD)
    checks.snapshot(run.machine, "1-old")
    fuji.inspect(run, "old")
    import tones
    tones.stable(run)
    measure_players(run, "old", ["tone.mp3", "film.mp4", "hevc.mkv", "remux.m2ts"])


@step("a")
def update(run):
    update_by_windows(run)
    checks.snapshot(run.machine, "2-new")
    look_back(run, "0-before", "2-new")
    names_in_lists(run)


@step("b")
def new_version(run):
    install_by_user(run, "new", NEW)
    checks.snapshot(run.machine, "2-new")
    look_back(run, "0-before", "2-new")
    names_in_lists(run)


@step("ab")
def files_alone(run):
    thumbnails(run, "clean", CLEAN)
    wic_pictures(run)
    fuji.inspect(run, "new")


@step("ab")
def folders(run):
    explorer(run, "clean")


@step("ab")
def sounds(run):
    players(run, "with")


# Only on a separate Windows 11 A control. Never replace the first series or its reference.
def repeat_sounds(run):
    players(run, "repeat")


def after_removal(run):
    if not run.steps[-2]["passed"] or run.steps[-2]["name"] != "removal":
        raise ValueError("Unverified removal: not a native control")
    table = measure_players(run, "removed", ALL_SOUNDS)
    run.check(statistics.median(table["store tone.mp3"]) > 0, "native MP3 is audible after removal")


# Secondary experiment only. Identical files in identical order, first in the updated guest,
# then after verified removal. Never replace a failed original duration by a witness result.
CLOCK_FILES = ["tone.mp3", "tone.flac", "film.mp4", "prores.mov", "tone.dts"]


def clock_candidate(run):
    if not any(step["name"] == "update" and step["passed"] for step in run.steps):
        raise ValueError("Unverified update: not a candidate control")
    for phase in ("quiet", "load", "recovery"):
        measure_players(run, "candidate-" + phase, CLOCK_FILES)


def clock_native(run):
    if not run.steps[-2]["passed"] or run.steps[-2]["name"] != "removal":
        raise ValueError("Unverified removal: not a native control")
    for phase in ("quiet", "load", "recovery"):
        measure_players(run, "native-" + phase, CLOCK_FILES)


@step("a")
def opus(run):
    import tones
    tones.candidate(run)


@step("ab")
def clicks(run):
    double_click(run, "clean")


@step("a")
def removal(run):
    remove(run)
    checks.snapshot(run.machine, "3-removed")
    look_back(run, "0-before", "3-removed", removed=True)
    explorer(run, "without", 4)


# FreeCAD checks for a running FreeCAD.exe by image name. The installer must not have that name.
PROGRAMS = json.loads('''{
 "office.exe": ["https://officecdn.microsoft.com/pr/wsus/setup.exe", null, "/configure C:\\\\Check\\\\programs\\\\office.xml"],
 "libreoffice.msi": ["https://download.documentfoundation.org/libreoffice/stable/26.8.4/win/x86_64/LibreOffice_26.8.4_Win_x86-64.msi",
  "EE44CBDB322E78EB730CCC4F6A3363443F71918B8AC7970DD3297A44DA4588DB", "/qn /norestart ALLUSERS=1"],
 "kicad.exe": ["https://github.com/KiCad/kicad-source-mirror/releases/download/9.0.8/kicad-9.0.8-x86_64.exe",
  "F853F81DD6A90C769C521A35C438C5657FE39AAEBE9967C8A74E743540920EB5", "/S /allusers"],
 "blender.msi": ["https://download.blender.org/release/Blender5.3/blender-5.3.1-windows-x64.msi",
  "7FEE8F729B655C758097C70800D0E9C582F7308B6C619647D1CF0BFBE423E8B0", "/qn /norestart ALLUSERS=1"],
 "krita.exe": ["https://download.kde.org/stable/krita/5.3.5/krita-x64-5.3.5-setup.exe",
  "C21930C3D409519A873D3DE9793068DF954C21A4209C3AC42EF7732F82BEAF27", "/S"],
 "powertoys.exe": ["https://github.com/microsoft/PowerToys/releases/download/v0.103.3622/PowerToysSetup-0.103.3622.0-x64.exe",
  "85FD478A7BFE3AA88106881A099EB59895242035DCBA013C0167475CF556B8F7", "/quiet /norestart"],
 "sketchup.exe": ["https://download.sketchup.com/SketchUp-2027-0-300-211.exe",
  "B118C34E0B37DA76595C73DFCB85E1B0A153CCBE281C6E303CC7FEE975B7DABB", "/silent"],
 "freecad-installer.exe": ["https://github.com/FreeCAD/FreeCAD/releases/download/1.1.4/FreeCAD_1.1.4-Windows-x86_64-py311-installer.exe",
  "845F7101D33FAF257A82A0CADC5F4F3804441F46EE493EB32B92FCF9C7147A24", "/S /AllUsers"],
 "xnshell.exe": ["https://download.xnview.com/old_versions/XnShellEx/XnShellEx64-4.2.5.exe",
  "BC25141333A9E468612FB6091D8CF807D890743CF3CE22F77AB600ECD01511CA", "/VERYSILENT /NORESTART /SUPPRESSMSGBOXES"],
 "sagethumbs.exe": ["https://sourceforge.net/projects/sagethumbs/files/sagethumbs_2.0.0.23_setup.exe/download",
  "705D743E28B487E34A4A7245A0DBC303A10E45BA0FD9E4DA4101C8CDF506839A", "/S"],
 "paintdotnet.zip": ["https://github.com/paintdotnet/release/releases/download/v5.2.1/paint.net.5.2.1.winmsi.x64.zip",
  "7669A5579DA47DC9DD3094AFFE9E92E3C923A92018A5D231A0BD1BC8A5FF1D53", "/qn /norestart"]
}''')
OFFICE = """<Configuration>
  <Add OfficeClientEdition="64" Channel="Current">
    <Product ID="O365ProPlusRetail"><Language ID="en-us" /><ExcludeApp ID="Groove" /><ExcludeApp ID="Lync" /><ExcludeApp ID="OneDrive" /><ExcludeApp ID="Teams" /></Product>
    <Product ID="VisioProRetail"><Language ID="en-us" /></Product>
    <Product ID="ProjectProRetail"><Language ID="en-us" /></Product>
  </Add>
  <Display Level="None" AcceptEULA="TRUE" />
  <Property Name="AUTOACTIVATE" Value="0" />
  <Updates Enabled="FALSE" />
</Configuration>
"""


@step("ab")
def other_programs(run):
    """Office, and programs for construction, circuits, models, paintings and raw photos, from their makers. The
    checksums are those of the WinGet catalogue."""
    folder = run.share / "programs"
    folder.mkdir(exist_ok=True)
    (folder / "office.xml").write_text(OFFICE)
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        problems = dict(zip(PROGRAMS, pool.map(lambda item: fetch(item[1][0], folder / item[0], item[1][1]), PROGRAMS.items())))
    print({name: problem for name, problem in problems.items() if problem} or "all installers downloaded")
    table = "\n".join(f"'{name}' = '{arguments}'" for name, (_, _, arguments) in PROGRAMS.items() if not problems[name])
    installations = must(run.machine.run("admin", r"""
Get-Shared 'programs/office.xml' 'C:\Check\programs\office.xml'
$programs = [ordered]@{
TABLE
}
foreach ($file in $programs.Keys) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    try {
        $target = "C:\Check\programs\$file"
        Get-Shared "programs/$file" $target
        if ($file -eq 'office.exe') {
            $signature = Get-AuthenticodeSignature $target
            if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'CN=Microsoft Corporation') {
                throw 'The Office deployment tool is not signed by Microsoft.'
            }
        }
        if ($file -like '*.zip') {
            Expand-Archive $target "$target.files" -Force
            $target = (Get-ChildItem "$target.files" -Recurse -Filter *.msi | Select-Object -First 1).FullName
        }
        $process = if ($target -like '*.msi') { Start-Process msiexec.exe "/i `"$target`" $($programs[$file])" -PassThru } else { Start-Process $target $programs[$file] -PassThru }
        $process.Handle | Out-Null
        if ($process.WaitForExit(600000)) { "  $file ended with $($process.ExitCode) after $([int]$watch.Elapsed.TotalSeconds) s" }
        else { "  $file does not end"; taskkill.exe /f /t /pid $process.Id | Out-Null }
    } catch { "  $file $_" }
}
'Installed:'
Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*', 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*' -ErrorAction Ignore |
    Where-Object { $_.DisplayName -and $_.DisplayName -notmatch 'Visual C\+\+|Runtime|Extensibility|WebView' } | Sort-Object DisplayName -Unique | ForEach-Object { "  $($_.DisplayName) $($_.DisplayVersion)" }
""".replace("TABLE", table), 5400))
    print(installations)
    (run.results / "programs.txt").write_text(installations, encoding="utf-8")
    present = installations.split("Installed:")[-1]
    for name in ("Microsoft 365 Apps", "LibreOffice", "KiCad", "Krita", "SageThumbs"):
        run.check(name in present, f"{name} is installed")
    run.check(any(name in present for name in ("FreeCAD", "SketchUp", "Blender")), "a program for models is installed")
    # Some enter themselves when they are started for the first time.
    print(run.machine.run("user", r"""
foreach ($program in 'C:\Program Files\PowerToys\PowerToys.exe', 'C:\Program Files\Microsoft Office\root\Office16\WINWORD.EXE') {
    if (Test-Path $program) { Start-Process $program }
}
Start-Sleep 45
Get-Process WINWORD, PowerToys.Settings -ErrorAction Ignore | Stop-Process -Force
""", 200)[1])


@step("a")
def other_thumbnails(run):
    thumbnails(run, "alone", None)


@step("a")
def clean_beside_programs(run):
    """Measure the candidate before putting 0.15.0 on top of preferences set by third-party programs."""
    machine = run.machine
    checks.snapshot(machine, "4-apps")
    must(machine.run("admin", "& 'C:\\Check\\new\\lcctl.exe' install --all-users | Out-Null"))
    must(machine.run("user", "& 'C:\\Program Files\\LibreCodecs\\lcctl.exe' install | Out-Null"))
    installed(run, "new", NEW)
    checks.snapshot(machine, "4-fresh")
    look_back(run, "4-apps", "4-fresh")
    remove(run)
    checks.snapshot(machine, "4-removed")
    look_back(run, "4-apps", "4-removed", removed=True)


@step("a")
def beside_programs(run):
    machine = run.machine
    checks.snapshot(machine, "5-programs")
    must(machine.run("admin", "& 'C:\\Check\\old\\lcctl.exe' install --all-users | Out-Null"))
    must(machine.run("user", "& 'C:\\Program Files\\LibreCodecs\\lcctl.exe' install | Out-Null"))
    checks.snapshot(machine, "5-legacy")
    update_by_windows(run)
    checks.snapshot(machine, "6-beside")
    look_back(run, "5-programs", "6-beside")
    names_in_lists(run)


@step("a")
def files_beside_programs(run):
    thumbnails(run, "programs", None)
    explorer(run, "programs", 4)
    double_click(run, "programs")


@step("a")
def removal_beside_programs(run):
    remove(run)
    checks.snapshot(run.machine, "7-removed")
    look_back(run, "5-programs", "7-removed", removed=True)


@step("b")
def programs_on_top(run):
    """The programs have come after LibreCodec. What they take, they keep, also after the next update."""
    machine = run.machine
    checks.snapshot(machine, "5-on-top")
    must(machine.run("admin", r"""
$action = New-ScheduledTaskAction -Execute 'C:\Check\new\lcctl.exe' -Argument 'install --all-users'
Register-ScheduledTask 'Check again' -Action $action -User 'SYSTEM' -RunLevel Highest -Force | Out-Null
Set-ItemProperty 'HKCU:\Software\LibreCodecs' -Name 'Approved' -Value '0.15.9'
Start-ScheduledTask 'Check again'
Start-Sleep 5
while ((Get-ScheduledTask 'Check again').State -eq 'Running') { Start-Sleep 1 }
Unregister-ScheduledTask 'Check again' -Confirm:$false
$limit = (Get-Date).AddMinutes(2)
while ((Get-ItemProperty 'HKCU:\Software\LibreCodecs').Approved -ne '0.16.0' -and (Get-Date) -lt $limit) { Start-Sleep 1 }
"""))
    installed(run, "new", NEW)
    checks.snapshot(machine, "6-again")
    look_back(run, "5-on-top", "6-again", over_our_offer=True)
    names_in_lists(run)


@step("b")
def removal_with_programs_on_top(run):
    machine = run.machine
    remove(run)
    checks.snapshot(machine, "7-removed")
    for bits in (64, 32):
        for line in checks.wrong_programs(run.results, "5-on-top", "7-removed", bits, installed_after="2-new", clean="0-before"):
            run.check(False, f"{bits} bits, after removing LibreCodec: {line}")
        for line in checks.wrong_thumbnails(run.results, "5-on-top", "7-removed", bits,
                                            installed_after="2-new", clean="0-before"):
            run.check(False, f"{bits} bits, after the removal: {line}")
        left = [extension for extension, entry in checks.read_associations(run.results, "7-removed", bits).items()
                if entry["Kind"] == checks.VIEWER or (entry["Thumbnails"] or "").upper() == checks.OURS]
        run.check(not left, f"{bits} bits: no type belongs to LibreCodec any more {left[:5]}")
    lines, _ = checks.compare_registry(run.results, "0-before", "7-removed")
    left = [line for line in lines if checks.is_ours(line) and "\\Explorer\\FileExts\\" not in line]
    saved = set(checks.saved_by_sagethumbs(run.results, "5-on-top", "7-removed"))
    if saved:
        (run.results / "references-by-sagethumbs.txt").write_text("\n".join(sorted(saved)), "utf-8")
        print(f"SageThumbs keeps {len(saved) // 2} backup and offer pairs that it wrote before the removal")
    remaining = [line for line in left if line not in saved]
    run.check(not remaining, f"no registration of our own left {remaining[:4]}")


@step("a")
def nobody_signed_in(run):
    """The computer is switched on, and the update that was missed begins before anybody signs in."""
    machine = run.machine
    must(machine.run("admin", r"""
& 'C:\Check\old\lcctl.exe' install --all-users | Out-Null
if ($LASTEXITCODE) { throw 'The installation has failed.' }
"""))
    must(machine.run("user", "& 'C:\\Program Files\\LibreCodecs\\lcctl.exe' install | Out-Null"))
    print(must(machine.run("admin", r"""
New-Item 'C:\Check\boot' -ItemType Directory -Force | Out-Null
Copy-Item 'C:\Check\new.zip' 'C:\Check\boot\HEVC-HEIC-and-More-LibreCodec-0.16.0.zip' -Force
Get-Shared 'release/SHA256SUMS.txt' 'C:\Check\boot\SHA256SUMS.txt'
Set-Content 'C:\Check\boot\server.ps1' @'
$listener = New-Object Net.HttpListener
$listener.Prefixes.Add('http://localhost:8917/')
$listener.Start()
while ($true) {
    $context = $listener.GetContext()
    $path = $context.Request.Url.AbsolutePath
    Add-Content 'C:\Check\boot\server.log' "$(Get-Date -Format o) $path"
    $response = $context.Response
    $file = Join-Path 'C:\Check\boot' ($path -split '/')[-1]
    if ($path -eq '/releases/latest') {
        $response.Redirect('http://localhost:8917/releases/tag/v0.16.0')
    } elseif ($path -eq '/releases/tag/v0.16.0') {
        $response.ContentLength64 = 0
    } elseif ($path -like '/releases/download/v0.16.0/*' -and (Test-Path $file)) {
        $content = [IO.File]::ReadAllBytes($file)
        $response.ContentLength64 = $content.Length
        if ($context.Request.HttpMethod -ne 'HEAD') { $response.OutputStream.Write($content, 0, $content.Length) }
    } else {
        $response.StatusCode = 404
    }
    $response.Close()
}
'@
$start = New-ScheduledTaskTrigger -AtStartup
$run = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument '-NoProfile -ExecutionPolicy Bypass -File C:\Check\boot\server.ps1'
Register-ScheduledTask 'Check server' -Action $run -Trigger $start -User 'SYSTEM' -RunLevel Highest -Force | Out-Null
$later = New-ScheduledTaskTrigger -AtStartup
$later.Delay = 'PT25S'
$update = New-ScheduledTaskAction -Execute 'C:\Program Files\LibreCodecs\lcctl.exe' -Argument 'update --scheduled --from http://localhost:8917/releases/latest'
Set-ScheduledTask -TaskPath '\LibreCodecs\' -TaskName 'Update' -Action $update -Trigger $later | Out-Null
reg.exe add 'HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon' /v AutoAdminLogon /t REG_SZ /d 0 /f
""")))
    previous = max(since for _, since in machine.seen.values())
    machine.begin("admin", "shutdown.exe /r /t 5 /f")
    time.sleep(150)
    machine.photograph(f"{run.name}/nobody")
    signed_in_early = any(since > previous + 1 for _, since in machine.seen.values())
    machine.press("spc")
    time.sleep(5)
    machine.write("virtual")
    time.sleep(0.5)
    machine.press("ret")
    if not machine.wait_for_agents(240, previous + 1):
        machine.photograph(f"{run.name}/sign-in")
        machine.press("ret")
        time.sleep(3)
        machine.write("virtual")
        machine.press("ret")
        if not machine.wait_for_agents(240, previous + 1):
            raise RuntimeError("the test account could not sign back in after the reboot")
    time.sleep(75)  # the user setup begins 30 seconds after somebody has signed in
    output = must(machine.run("admin", r"""
reg.exe add 'HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon' /v AutoAdminLogon /t REG_SZ /d 1 /f | Out-Null
Unregister-ScheduledTask 'Check server' -Confirm:$false
Get-Content 'C:\Check\boot\server.log' | Select-Object -Last 6
$logon = (Get-Process explorer | Sort-Object StartTime | Select-Object -First 1).StartTime
$file = (Get-Item 'C:\Program Files\LibreCodecs\lcctl.exe').LastWriteTime
"Program from $($file.ToString('HH:mm:ss')), desktop since $($logon.ToString('HH:mm:ss'))"
"RESULT $((Get-ItemProperty 'HKLM:\SOFTWARE\LibreCodecs').Version) $((Get-ItemProperty 'HKCU:\Software\LibreCodecs' -ErrorAction Ignore).Approved) $($file -lt $logon)"
"""))
    print(output.strip())
    run.check(not signed_in_early and f"RESULT {NEW} {NEW} True" in output,
              "updated before anybody had signed in, and set up afterwards")
    installed(run, "new", NEW)
    machine.press("esc")
    checks.snapshot(machine, "8-nobody")
    look_back(run, "7-removed", "8-nobody")
    names_in_lists(run)
    remove(run)
    checks.snapshot(machine, "9-removed")
    look_back(run, "7-removed", "9-removed", removed=True)
