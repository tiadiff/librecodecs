"""Generates the films with subtitles of the test suite.

Every track has two subtitles, which are seen from 0.5 to 1.1 and from 1.4 to 2.6 seconds. Those of Blu-ray Discs are
pictures, which FFmpeg can only copy or turn into others, so they are drawn here: a white rectangle, and then a wider
one. The files are committed: running this script is only needed to add or change one.

Requirements: an ffmpeg.exe with libx264 and libvpx, in the PATH or as the first argument
"""

import struct
import subprocess
import sys
import tempfile
from pathlib import Path

FOLDER = Path(__file__).parent

# The first instruction in the second text is for another kind of player. Many files have it.
SRT = """1
00:00:00,500 --> 00:00:01,100
<i>Prima</i> riga

2
00:00:01,400 --> 00:00:02,600
{\\an8}Seconda riga:
perché no?
"""
ASS = """[Script Info]
ScriptType: v4.00+
PlayResX: 160
PlayResY: 90

[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, OutlineColour, Bold, Italic, BorderStyle, Outline, Alignment
Style: Default,Arial,12,&H00FFFFFF,&H00000000,0,0,1,1,2

[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
Dialogue: 0,0:00:00.50,0:00:01.10,Default,,0,0,0,,First line
Dialogue: 0,0:00:01.40,0:00:02.60,Default,,0,0,0,,{\\i1}Second{\\i0} line
"""
VTT = """WEBVTT

00:00:00.500 --> 00:00:01.100
Erste Zeile

00:00:01.400 --> 00:00:02.600
<c.gelb>Zweite</c> Zeile
"""

SCREEN = (1920, 1080)
HEIGHT = 80

# The kinds of segments. Several of them make a picture.
PALETTE = 0x14
OBJECT = 0x15
COMPOSITION = 0x16
WINDOW = 0x17
END = 0x80


def segment(seconds: float, kind: int, content: bytes = b"") -> bytes:
    return b"PG" + struct.pack(">IIBH", round(seconds * 90000), 0, kind, len(content)) + content


def run(color: int, length: int) -> bytes:
    """A number of equal pixels in a row, from 64 on."""
    if color == 0:
        return struct.pack(">BH", 0, 0x4000 | length)
    return struct.pack(">BHB", 0, 0xC000 | length, color)


def show(seconds: float, number: int, width: int) -> bytes:
    """A white rectangle with a transparent margin, in the middle near the bottom of the screen."""
    margin = 64
    full_width = width + 2 * margin
    row = run(0, margin) + run(1, width) + run(0, margin) + b"\0\0"
    data = row * HEIGHT
    x = (SCREEN[0] - full_width) // 2
    y = SCREEN[1] - 2 * HEIGHT
    composition = struct.pack(">HHBHBBBB", *SCREEN, 0x10, number, 0x80, 0, 0, 1) + struct.pack(">HBBHH", 0, 0, 0, x, y)
    window = struct.pack(">BBHHHH", 1, 0, x, y, full_width, HEIGHT)
    palette = bytes([0, 0]) + bytes([1, 235, 128, 128, 255])  # white: luma, red, blue, opacity
    picture = struct.pack(">HBB", 0, 0, 0xC0) + (len(data) + 4).to_bytes(3, "big") + struct.pack(">HH", full_width, HEIGHT) + data
    return (
        segment(seconds, COMPOSITION, composition)
        + segment(seconds, WINDOW, window)
        + segment(seconds, PALETTE, palette)
        + segment(seconds, OBJECT, picture)
        + segment(seconds, END)
    )


def clear(seconds: float, number: int) -> bytes:
    composition = struct.pack(">HHBHBBBB", *SCREEN, 0x10, number, 0, 0, 0, 0)
    window = struct.pack(">BBHHHH", 1, 0, 0, 0, 8, 8)
    return segment(seconds, COMPOSITION, composition) + segment(seconds, WINDOW, window) + segment(seconds, END)


def main() -> None:
    ffmpeg = sys.argv[1] if len(sys.argv) > 1 else "ffmpeg"
    pattern = ["-f", "lavfi", "-i", "testsrc2=size=160x90:rate=10:duration=3"]
    h264 = ["-c:v", "libx264", "-preset", "veryfast", "-threads", "1", "-g", "5"]
    exact = ["-fflags", "+bitexact", "-flags:v", "+bitexact", "-map_metadata", "-1"]

    with tempfile.TemporaryDirectory() as folder:
        texts = {"text.srt": SRT, "text.ass": ASS, "text.vtt": VTT}
        for name, text in texts.items():
            (Path(folder) / name).write_text(text, encoding="utf-8", newline="\n")
        pictures = show(0.5, 0, 200) + clear(1.1, 1) + show(1.4, 2, 600) + clear(2.6, 3)
        (Path(folder) / "pictures.sup").write_bytes(pictures)

        def write(name: str, *arguments: str) -> None:
            target = FOLDER / name
            command = [ffmpeg, "-hide_banner", "-loglevel", "error", "-y", *pattern, *arguments, *exact, str(target)]
            subprocess.run(command, cwd=folder, check=True)
            print(f"{name:<16} {target.stat().st_size:>7} bytes")

        # Like many films from Japan: Windows does not know this kind of H.264.
        inputs = ["-i", "text.srt", "-i", "text.ass", "-i", "text.vtt", "-itsoffset", "0.5"]
        inputs += ["-fix_sub_duration", "-i", "pictures.sup"]  # the pictures for DVDs need to know when they end
        streams = ["-map", "0:v", "-map", "1", "-map", "2", "-map", "3", "-map", "4", "-map", "4"]
        formats = ["-c:s:0", "copy", "-c:s:1", "copy", "-c:s:2", "copy", "-c:s:3", "copy", "-c:s:4", "dvdsub"]
        languages = ["ita", "eng", "ger", "fre", "und"]
        tags = [f"-metadata:s:s:{index}" for index in range(len(languages))]
        labels = [part for tag, language in zip(tags, languages) for part in (tag, f"language={language}")]
        labels += ["-metadata:s:s:1", "title=For everybody", "-s:s:4", "1920x1080"]
        write("subtitles.mkv", *inputs, *streams, *h264, "-pix_fmt", "yuv420p10le", *formats, *labels)

        # Windows can play these, but it does not see the text.
        web = ["-c:v", "libvpx", "-crf", "30", "-b:v", "100k", "-g", "5", "-threads", "1"]
        write("subtitles.webm", "-i", "text.vtt", "-map", "0:v", "-map", "1", *web, "-c:s", "copy")
        write("subtitles.mp4", "-i", "text.srt", "-map", "0:v", "-map", "1", *h264, "-pix_fmt", "yuv420p", "-c:s", "mov_text")
        disc = ["-metadata:s:s:0", "language=fre", "-f", "mpegts", "-mpegts_m2ts_mode", "1"]
        pictures = ["-itsoffset", "0.5", "-i", "pictures.sup", "-map", "0:v", "-map", "1"]
        write("subtitles.m2ts", *pictures, *h264, "-pix_fmt", "yuv420p", "-c:s", "copy", *disc)


if __name__ == "__main__":
    main()
