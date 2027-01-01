"""Real FujiFilm camera sample with a dummy JPEG and a small Exif picture; lab only."""

import hashlib
import json
import statistics
import subprocess

from checks import LOOK, must

URL = "https://raw.githubusercontent.com/exiftool/exiftool/55518f66959d6331402f8b70cd357eb556872eb0/t/images/FujiFilm.raf"
SHA256 = "e12e30bd0cf5f160b82b93f043696c04d1d5f4628f1fdd19abdab9f8328d8bf0"


def prepare(run, fetch):
    problem = fetch(URL, run.share / "camera.raf", SHA256)
    if problem:
        raise ValueError(f"ExifTool sample: {problem}")
    run.check(True, f"verified ExifTool RAF: {SHA256}")


def small(data):
    """Use the same rasterizer and size for the JPEG and the Explorer PNG."""
    command = ["ffmpeg", "-v", "error", "-i", "pipe:0", "-frames:v", "1", "-vf", "scale=80:60:flags=lanczos",
               "-pix_fmt", "rgb24", "-f", "rawvideo", "pipe:1"]
    pixels = subprocess.run(command, input=data, capture_output=True, check=True, timeout=20).stdout
    if len(pixels) != 80 * 60 * 3:
        raise ValueError("Unexpected thumbnail size")
    return pixels


def evaluate(sample, png):
    # Only valid for this exact, pinned file. These are the two Exif tags' offset and length, not a JPEG search.
    if hashlib.sha256(sample).hexdigest() != SHA256:
        raise ValueError("Unknown camera file")
    reference = small(sample[2704:12057])
    pixels = small(png)
    error = statistics.mean(abs(a - b) for a, b in zip(reference, pixels, strict=True))
    spread = statistics.pstdev(pixels)
    return {"mae": round(error, 3), "deviation": round(spread, 3), "photo": error < 10 and spread > 15}


def inspect(run, phase):
    # Fresh path at each phase, no icon substitution, no clearing Explorer's cache.
    report = must(run.machine.run("user", LOOK + r"""
$place = "C:\Users\$env:USERNAME\Pictures\fuji-PHASE"
New-Item $place -ItemType Directory -Force | Out-Null
$raf = "$place\fuji-PHASE.raf"
Get-Shared 'camera.raf' $raf
if ((Get-FileHash $raf).Hash -ne 'SHA256SUM') { throw 'RAF changed in transit' }
$picture = 'C:\Check\user\fuji-PHASE.png'
$provider = [Look]::Association('.raf', 16, $thumbnailInterface)
$status = [Look]::Thumbnail($raf, 256, 8, $picture)
$written = Test-Path $picture
if ($written) { Send-Result $picture 'fuji-PHASE.png' }
[pscustomobject]@{
    Status = '0x{0:X8}' -f $status
    Written = $written
    Provider = $provider
    Dimensions = [Look]::LastSize
    Store = [string](Get-AppxPackage Microsoft.RawImageExtension).Version
} | ConvertTo-Json -Compress
""".replace("PHASE", phase).replace("SHA256SUM", SHA256), 180))
    detail = json.loads(report)
    detail["photo"] = False
    if detail["Written"]:
        path = run.results / f"fuji-{phase}.png"
        detail.update(evaluate((run.share / "camera.raf").read_bytes(), path.read_bytes()))
    (run.results / f"fuji-{phase}.json").write_text(json.dumps(detail, indent=2), encoding="utf-8")
    print(phase, detail)
    run.state[f"fuji-{phase}"] = detail
    if phase == "new":
        before = run.state["fuji-before"]
        if not detail["Store"] or before["photo"]:
            run.check(detail["Status"] == "0x00000000" and detail["photo"],
                      "Explorer shows the camera's Exif image, not the empty JPEG")
        else:
            print("Store RAW installed, baseline had no photograph; this is a provider observation only")
