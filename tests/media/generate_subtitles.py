"""Generates the films with subtitles of the test suite.

Every track has two subtitles, which are seen from 0.5 to 1.1 and from 1.4 to 2.6 seconds, on the DVD six seconds later.
Those of Blu-ray Discs are pictures, which FFmpeg can only copy or turn into others, so they are drawn here: a white
rectangle, and then a wider one, which is yellow. FFmpeg knows nothing about teletext, except that a broadcast may have
some, so its pages are written here, too. The files are committed: running this script is only needed to add or change
one.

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
SCREEN_OF_DVD = (720, 576)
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


# Luma, the difference to red, the one to blue, and the opacity
WHITE = bytes([235, 128, 128, 255])
YELLOW = bytes([219, 138, 16, 255])


def show(seconds: float, number: int, width: int, color: bytes = WHITE, screen: tuple[int, int] = SCREEN) -> bytes:
    """A rectangle with a transparent margin, in the middle near the bottom of the screen."""
    margin = 64
    full_width = width + 2 * margin
    row = run(0, margin) + run(1, width) + run(0, margin) + b"\0\0"
    data = row * HEIGHT
    x = (screen[0] - full_width) // 2
    y = screen[1] - 2 * HEIGHT
    composition = struct.pack(">HHBHBBBB", *screen, 0x10, number, 0x80, 0, 0, 1) + struct.pack(">HBBHH", 0, 0, 0, x, y)
    window = struct.pack(">BBHHHH", 1, 0, x, y, full_width, HEIGHT)
    palette = bytes([0, 0]) + bytes([1]) + color
    picture = struct.pack(">HBB", 0, 0, 0xC0) + (len(data) + 4).to_bytes(3, "big") + struct.pack(">HH", full_width, HEIGHT) + data
    return (
        segment(seconds, COMPOSITION, composition)
        + segment(seconds, WINDOW, window)
        + segment(seconds, PALETTE, palette)
        + segment(seconds, OBJECT, picture)
        + segment(seconds, END)
    )


def clear(seconds: float, number: int, screen: tuple[int, int] = SCREEN) -> bytes:
    composition = struct.pack(">HHBHBBBB", *screen, 0x10, number, 0, 0, 0, 0)
    window = struct.pack(">BBHHHH", 1, 0, 0, 0, 8, 8)
    return segment(seconds, COMPOSITION, composition) + segment(seconds, WINDOW, window) + segment(seconds, END)


# --- Teletext, see EN 300 706 and EN 300 472 --------------------------------------------------------------------------

ITALIAN = 3
ENGLISH = 0


def protect(value: int) -> int:
    """Four bits together with four others, so that a receiver can repair one of them."""
    return [0x15, 0x02, 0x49, 0x5E, 0x64, 0x73, 0x38, 0x2F, 0xD0, 0xC7, 0x8C, 0x9B, 0xA1, 0xB6, 0xFD, 0xEA][value]


def with_parity(value: int) -> int:
    return value if bin(value).count("1") % 2 else value | 0x80


def line(page: int, row: int, content: bytes) -> bytes:
    """A row of a page, as a unit of the data in a broadcast. There, the bits of every byte are in the other order."""
    address = (page >> 8 & 7) | row << 3
    data = bytes([protect(address & 15), protect(address >> 4)]) + content
    return bytes([0x02, 0x2C, 0xE0, 0xE4]) + bytes(int(f"{byte:08b}"[::-1], 2) for byte in data)


def header(page: int, alphabet: int, erases: bool, has_subtitles: bool = True) -> bytes:
    erase = 8 if erases else 0
    subtitles = 8 if has_subtitles else 0
    alphabet_bits = (alphabet >> 2 & 1) | (alphabet & 2) | (alphabet & 1) << 2
    numbers = [page & 15, page >> 4 & 15, 0, erase, 0, subtitles, 0, 1 | alphabet_bits << 1]
    text = f"{page:x} LibreCodecs".ljust(32)
    return line(page, 0, bytes(protect(number) for number in numbers) + bytes(with_parity(ord(each)) for each in text))


def row(page: int, number: int, column: int, text: str) -> bytes:
    """Text in a box, in large letters. The characters are the ones with the same code in ASCII."""
    content = (" " * (column - 3) + "\x0d\x0b\x0b" + text + "\x0a\x0a").ljust(40)
    return line(page, number, bytes(with_parity(ord(each)) for each in content))


def teletext() -> list[tuple[float, bytes]]:
    """What is sent at which time. In the Italian alphabet, some letters have the places of signs."""
    italian = 0x777
    english = 0x778
    # A page that says there are none, one for other purposes than reading, and one without subtitles
    always = header(0x776, ITALIAN, False) + row(0x776, 22, 6, "Nessun sottotitolo")
    always += header(0x7AA, ITALIAN, False) + row(0x7AA, 22, 6, "Niente")
    always += header(0x100, ITALIAN, False, has_subtitles=False) + line(0x100, 5, b"\x20" * 40)
    packets = [(0.0, always)]
    packets.append(
        (0.5, header(italian, ITALIAN, True) + row(italian, 20, 13, "Perch@ no?") + row(italian, 22, 12, "\x03Cos~ } bello"))
    )
    packets.append((0.5, header(english, ENGLISH, True) + row(english, 22, 14, "Why not?")))
    packets.append((1.1, header(italian, ITALIAN, True) + header(english, ENGLISH, True)))
    # Somebody writes this while it is being said. The rows of a page come in several packets.
    for time, words in ((1.4, "Una"), (1.7, "Una parola"), (2.0, "Una parola dopo")):
        packets.append((time, header(italian, ITALIAN, False)))
        packets.append((time + 0.04, row(italian, 2, 4, words)))
    packets.append((2.1, header(english, ENGLISH, True) + row(english, 22, 12, "Word by word")))
    packets.append((2.2, always))
    packets.append((2.6, header(italian, ITALIAN, True) + header(english, ENGLISH, True)))
    return sorted(packets, key=lambda packet: packet[0])


def checksum(data: bytes) -> bytes:
    value = 0xFFFFFFFF
    for byte in data:
        value ^= byte << 24
        for _ in range(8):
            value = (value << 1 ^ 0x04C11DB7 if value & 0x80000000 else value << 1) & 0xFFFFFFFF
    return value.to_bytes(4, "big")


def broadcast(packets: list[tuple[float, bytes]], pages: list[tuple[str, int, int]]) -> bytes:
    """A broadcast that only has teletext. The pages are the announced ones: language, kind and number."""
    program_map, stream = 0x100, 0x101
    counters = {0: 0, program_map: 0, stream: 0}
    result = bytearray()

    def send(number: int, content: bytes, clock: float | None = None) -> None:
        """Cuts something into packets of 188 bytes."""
        begins = 0x40
        while content:
            fields = b""
            if clock is not None and begins:
                fields = b"\x10" + (round(clock * 90000) << 15 | 0x7E00).to_bytes(6, "big")
            room = 184 - (len(fields) + 1 if fields else 0)
            part, content = content[:room], content[room:]
            if len(part) < room or fields:
                padding = room - len(part)
                if not fields and padding:
                    fields = b"\0" if padding > 1 else b""
                    padding -= 1 + len(fields)
                fields = bytes([len(fields) + padding]) + fields + b"\xff" * padding
            control = (0x30 if fields else 0x10) | counters[number]
            result.extend(bytes([0x47, begins | number >> 8, number & 255, control]) + fields + part)
            counters[number] = (counters[number] + 1) % 16
            begins = 0

    def table(kind: int, number: int, content: bytes) -> bytes:
        section = bytes([kind]) + (0xB000 | len(content) + 9).to_bytes(2, "big") + number.to_bytes(2, "big")
        section += b"\xc1\0\0" + content
        return (b"\0" + section + checksum(section)).ljust(184, b"\xff")

    description = b"".join(
        language.encode() + bytes([kind << 3 | page >> 8 & 7, page & 255]) for language, kind, page in pages
    )
    description = bytes([0x56, len(description)]) + description
    streams = (0xE000 | stream).to_bytes(2, "big") + b"\xf0\0"
    streams += b"\x06" + (0xE000 | stream).to_bytes(2, "big") + (0xF000 | len(description)).to_bytes(2, "big") + description
    send(0, table(0, 1, b"\0\1" + (0xE000 | program_map).to_bytes(2, "big")))
    send(program_map, table(2, 1, streams))
    for seconds, data in packets:
        time = round(seconds * 90000)
        stamp = bytes([0x21 | time >> 29 & 14, time >> 22 & 255, time >> 14 & 254 | 1, time >> 7 & 255, time << 1 & 254 | 1])
        content = b"\x80\x80\x24" + stamp.ljust(36, b"\xff") + b"\x10" + data
        send(stream, b"\0\0\1\xbd" + len(content).to_bytes(2, "big") + content, clock=seconds)
    return bytes(result)


def main() -> None:
    ffmpeg = sys.argv[1] if len(sys.argv) > 1 else "ffmpeg"
    film = ["-f", "lavfi", "-i", "testsrc2=size=160x90:rate=10:duration=3"]
    h264 = ["-c:v", "libx264", "-preset", "veryfast", "-threads", "1", "-g", "5"]
    exact = ["-fflags", "+bitexact", "-flags:v", "+bitexact", "-map_metadata", "-1"]

    with tempfile.TemporaryDirectory() as folder:
        texts = {"text.srt": SRT, "text.ass": ASS, "text.vtt": VTT}
        for name, text in texts.items():
            (Path(folder) / name).write_text(text, encoding="utf-8", newline="\n")
        pictures = show(0.5, 0, 200) + clear(1.1, 1) + show(1.4, 2, 600, YELLOW) + clear(2.6, 3)
        (Path(folder) / "pictures.sup").write_bytes(pictures)

        def write(name: str, *arguments: str, film: list[str] = film) -> None:
            target = FOLDER / name
            command = [ffmpeg, "-hide_banner", "-loglevel", "error", "-y", *film, *arguments, *exact, str(target)]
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

        # One that is there for a long time, like the name of a place
        (Path(folder) / "long.sup").write_bytes(show(0.5, 0, 200) + clear(12.5, 1))
        long = ["-itsoffset", "0.5", "-i", "long.sup", "-map", "0:v", "-map", "1"]
        slow = ["-f", "lavfi", "-i", "testsrc2=size=160x90:rate=2:duration=13"]
        write("long-subtitle.m2ts", *long, *h264, "-pix_fmt", "yuv420p", "-c:s", "copy", *disc, film=slow)

        # A film from a DVD with two languages, in a quarter of the resolution that the subtitles refer to. FFmpeg looks at
        # the first five seconds and the last 250 KB when it opens a file, and does not see them there.
        dvd = SCREEN_OF_DVD
        first = show(6.5, 0, 200, screen=dvd) + clear(7.1, 1, dvd)
        second = show(7.4, 2, 400, screen=dvd) + clear(8.6, 3, dvd)
        (Path(folder) / "dvd.sup").write_bytes(first + second)
        inputs = ["-itsoffset", "6.5", "-fix_sub_duration", "-i", "dvd.sup", "-map", "0:v", "-map", "1", "-map", "1"]
        mpeg2 = ["-c:v", "mpeg2video", "-qscale:v", "25", "-g", "12", "-threads", "1"]
        still = ["-f", "lavfi", "-i", "smptebars=size=352x288:rate=25:duration=34"]
        write("subtitles.vob", *inputs, *mpeg2, "-c:s", "dvdsub", "-f", "vob", film=still)

        # Recordings of two stations. One tells which pages have subtitles, and the other just that there is teletext.
        pages = [("ita", 1, 0x100), ("ita", 2, 0x777), ("eng", 5, 0x778)]
        (Path(folder) / "teletext.ts").write_bytes(broadcast(teletext(), pages))
        (Path(folder) / "secret.ts").write_bytes(broadcast(teletext(), pages[:1]))
        now = ["-muxdelay", "0", "-muxpreload", "0", "-pat_period", "1", "-f", "mpegts"]
        sound = ["-f", "lavfi", "-i", "sine=duration=3", "-c:a", "mp2", "-b:a", "64k"]
        both = ["-i", "teletext.ts", "-map", "0:v", "-map", "3:a", "-map", "2", "-map", "1"]
        streams = ["-c:s:0", "copy", "-metadata:s:s:0", "language=ita,ita,eng"]
        streams += ["-c:s:1", "dvbsub", "-metadata:s:s:1", "language=fre"]
        pictures = ["-itsoffset", "0.5", "-fix_sub_duration", "-i", "pictures.sup"]
        write(
            "broadcast.ts", *pictures, *both[:2], *sound[:4], *both[2:], *h264, "-pix_fmt", "yuv420p", *sound[4:],
            *streams, *now,
        )
        only = ["-i", "secret.ts", *sound[:4], "-map", "0:v", "-map", "2:a", "-map", "1"]
        streams = ["-c:s", "copy", "-metadata:s:s:0", "language=ita"]
        write("teletext.ts", *only, *h264, "-pix_fmt", "yuv420p", *sound[4:], *streams, *now)


if __name__ == "__main__":
    main()
