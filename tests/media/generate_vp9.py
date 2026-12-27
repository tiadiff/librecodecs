"""Generates the sample with VP9 whose pictures change their size without a key frame.

Programs for video calls do that when the connection gets worse. FFmpeg cannot, so an ordinary stream is changed: the
header of one picture gets another size. Its data then means something else, and what comes out looks broken. But every
decoder has to make the same of it, and that is what the tests look at.

Usage: python generate_vp9.py [ffmpeg.exe]
"""

import struct
import subprocess
import sys
import tempfile
from pathlib import Path

FFMPEG = sys.argv[1] if len(sys.argv) > 1 else "ffmpeg"
FOLDER = Path(__file__).parent

CHANGED = 4  # the picture that gets another size, as do all after it
WIDTH = 240
HEIGHT = 136


class Header:
    """The bits at the beginning of a picture."""

    def __init__(self, data):
        self.bits = "".join(f"{byte:08b}" for byte in data)
        self.position = 0

    def number(self, count):
        value = int(self.bits[self.position : self.position + count], 2)
        self.position += count
        return value

    def optional(self, count):
        """Bits that are only there if the one before says so."""
        if self.number(1):
            self.position += count


def with_other_size(data):
    """The same picture, which now says how large it is instead of being as large as the ones before."""
    header = Header(data[:100])
    marker, profile, existing, inter, shown, resilient = (header.number(count) for count in (2, 2, 1, 1, 1, 1))
    if (marker, profile, existing, inter, shown, resilient) != (2, 0, 0, 1, 1, 0):
        raise ValueError("not an ordinary picture")
    header.position += 2 + 8 + 3 * 4  # the context, the pictures it replaces, and those it refers to
    before = header.position
    if not header.number(1):
        raise ValueError("the size is not that of the first reference")
    after = header.position

    header.optional(32)  # another size on the screen
    header.number(1)  # exact vectors
    if not header.number(1):
        header.number(2)  # the filter
    header.position += 1 + 1 + 2  # the contexts
    header.position += 6 + 3  # the loop filter
    if header.number(1) and header.number(1):
        for _ in range(4 + 2):
            header.optional(7)
    header.position += 8  # the quantiser
    for _ in range(3):
        header.optional(5)
    if header.number(1):
        raise ValueError("segments are not expected here")
    # Neither size is large enough for more than one column of tiles.
    header.optional(1)  # rows of tiles
    header.position += 16  # the length of the next header
    end = header.position

    bits = header.bits[:before] + "000" + f"{WIDTH - 1:016b}" + f"{HEIGHT - 1:016b}" + header.bits[after:end]
    bits += "0" * (-len(bits) % 8)
    changed = bytes(int(bits[i : i + 8], 2) for i in range(0, len(bits), 8))
    return changed + data[(end + 7) // 8 :]


def ffmpeg(*arguments):
    command = [FFMPEG, "-hide_banner", "-loglevel", "error", "-y", "-fflags", "+bitexact"]
    subprocess.run([*command, *[str(argument) for argument in arguments]], check=True)


def main():
    with tempfile.TemporaryDirectory() as folder:
        original = Path(folder) / "original.ivf"
        changed = Path(folder) / "changed.ivf"
        ffmpeg(
            "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=30", "-frames:v", "12", "-c:v", "libvpx-vp9", "-crf", "40",
            "-b:v", "0", "-g", "100", "-lag-in-frames", "0", "-auto-alt-ref", "0", "-threads", "1", "-pix_fmt", "yuv420p",
            original,
        )
        data = original.read_bytes()
        result = data[:32]
        position = 32
        number = 0
        while position < len(data):
            size, time = struct.unpack_from("<IQ", data, position)
            picture = data[position + 12 : position + 12 + size]
            if number == CHANGED:
                picture = with_other_size(picture)
            result += struct.pack("<IQ", len(picture), time) + picture
            position += 12 + size
            number += 1
        changed.write_bytes(result)
        ffmpeg("-i", changed, "-c", "copy", "-map_metadata", "-1", FOLDER / "vp9-resized.webm")


if __name__ == "__main__":
    main()
