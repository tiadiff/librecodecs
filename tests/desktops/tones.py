"""Generated Opus controls. Use only with the disposable desktop, never with host audio."""

from array import array
import hashlib
import json
import math
import shutil
import struct
import subprocess

from checks import must

FREQUENCIES = (220, 330, 440, 60, 550, 660)  # FL, FR, FC, LFE, BL, BR
FILES = ("tone.mp3", "stereo.opus", "around.opus", "six.wav", "six.opus", "six.ogg", "six.mka", "six.mkv")


def generate(folder, results):
    """The old around.opus has a mono sine in the centre. Keep it as a separate control."""
    def encode(name, *args):
        subprocess.run(["ffmpeg", "-v", "error", "-y", *args, str(folder / name)], check=True)

    filters = "|".join(f"0.12*sin(2*PI*{hz}*t)" for hz in FREQUENCIES)
    encode("six.wav", "-f", "lavfi", "-i", f"aevalsrc={filters}:c=5.1:s=48000:d=25", "-c:a", "pcm_s16le")
    encode("six.opus", "-i", str(folder / "six.wav"), "-c:a", "libopus", "-mapping_family", "1", "-b:a", "256k")
    encode("stereo.opus", "-i", str(folder / "tone.wav"), "-ac", "2", "-c:a", "libopus")
    shutil.copyfile(folder / "six.opus", folder / "six.ogg")
    encode("six.mka", "-i", str(folder / "six.opus"), "-c:a", "copy")
    encode("six.mkv", "-i", str(folder / "film.mp4"), "-i", str(folder / "six.opus"),
           "-map", "0:v:0", "-map", "1:a:0", "-c", "copy")
    identities = {}
    for name in FILES:
        path = str(folder / name)
        output = subprocess.check_output(["ffprobe", "-v", "error", "-select_streams", "a:0", "-of", "json",
                                          "-show_entries", "stream=codec_name,channels,channel_layout,sample_rate", path])
        track = json.loads(output)["streams"][0]
        track["content"] = hashlib.sha256((folder / name).read_bytes()).hexdigest()
        packets = subprocess.check_output(["ffmpeg", "-v", "error", "-i", path, "-map", "0:a:0", "-c:a", "copy",
                                           "-f", "hash", "-hash", "sha256", "-"])
        track["packets"] = packets.decode().strip()
        identities[name] = track
    if len({identities[n]["packets"] for n in FILES if n.startswith("six.") and n!="six.wav"}) != 1:
        raise ValueError("The remux changed the compressed audio payload")
    if identities["six.opus"]["content"] != identities["six.ogg"]["content"]:
        raise ValueError("The renamed sample changed")
    (results / "samples.json").write_text(json.dumps(identities, indent=2), "utf-8")


def amplitude(samples, frequency, rate):
    """Goertzel on 100 ms of PCM. Each test tone spans a whole number of periods."""
    coefficient = 2 * math.cos(2 * math.pi * frequency / rate)
    last = previous = 0.0
    for sample in samples:
        previous, last = last, sample + coefficient * last - previous
    power = max(0.0, last * last + previous * previous - coefficient * previous * last)
    return 2 * math.sqrt(power) / (32768 * len(samples))


def analyze(data, rate):
    """Look for the generated tones, not just a notification or a click. The endpoint is stereo."""
    if rate not in (44100, 48000):
        raise ValueError("Unexpected sample rate")
    step = 4 * (rate // 10)
    stats = {hz: {"peak": 0.0, "windows": 0, "run": 0} for hz in FREQUENCIES}
    consecutive = dict.fromkeys(FREQUENCIES, 0)
    for start in range(0, len(data)-step+1, step):
        raw = array("h", data[start:start+step])
        levels = dict.fromkeys(FREQUENCIES, 0.0)
        for channel in (raw[0::2], raw[1::2]):
            energy = sum(x*x for x in channel) / (32768**2 * len(channel))
            if energy < 0.000001:
                continue
            for hz in FREQUENCIES:
                level = amplitude(channel, hz, rate)
                if level**2 >= 0.04 * energy:
                    levels[hz] = max(level, levels[hz])
        for hz, level in levels.items():
            present = level >= 0.002
            consecutive[hz] = consecutive[hz]+1 if present else 0
            stats[hz]["peak"] = max(stats[hz]["peak"], round(level, 5))
            stats[hz]["windows"] += int(present)
            stats[hz]["run"] = max(stats[hz]["run"], consecutive[hz])
    return {"frames": len(data)//4, "rate": rate, "stats": stats,
            "tones": [hz for hz in FREQUENCIES if stats[hz]["run"] >= 4]}


def endpoint(path, begin):
    """Read the VM's own WAV output while QEMU is running. The final RIFF size has not been written yet."""
    if not path.is_file() or path.stat().st_size < 44:
        return {"frames": 0, "tones": [], "reason": "no WAV output"}
    with path.open("rb") as stream:
        header = stream.read(44)
        encoding, channels, rate, _, width, bits = struct.unpack_from("<HHIIHH", header, 20)
        if header[36:40]!=b"data" or (encoding, channels, width, bits)!=(1, 2, 4, 16):
            raise ValueError("Unexpected virtual audio format")
        # Bound the read and exclude any earlier play. Keep amplitudes and counts, never publish the recording.
        stream.seek(max(44, begin, path.stat().st_size - 4 * rate * 8))
        return analyze(stream.read(4 * rate * 8), rate)


def probe(run, phase):
    # Request uncompressed samples from the system reader through the candidate probe in both configurations.
    report = must(run.machine.run("user", r"""
$rows = foreach ($name in 'FILES' -split ',') {
    $file = "C:\Check\sounds\$name"
    $p = New-Object Diagnostics.Process
    $p.StartInfo.FileName = 'C:\Check\new\lcctl.exe'
    $p.StartInfo.Arguments = "probe `"$file`" --cpu"
    $p.StartInfo.UseShellExecute = $false
    $p.StartInfo.CreateNoWindow = $true
    $p.StartInfo.RedirectStandardOutput = $true
    $p.StartInfo.RedirectStandardError = $true
    $null = $p.Start()
    if (-not $p.WaitForExit(45000)) { $p.Kill(); throw "Timeout: $name" }
    $lines = ($p.StandardOutput.ReadToEnd() + $p.StandardError.ReadToEnd()).Trim()
    [pscustomobject]@{ Name=$name; Content=(Get-FileHash $file).Hash; Exit=$p.ExitCode; Result=$lines }
    $p.Dispose()
}
$rows | ConvertTo-Json -Compress
""".replace("FILES", ",".join(FILES)), 420))
    rows = json.loads(report)
    (run.results / f"probe-{phase}.json").write_text(json.dumps(rows, indent=2), "utf-8")
    expected = json.loads((run.results / "samples.json").read_text("utf-8"))
    found = {r["Name"]: r["Content"].lower() for r in rows}
    run.check(found == {k: v["content"] for k, v in expected.items()}, "the VM is reading the original eight files")
    for item in rows:
        print(item["Name"], item["Exit"], item["Result"][:370])
    package = must(run.machine.run("user", "[string](Get-AppxPackage Microsoft.WebMediaExtensions).Version")).strip()
    run.report[f"web-media-{phase}"] = package
    print("Web Media Extensions", package)
    failures = []
    for item in rows:
        name = item["Name"]
        message = item["Result"]
        if name in {"six.mka", "six.mkv", "six.opus", "six.ogg", "around.opus"}:
            run.check("Opus, 48000 Hz, 6 channels" in message, f"{phase} {name}: six channels at 48 kHz")
        if (run.system == "win10" and package == "1.0.20875.0" and name in {"around.opus", "six.opus", "six.ogg"}
                and item["Exit"] == 1 and "no decoder: 0xC00D36B4" in message):
            # This is a failure to play. The assertion below only checks the new diagnostic, not successful playback.
            failures.append(name)
            run.check("OpusHead channel map" in message and "Matroska" in message and "s of sound" not in message,
                      f"{phase} {name}: diagnostic for missing map, no false success (known playback failure)")
        else:
            run.check(item["Exit"] == 0 and "s of sound" in message and "OpusHead channel map" not in message,
                      f"{phase} {name}: decoded audio, no spurious missing-header warning")
    run.report[f"no-decoder-{phase}"] = failures
    if phase == "new":
        run.check(set(failures) <= set(run.report["no-decoder-old"]), "no new Opus decoding failure after upgrading")


def trials(system, phase):
    for name in FILES:
        repeats = 3 if phase == "new" and name in ("six.opus", "six.mka", "six.mkv") else 1
        for repeat in range(repeats):
            yield "store", name, repeat + 1


def compare(run, phase):
    probe(run, phase)
    outputs = []
    endpoint_file = run.machine.wave
    dest = run.results / f"output-{phase}.json"
    stop = r"""
Get-Process wmplayer,Video.UI,Music.UI,Microsoft.Media.Player,setup_wm -ErrorAction Ignore |
    Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 950
'quiet'
"""
    must(run.machine.run("user", stop))
    for app, name, trial in trials(run.system, phase):
        offset = endpoint_file.stat().st_size if endpoint_file.is_file() else 0
        code = r"""
. C:\Check\sound.ps1
$choice = switch ('APPLICATION') {
    'store' { $storePlayer }
    'music' { 'Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic' }
    'classic' { 'wmplayer' }
}
$elapsed = Measure-Start $choice 'C:\Check\sounds\SAMPLE'
Start-Sleep -Milliseconds 2600
"PLAY $elapsed"
""".replace("APPLICATION", app).replace("SAMPLE", name)
        output = must(run.machine.run("user", code, 65))
        elapsed = int(output.split("PLAY ")[-1].strip())
        if trial == 1:
            run.machine.photograph(f"{phase}/{app}-{name}")
        end = endpoint(endpoint_file, offset)
        must(run.machine.run("user", stop, 45))
        observed = {"player": app, "file": name, "trial": trial, "ms": elapsed, **end}
        outputs.append(observed)
        print(app, name, trial, elapsed, end["tones"], flush=True)
        dest.write_text(json.dumps(outputs, indent=1), "utf-8")
    for player in sorted({t["player"] for t in outputs}):
        baseline = next(t for t in outputs if t["player"] == player and t["file"] == "tone.mp3")
        run.check(440 in baseline["tones"], f"{player} calibration: sustained 440 Hz MP3 at virtual output")
    run.check(len(outputs) == len(list(trials(run.system, phase))), "all requested starts recorded")
    silent = []
    for row in outputs:
        name = row["file"]
        if name in run.report[f"no-decoder-{phase}"] and row["ms"] < 0 and not row["tones"]:
            silent.append(name)
            print(f"KNOWN PLAYBACK FAILURE: no sound for {name} in {phase}, Web Media Extensions 1.0.20875.0")
            continue
        # The virtual endpoint is stereo. The low frequency channel is not part of this downmix; test it in C++.
        expected = {220, 330, 440, 550, 660} if name.startswith("six.") else {440}
        run.check(row["ms"] > 0 and expected <= set(row["tones"]),
                  f"{phase} {name} trial {row['trial']}: audio verified at the virtual output")
    run.report[f"silent-{phase}"] = silent
    if phase == "new":
        run.check(set(silent) <= set(run.report["silent-old"]), "no newly silent file during playback")


def stable(run):
    compare(run, "old")


def candidate(run):
    compare(run, "new")
