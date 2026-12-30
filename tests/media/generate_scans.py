"""Generates the files of medical devices (DICOM) of the test suite. Nobody was examined for them: all of them show
picture-half.png, some without its colours, when they are read correctly. The files are committed, so running this script
is only needed to add or change one.

They are written here instead of by a library, because every one of them is stored in another way, and the libraries only
write the usual ones.

Requirements: pip install numpy pillow
"""

import io
import struct
from pathlib import Path

import numpy as np
from generate_other_pictures import pack_bits
from generate_raw_photos import encode_lossless_jpeg
from PIL import Image

FOLDER = Path(__file__).parent

PLAIN = "1.2.840.10008.1.2"
PLAIN_WITH_KINDS = "1.2.840.10008.1.2.1"
BIG_ENDIAN = "1.2.840.10008.1.2.2"
JPEG = "1.2.840.10008.1.2.4.50"
LOSSLESS_JPEG = "1.2.840.10008.1.2.4.70"
RUN_LENGTHS = "1.2.840.10008.1.2.5"

UNKNOWN = 0xFFFFFFFF


class Writer:
    """Writes the elements of a file: a number, the kind of the value where that is wanted, its length, and it."""

    def __init__(self, syntax: str) -> None:
        self.has_kinds = syntax != PLAIN
        self.order = ">" if syntax == BIG_ENDIAN else "<"
        self.data = b""

    def pack(self, form: str, *numbers: int) -> bytes:
        return struct.pack(self.order + form, *numbers)

    def add(self, tag: int, kind: str, value: bytes | str | int | list[int], length: int | None = None) -> None:
        if isinstance(value, int | list):
            numbers = value if isinstance(value, list) else [value]
            value = self.pack(f"{len(numbers)}{'h' if kind == 'SS' else 'H'}", *numbers)
        if isinstance(value, str):
            value = value.encode()
        if len(value) % 2:
            value += b"\0" if kind in ("UI", "OB") else b" "
        length = len(value) if length is None else length
        self.data += self.pack("HH", tag >> 16, tag & 0xFFFF)
        if not self.has_kinds or tag >> 16 == 0xFFFE:
            self.data += self.pack("I", length)
        elif kind in ("OB", "OW", "SQ", "UN"):
            self.data += kind.encode() + bytes(2) + self.pack("I", length)
        else:
            self.data += kind.encode() + self.pack("H", length)
        self.data += value

    def add_sequence(self, tag: int, content: bytes) -> None:
        """One item. Nobody says how long it is, or the sequence."""
        self.add(tag, "SQ", b"", UNKNOWN)
        self.add(0xFFFEE000, "", content, UNKNOWN)
        self.add(0xFFFEE00D, "", b"")
        self.add(0xFFFEE0DD, "", b"")


def header(syntax: str) -> bytes:
    writer = Writer(PLAIN_WITH_KINDS)
    writer.add(0x00020001, "OB", b"\0\1")
    writer.add(0x00020002, "UI", "1.2.840.10008.5.1.4.1.1.7")
    writer.add(0x00020010, "UI", syntax)
    return bytes(128) + b"DICM" + writer.data


def describe(writer: Writer, size: tuple[int, int], channels: int, colors: str, bits: int, stored: int = 0, **more) -> None:
    """What every file says about its picture. The names of the rest are those of the numbers below."""
    width, height = size
    writer.add(0x00080005, "CS", "ISO_IR 100")
    writer.add(0x00080060, "CS", "OT")
    # A small picture for lists. Whoever takes this for the picture shows a black square.
    icon = Writer(PLAIN_WITH_KINDS)
    icon.has_kinds, icon.order = writer.has_kinds, writer.order
    icon.add(0x00280010, "US", 2)
    icon.add(0x00280011, "US", 2)
    icon.add(0x00281050, "DS", "9999")
    icon.add(0x7FE00010, "OB", bytes(4))
    writer.add_sequence(0x00880200, icon.data)
    writer.add(0x00100010, "PN", "Nobody")
    writer.add(0x00280002, "US", channels)
    writer.add(0x00280004, "CS", colors)
    if channels > 1:
        writer.add(0x00280006, "US", more.get("planar", 0))
    if "count" in more:
        writer.add(0x00280008, "IS", str(more["count"]))
    writer.add(0x00280010, "US", height)
    writer.add(0x00280011, "US", width)
    writer.add(0x00280100, "US", bits)
    writer.add(0x00280101, "US", stored or bits)
    writer.add(0x00280102, "US", (stored or bits) - 1)
    writer.add(0x00280103, "US", int(more.get("signed", False)))
    if "window" in more:
        middle, length = more["window"]
        writer.add(0x00281050, "DS", f"{middle}\\0")
        writer.add(0x00281051, "DS", f"{length}\\1")
    if "line" in more:
        intercept, slope = more["line"]
        writer.add(0x00281052, "DS", str(intercept))
        writer.add(0x00281053, "DS", str(slope))
    if "palette" in more:
        for index in range(3):
            writer.add(0x00281101 + index, "US", [256, 0, 16])
        for index in range(3):
            table = more["palette"][:, index].astype(np.uint16) * 257
            writer.add(0x00281201 + index, "OW", table.astype(writer.order + "u2").tobytes())


def add_pieces(writer: Writer, pictures: list[list[bytes]]) -> None:
    """Compressed pictures, each in several pieces. In front of them is a table that says where they begin."""
    offsets = []
    pieces = b""
    for picture in pictures:
        offsets.append(len(pieces))
        for piece in picture:
            piece += bytes(len(piece) % 2)
            pieces += struct.pack("<HHI", 0xFFFE, 0xE000, len(piece)) + piece
    table = struct.pack(f"<{len(offsets)}I", *offsets)
    writer.add(0x7FE00010, "OB", struct.pack("<HHI", 0xFFFE, 0xE000, len(table)) + table + pieces, UNKNOWN)
    writer.add(0xFFFEE0DD, "", b"")


def write_scan(target: Path, grey: np.ndarray) -> None:
    """Like a slice of a scanner: numbers with a sign, which are stored in 12 bits, and mean something else."""
    measured = grey.astype(np.int32) * 8 - 500
    stored = (measured + 1000) // 2 - 900
    writer = Writer(PLAIN_WITH_KINDS)
    window = (8 * 127.5 - 500 + 0.5, 8 * 255 + 1)
    line = (2 * 900 - 1000, 2)
    describe(writer, grey.shape[::-1], 1, "MONOCHROME2", 16, 12, signed=True, window=window, line=line)
    rest = np.where(np.indices(grey.shape)[1] % 2, 0xF000, 0)  # what is above these bits means nothing
    writer.add(0x7FE00010, "OW", ((stored & 0xFFF) | rest).astype("<u2").tobytes())
    target.write_bytes(header(PLAIN_WITH_KINDS) + writer.data)


def write_negative(target: Path, grey: np.ndarray) -> None:
    """Like an X-ray, where the highest number is black. It is compressed without losses."""
    writer = Writer(LOSSLESS_JPEG)
    describe(writer, grey.shape[::-1], 1, "MONOCHROME1", 16, 10, window=(512, 1021))
    data = encode_lossless_jpeg((1022 - grey.astype(np.uint16) * 4)[..., None], 10)
    add_pieces(writer, [[data[:1000], data[1000:]]])
    target.write_bytes(header(LOSSLESS_JPEG) + writer.data)


def write_slices(target: Path, picture: Image.Image) -> None:
    """Three pictures with a palette, of which the one in the middle is shown. The file is as old as they come."""
    reduced = picture.quantize(256, Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    palette = np.array(reduced.getpalette("RGB"), np.uint8).reshape(-1, 3)
    palette = np.pad(palette, ((0, 256 - len(palette)), (0, 0)))
    pixels = np.asarray(reduced)
    writer = Writer(PLAIN)
    describe(writer, picture.size, 1, "PALETTE COLOR", 8, count=3, palette=palette)
    empty = np.zeros_like(pixels)
    writer.add(0x7FE00010, "OB", empty.tobytes() + pixels.tobytes() + empty.tobytes())
    target.write_bytes(writer.data)


def write_run_lengths(target: Path, colors: np.ndarray) -> None:
    writer = Writer(RUN_LENGTHS)
    describe(writer, colors.shape[1::-1], 3, "RGB", 8, planar=1)
    segments = [b"".join(pack_bits(row.tobytes()) for row in colors[..., channel]) for channel in range(3)]
    offsets = np.cumsum([64, *map(len, segments)])[:3]
    data = struct.pack("<16I", 3, *offsets, *([0] * 12)) + b"".join(segments)
    add_pieces(writer, [[data]])
    target.write_bytes(header(RUN_LENGTHS) + writer.data)


def write_film(target: Path, picture: Image.Image) -> None:
    """Two JPEG pictures in five pieces. The first one is black."""

    def encode(image: Image.Image) -> bytes:
        data = io.BytesIO()
        image.save(data, "JPEG", quality=92, subsampling="4:2:2")
        return data.getvalue()

    writer = Writer(JPEG)
    describe(writer, picture.size, 3, "YBR_FULL_422", 8, count=2)
    first = encode(Image.new("RGB", picture.size))
    second = encode(picture)
    add_pieces(writer, [[first[:300], first[300:]], [second[:500], second[500:502], second[502:]]])
    target.write_bytes(header(JPEG) + writer.data)


def write_big_endian(target: Path, colors: np.ndarray) -> None:
    """Bytes that are declared to be numbers with two of them come in another order."""
    writer = Writer(BIG_ENDIAN)
    describe(writer, colors.shape[1::-1], 3, "RGB", 8, planar=1)
    planes = colors.transpose(2, 0, 1)
    writer.add(0x7FE00010, "OW", np.ascontiguousarray(planes).view("<u2").astype(">u2").tobytes())
    target.write_bytes(header(BIG_ENDIAN) + writer.data)


def main() -> None:
    picture = Image.open(FOLDER / "picture-half.png").convert("RGB")
    colors = np.asarray(picture)
    grey = np.asarray(picture.convert("L"))
    write_scan(FOLDER / "picture-half-grey-scan.dcm", grey)
    write_negative(FOLDER / "picture-half-grey-negative.dcm", grey)
    write_slices(FOLDER / "picture-half-slices.dcm", picture)
    write_run_lengths(FOLDER / "picture-half-runs.dcm", colors)
    write_film(FOLDER / "picture-half-film.dcm", picture)
    write_big_endian(FOLDER / "picture-half-swapped.dcm", colors)
    for file in sorted(FOLDER.glob("*.dcm")):
        print(f"{file.name:32} {file.stat().st_size:8,} bytes")


if __name__ == "__main__":
    main()
