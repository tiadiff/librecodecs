"""Generates the samples with AV2, the successor of AV1.

FFmpeg cannot encode that. This needs two programs of the Alliance for Open Media, which there are only as source code:
svtav2 from https://github.com/AOMediaCodec/SVT-AV2 and av2_mux from https://github.com/AOMediaCodec/av2-tools. The
encoder also writes down what a decoder has to make of its pictures, and that is what the tests compare with.

Usage: python generate_av2.py <svtav2.exe> <av2_mux.exe> [ffmpeg.exe]
"""

import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ENCODER = sys.argv[1]
MUXER = sys.argv[2]
FFMPEG = sys.argv[3] if len(sys.argv) > 3 else "ffmpeg"
FOLDER = Path(__file__).parent

WIDTH = 320
HEIGHT = 180
PATTERN = f"testsrc2=size={WIDTH}x{HEIGHT}:rate=30:duration=1"

# What is left away from the pictures of one film.
LEFT, RIGHT, TOP, BOTTOM = 6, 10, 4, 8

SEQUENCE_HEADER = 1


def run(*command):
    subprocess.run([str(part) for part in command], check=True, stdout=subprocess.DEVNULL)


def ffmpeg(*arguments):
    run(FFMPEG, "-hide_banner", "-loglevel", "error", "-y", "-fflags", "+bitexact", *arguments)


def make_source(path, pixels="yuv420p", change="null"):
    ffmpeg(
        "-f", "lavfi", "-i", PATTERN, "-vf", change, "-pix_fmt", pixels, "-strict", "-1", "-f", "yuv4mpegpipe", path,
    )


def encode(target, pictures, *sources, options=()):
    """The film, and what its pictures look like when they are decoded."""
    inputs = [argument for source in sources for argument in ("-i", source)]
    run(ENCODER, *inputs, "-b", target, "-o", pictures, "--keyint", "15", "--lp", "1", "--no-progress", "1", *options)


def write_checksums(name, pictures, stored="yuv420p", wanted="nv12", change="null"):
    ffmpeg(
        "-f", "rawvideo", "-pix_fmt", stored, "-video_size", f"{WIDTH}x{HEIGHT}", "-framerate", "30", "-i", pictures,
        "-vf", change, "-pix_fmt", wanted, "-f", "framemd5", FOLDER / f"{name}.framemd5",
    )


class Bits:
    """The bits of a header, one after the other."""

    def __init__(self, data):
        self.bits = "".join(f"{byte:08b}" for byte in data)
        self.position = 0

    def number(self, count):
        value = int(self.bits[self.position : self.position + count], 2)
        self.position += count
        return value

    def short_number(self):
        """A number that takes more room the larger it is."""
        zeros = self.bits.index("1", self.position) - self.position
        self.position += zeros
        return self.number(zeros + 1) - 1


def short_number(value):
    bits = f"{value + 1:b}"
    return "0" * (len(bits) - 1) + bits


def with_edges(header):
    """The headers of a film, which now say that its pictures are not meant to be seen as a whole."""
    bits = Bits(header)
    bits.short_number()  # its number
    bits.number(5)  # the profile
    is_still, level = bits.number(1), bits.number(5)
    if is_still or level > 3:
        raise ValueError("not the header of a small film")
    bits.short_number()  # the kind of its colours
    bits.short_number()  # and how many bits they have
    bits.number(3 + 1 + 2)
    if bits.number(3):
        raise ValueError("there is more than one layer")
    bits.number(1)
    sizes = [bits.number(4) + 1, bits.number(4) + 1]
    if [bits.number(size) + 1 for size in sizes] != [WIDTH, HEIGHT]:
        raise ValueError("the header was not understood")
    before = bits.bits[: bits.position]
    if bits.number(1):
        raise ValueError("something is left away already")
    end = bits.bits.rindex("1")  # what follows only fills the last byte
    edges = "".join(short_number(edge) for edge in (LEFT, RIGHT, TOP, BOTTOM))
    result = before + "1" + edges + bits.bits[bits.position : end] + "1"
    result += "0" * (-len(result) % 8)
    return bytes(int(result[i : i + 8], 2) for i in range(0, len(result), 8))


def change_headers(packet):
    """The same for all units of a packet. Those here are short enough for a length of one or two bytes."""
    result = b""
    position = 0
    while position < len(packet):
        size = shift = 0
        while True:
            byte = packet[position]
            position += 1
            size |= (byte & 127) << shift
            shift += 7
            if byte < 128:
                break
        unit = packet[position : position + size]
        position += size
        if unit[0] >> 2 & 31 == SEQUENCE_HEADER:
            unit = unit[:1] + with_edges(unit[1:])
        length = len(unit)
        while length > 127:
            result += bytes([length & 127 | 128])
            length >>= 7
        result += bytes([length]) + unit
    return result


def change_film(data):
    result = data[:32]
    position = 32
    while position < len(data):
        size, time = struct.unpack_from("<IQ", data, position)
        packet = change_headers(data[position + 12 : position + 12 + size])
        result += struct.pack("<IQ", len(packet), time) + packet
        position += 12 + size
    return result


def main():
    with tempfile.TemporaryDirectory() as name:
        folder = Path(name)
        source = folder / "source.y4m"
        pictures = folder / "pictures.yuv"

        # Half of the pictures have no packet of their own.
        make_source(source)
        film = FOLDER / "av2-main.ivf"
        encode(film, pictures, source)
        write_checksums(film.name, pictures)

        cropped = FOLDER / "av2-cropped.ivf"
        cropped.write_bytes(change_film(film.read_bytes()))
        seen = f"crop={WIDTH - LEFT - RIGHT}:{HEIGHT - TOP - BOTTOM}:{LEFT}:{TOP}"
        write_checksums(cropped.name, pictures, change=seen)

        make_source(source, pixels="yuv420p10le")
        stream = folder / "stream.obu"
        encode(stream, pictures, source)
        run(MUXER, stream, "-o", FOLDER / "av2-main10.mp4", "--fps", "30")
        write_checksums("av2-main10.mp4", pictures, stored="yuv420p10le", wanted="p010le")

        # For two eyes. Only what the first one sees is shown.
        other = folder / "other.y4m"
        make_source(source)
        make_source(other, change="scroll=horizontal=0.02")
        encode(FOLDER / "av2-stereo.obu", pictures, source, other, options=("--num-views", "2"))
        write_checksums("av2-stereo.obu", folder / "pictures_v0.yuv")


if __name__ == "__main__":
    main()
