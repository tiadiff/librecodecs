"""Generates the samples with VC-1, the third format of Blu-ray Discs.

There is no free encoder for it, so the one of Windows makes a .wmv file from a test pattern of FFmpeg. The rest turns
that into what is on a disc: there, every frame begins with a start code, and the headers come again before key frames.
The Matroska file has these headers the way FFmpeg writes them, which Windows does not understand.

Usage: python generate_vc1.py [ffmpeg.exe]
"""

import subprocess
import sys
import tempfile
from pathlib import Path

FFMPEG = sys.argv[1] if len(sys.argv) > 1 else "ffmpeg"
FFPROBE = str(Path(FFMPEG).with_name("ffprobe.exe")) if Path(FFMPEG).is_absolute() else "ffprobe"
FOLDER = Path(__file__).parent

FRAME = b"\x00\x00\x01\x0d"
ENTRY_POINT = b"\x00\x00\x01\x0e"
SEQUENCE = b"\x00\x00\x01\x0f"

TRANSCODE = r"""
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Runtime.WindowsRuntime
$null = [Windows.Storage.StorageFile, Windows.Storage, ContentType = WindowsRuntime]
$null = [Windows.Media.Transcoding.MediaTranscoder, Windows.Media, ContentType = WindowsRuntime]
$null = [Windows.Media.MediaProperties.MediaEncodingProfile, Windows.Media, ContentType = WindowsRuntime]

function Get-Waiter([string]$operation) {
    [System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
        $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and
        $_.GetParameters()[0].ParameterType.Name -eq $operation
    } | Select-Object -First 1
}
function Wait-Result($operation, [type]$type) {
    $task = (Get-Waiter 'IAsyncOperation`1').MakeGenericMethod($type).Invoke($null, @($operation))
    $task.Wait()
    $task.Result
}

$source = Wait-Result ([Windows.Storage.StorageFile]::GetFileFromPathAsync('SOURCE')) ([Windows.Storage.StorageFile])
$folder = Wait-Result ($source.GetParentAsync()) ([Windows.Storage.StorageFolder])
$target = Wait-Result ($folder.CreateFileAsync('pattern.wmv')) ([Windows.Storage.StorageFile])
$settings = [Windows.Media.MediaProperties.MediaEncodingProfile]::CreateWmv('Qvga')
$settings.Audio = $null
$settings.Video.Subtype = 'WVC1'
$settings.Video.Width = 320
$settings.Video.Height = 180
$settings.Video.Bitrate = 400000
$settings.Video.FrameRate.Numerator = 30
$transcoder = New-Object Windows.Media.Transcoding.MediaTranscoder
$transcoder.HardwareAccelerationEnabled = $false
$result = [Windows.Media.Transcoding.PrepareTranscodeResult]
$prepared = Wait-Result ($transcoder.PrepareFileTranscodeAsync($source, $target, $settings)) $result
if (-not $prepared.CanTranscode) { throw "Windows cannot encode this: $($prepared.FailureReason)" }
$work = (Get-Waiter 'IAsyncActionWithProgress`1').MakeGenericMethod([double]).Invoke($null, @($prepared.TranscodeAsync()))
$work.Wait()
"""


def ffmpeg(*arguments):
    command = [FFMPEG, "-hide_banner", "-loglevel", "error", "-y", "-fflags", "+bitexact"]
    subprocess.run([*command, *[str(argument) for argument in arguments]], check=True)


def encode(work):
    """A file with VC-1 from the encoder of Windows."""
    pattern = work / "pattern.mp4"
    ffmpeg("-f", "lavfi", "-i", "testsrc2=size=320x180:rate=30:duration=0.5", "-c:v", "libx264", "-crf", "4",
           "-pix_fmt", "yuv420p", pattern)
    script = work / "transcode.ps1"
    script.write_text(TRANSCODE.replace("SOURCE", str(pattern)), encoding="utf-8-sig")
    # Only the PowerShell that comes with Windows knows how to wait for these operations.
    subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(script)], check=True)
    return work / "pattern.wmv"


def with_start_codes(work, encoded):
    """The same frames as a stream without a container."""
    data = encoded.read_bytes()
    sequence = data.index(SEQUENCE)
    entry_point = data.index(ENTRY_POINT, sequence)
    size = int.from_bytes(data[sequence - 41:sequence - 37], "little") - 41  # of the headers in the BITMAPINFOHEADER
    headers = data[sequence:sequence + size]
    assert ENTRY_POINT in headers and entry_point < sequence + size

    ffmpeg("-i", encoded, "-c", "copy", "-f", "image2", work / "frame%03d.bin")
    flags = subprocess.run(
        [FFPROBE, "-v", "error", "-show_entries", "packet=flags", "-of", "csv=p=0", str(encoded)],
        check=True, capture_output=True, text=True,
    ).stdout.split()
    frames = sorted(work.glob("frame*.bin"))
    assert len(frames) == len(flags)
    stream = b""
    for frame, flag in zip(frames, flags):
        stream += (headers if flag.startswith("K") else b"") + FRAME + frame.read_bytes()
    target = work / "stream.vc1"
    target.write_bytes(stream)
    return target


def main():
    with tempfile.TemporaryDirectory() as folder:
        work = Path(folder)
        stream = with_start_codes(work, encode(work))
        for name, options in {"vc1.m2ts": ("-f", "mpegts", "-mpegts_m2ts_mode", "1"), "vc1.mkv": ()}.items():
            target = FOLDER / name
            ffmpeg("-r", "30", "-i", stream, "-c", "copy", "-map_metadata", "-1", *options, target)
            ffmpeg("-i", target, "-map", "0:v:0", "-fps_mode", "passthrough", "-pix_fmt", "nv12", "-f", "framemd5",
                   f"{target}.framemd5")
            print(f"{name}: {target.stat().st_size} bytes")


main()
