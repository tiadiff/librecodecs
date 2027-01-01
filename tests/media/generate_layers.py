"""Generates the files of painting programs of the test suite: GIMP, Krita, OpenRaster and Adobe Illustrator.

All of them look like picture.png, picture-alpha.png or picture-half.png when their layers are put together correctly,
except for the last one: that consists of shapes.
The files are committed, so running this script is only needed to add or change one.

They are written here instead of by the programs, so that every one of them can have what is hard about these formats.

Requirements: pip install numpy pillow
"""

import io
import struct
import zipfile
import zlib
from pathlib import Path

import numpy as np
from PIL import Image

FOLDER = Path(__file__).parent

NORMAL, MULTIPLY, ADDITION, OLD_DIFFERENCE, OLD_NORMAL = 28, 30, 33, 6, 0
PASS_THROUGH = 61
LIGHT, SCREEN = 1, 2


class Gimp:
    """Writes a file of GIMP. What is in it refers to other things by their places, so these are written first."""

    def __init__(self, version: int, size: tuple[int, int], colors: int, precision: int, compression: int) -> None:
        self.pointer = ">Q" if version >= 11 else ">I"
        self.compression = compression
        self.bytes_per_number = {150: 1, 100: 1, 250: 2, 600: 4}[precision]
        self.header = b"gimp xcf " + (b"file" if version == 0 else b"v%03d" % version) + b"\0"
        self.header += struct.pack(">3I", *size, colors)
        if version >= 4:
            self.header += struct.pack(">I", precision)
        self.header += self.property(17, bytes([compression]))
        self.layers: list[bytes] = []
        self.data = b""

    @staticmethod
    def property(kind: int, content: bytes = b"") -> bytes:
        return struct.pack(">2I", kind, len(content)) + content

    @staticmethod
    def text(content: str) -> bytes:
        return struct.pack(">I", len(content) + 1) + content.encode() + b"\0"

    def pack_tile(self, tile: np.ndarray) -> bytes:
        """The numbers are big-endian. With run lengths, all of their first bytes come first."""
        if self.compression == 2:
            return zlib.compress(tile.tobytes())
        if self.compression == 0:
            return tile.tobytes()
        stored = np.frombuffer(tile.tobytes(), np.uint8).reshape(tile.shape[0] * tile.shape[1], -1)
        result = b""
        for column in stored.T:
            position = 0
            while position < len(column):
                run = 1
                while position + run < len(column) and column[position + run] == column[position]:
                    run += 1
                if run > 127:
                    result += struct.pack(">BHB", 127, run, column[position])
                elif run > 1:
                    result += bytes([run - 1, column[position]])
                else:
                    end = position + 1
                    while end < len(column) and column[end] != column[end - 1]:
                        end += 1
                    run = end - position
                    beginning = bytes([256 - run]) if run < 128 else struct.pack(">BH", 128, run)
                    result += beginning + column[position:end].tobytes()
                position += run
        return result


def place_of(file: Gimp, start: int, content: bytes) -> int:
    place = start + len(file.data)
    file.data += content
    return place


def add_pixels(file: Gimp, start: int, pixels: np.ndarray) -> int:
    height, width, _ = pixels.shape
    places = []
    for top in range(0, height, 64):
        for left in range(0, width, 64):
            tile = pixels[top : top + 64, left : left + 64]
            places.append(place_of(file, start, file.pack_tile(tile)))
    tiles = b"".join(struct.pack(file.pointer, place) for place in [*places, 0])
    level = place_of(file, start, struct.pack(">2I", width, height) + tiles)
    size = pixels.shape[2] * file.bytes_per_number
    pointers = struct.pack(file.pointer, level) + struct.pack(file.pointer, 0)
    return place_of(file, start, struct.pack(">3I", width, height, size) + pointers)


def write_gimp(target: Path, file: Gimp, layers: list[dict], more: bytes = b"") -> None:
    """The uppermost layer comes first."""
    header = file.header + more + file.property(0)
    start = len(header) + struct.calcsize(file.pointer) * (len(layers) + 2)
    places = []
    for layer in layers:
        pixels = layer["pixels"]
        height, width, channels = pixels.shape
        mask = 0
        if "mask" in layer:
            hierarchy = add_pixels(file, start, layer["mask"][..., None])
            channel = struct.pack(">2I", width, height) + file.text("mask") + file.property(0)
            mask = place_of(file, start, channel + struct.pack(file.pointer, hierarchy))
        hierarchy = add_pixels(file, start, pixels)
        content = struct.pack(">3I", width, height, layer["kind"]) + file.text("layer")
        content += file.property(8, struct.pack(">I", layer.get("visible", 1)))
        content += file.property(15, struct.pack(">2i", *layer.get("place", (0, 0))))
        content += file.property(7, struct.pack(">I", layer.get("mode", OLD_NORMAL)))
        if "opacity" in layer:
            content += file.property(6, struct.pack(">I", round(layer["opacity"] * 255)))
            content += file.property(33, struct.pack(">f", layer["opacity"]))
        if "path" in layer:
            content += file.property(30, struct.pack(f">{len(layer['path'])}I", *layer["path"]))
        if layer.get("group"):
            content += file.property(29)
        if "spaces" in layer:
            blend, composite = layer["spaces"]
            content += file.property(37, struct.pack(">i", -blend)) + file.property(36, struct.pack(">i", composite))
        content += file.property(0) + struct.pack(file.pointer, hierarchy) + struct.pack(file.pointer, mask)
        places.append(place_of(file, start, content))
    pointers = b"".join(struct.pack(file.pointer, place) for place in [*places, 0, 0])
    target.write_bytes(header + pointers + file.data)


def with_opacity(colors: np.ndarray, opacity: np.ndarray | int) -> np.ndarray:
    return np.dstack([colors, np.broadcast_to(np.asarray(opacity, colors.dtype), colors.shape[:2])])


def write_groups(target: Path, colors: np.ndarray) -> None:
    """The lower half is in a group, and the upper half gets darker by a layer. A red one on top cannot be seen."""
    height, width, _ = colors.shape
    file = Gimp(3, (width, height), 0, 150, 1)
    red = np.zeros((height, width, 4), np.uint8) + np.array([255, 0, 0, 255], np.uint8)
    changed = 255 - colors
    lower = with_opacity(colors[height // 2 :], 255)
    outside = np.pad(lower, ((0, 20), (30, 30), (0, 0)), mode="edge")
    difference = with_opacity(np.full((height // 2, width, 3), 255, np.uint8), 255)
    layers = [
        {"kind": 1, "pixels": red, "visible": 0, "path": [0]},
        {"kind": 1, "pixels": red[:1, :1], "group": True, "path": [1]},
        {"kind": 1, "pixels": red, "visible": 0, "path": [1, 0]},
        {"kind": 1, "pixels": outside, "place": (-30, height // 2), "path": [1, 1]},
        {"kind": 1, "pixels": difference, "mode": OLD_DIFFERENCE, "path": [2]},
        {"kind": 0, "pixels": changed, "mode": OLD_DIFFERENCE, "path": [3]},
    ]
    write_gimp(target, file, layers)


def write_deep(target: Path, picture: np.ndarray) -> None:
    """With 16 bits for each number. The opacity comes from a mask, and the colours are halved and doubled as light."""
    numbers = picture.astype(np.uint16) * 257
    height, width, _ = numbers.shape
    file = Gimp(12, (width, height), 0, 250, 2)
    colors, opacity = numbers[..., :3], numbers[..., 3]
    layers = [
        {"kind": 1, "pixels": with_opacity(colors, 65535).astype(">u2"), "mask": opacity.astype(">u2"), "mode": NORMAL}
    ]
    write_gimp(target, file, layers)


def write_light(target: Path, colors: np.ndarray) -> None:
    """Light as floating-point numbers. Two halves of it are added, and a white layer is multiplied with it."""
    values = colors.astype(np.float64) / 255
    light = np.where(values <= 0.04045, values / 12.92, ((values + 0.055) / 1.055) ** 2.4)
    height, width, _ = light.shape
    file = Gimp(12, (width, height), 0, 600, 2)
    half = with_opacity(light / 2, 1).astype(">f4")
    white = np.ones_like(half)
    layers = [
        {"kind": 1, "pixels": white, "mode": MULTIPLY, "spaces": (LIGHT, LIGHT), "opacity": 0.5},
        {"kind": 1, "pixels": half, "mode": ADDITION, "spaces": (LIGHT, LIGHT)},
        {"kind": 0, "pixels": half[..., :3], "mode": NORMAL, "spaces": (SCREEN, LIGHT)},
    ]
    write_gimp(target, file, layers)


def write_palette(target: Path, picture: Image.Image) -> None:
    reduced = picture.quantize(256, Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    palette = bytes(reduced.getpalette("RGB")).ljust(768, b"\0")
    pixels = np.asarray(reduced)[..., None]
    height, width, _ = pixels.shape
    file = Gimp(1, (width, height), 2, 150, 0)
    layers = [
        {"kind": 5, "pixels": np.dstack([255 - pixels, np.full_like(pixels, 100)])},  # there is no half opacity
        {"kind": 4, "pixels": pixels},
    ]
    write_gimp(target, file, layers, file.property(1, struct.pack(">I", 256) + palette))


def write_archive(target: Path, kind: str, picture: Image.Image, *, is_packed: bool) -> None:
    """Some programs pack the text at the beginning in a way that does not change it, and leave space for a length."""
    content = io.BytesIO()
    picture.save(content, "PNG", optimize=True)
    small = io.BytesIO()
    Image.new("RGB", (16, 16), "red").save(small, "PNG")
    method = zipfile.ZIP_DEFLATED if is_packed else zipfile.ZIP_STORED
    first = zipfile.ZipInfo("mimetype")
    first.extra = struct.pack("<2H16x", 1, 16) if is_packed else b""
    with zipfile.ZipFile(target, "w") as archive:
        archive.writestr(first, kind, method, 0)
        archive.writestr(zipfile.ZipInfo("preview.png"), small.getvalue(), zipfile.ZIP_DEFLATED)
        archive.writestr(zipfile.ZipInfo("mergedimage.png"), content.getvalue(), zipfile.ZIP_DEFLATED)


def write_drawing(target: Path) -> None:
    """A PDF document that says it is from Illustrator. On the first page there is nothing."""
    shapes = b"""
        0.9 0.95 1 rg 0 0 320 240 re f
        0.8 0.13 0.13 rg 40 160 66 50 re f
        0.13 0.13 0.8 rg 200 210 m 280 210 l 280 160 l h f
        0.13 0.75 0.13 rg 240 75 m 240 100 222 120 200 120 c 178 120 160 100 160 75 c 160 50 178 30 200 30 c
        222 30 240 50 240 75 c f"""
    metadata = b"<xmp:CreatorTool>Adobe Illustrator 28.0 (Windows)</xmp:CreatorTool>"
    page = b"<</Type/Page/Parent 2 0 R/MediaBox[0 0 320 240]/Resources<<>>/Contents %d 0 R>>"
    objects = [
        b"<</Type/Catalog/Pages 2 0 R/Metadata 3 0 R>>",
        b"<</Type/Pages/Count 2/Kids[4 0 R 5 0 R]>>",
        b"<</Type/Metadata/Subtype/XML/Length %d>>\nstream\n%s\nendstream" % (len(metadata), metadata),
        page % 6,
        page % 7,
        b"<</Length 0>>\nstream\n\nendstream",
        b"<</Length %d>>\nstream\n%s\nendstream" % (len(shapes), shapes),
    ]
    data = b"%PDF-1.5\n"
    places = []
    for number, content in enumerate(objects, 1):
        places.append(len(data))
        data += b"%d 0 obj\n%s\nendobj\n" % (number, content)
    table = b"".join(b"%010d 00000 n \n" % place for place in places)
    data += b"xref\n0 %d\n0000000000 65535 f \n%s" % (len(objects) + 1, table) + (
        b"trailer\n<</Size %d/Root 1 0 R>>\nstartxref\n%d\n%%%%EOF\n" % (len(objects) + 1, len(data))
    )
    target.write_bytes(data)


def main() -> None:
    picture = Image.open(FOLDER / "picture.png").convert("RGB")
    half = Image.open(FOLDER / "picture-half.png").convert("RGB")
    see_through = Image.open(FOLDER / "picture-alpha.png").convert("RGBA")
    write_groups(FOLDER / "picture-half-groups.xcf", np.asarray(half))
    write_deep(FOLDER / "picture-alpha.xcf", np.asarray(see_through))
    write_light(FOLDER / "picture-half-light.xcf", np.asarray(half))
    write_palette(FOLDER / "picture-half-palette.xcf", half)
    write_archive(FOLDER / "picture.kra", "application/x-krita", picture, is_packed=True)
    write_archive(FOLDER / "picture-alpha.ora", "image/openraster", see_through, is_packed=False)
    write_drawing(FOLDER / "picture-shapes.ai")
    for kind in ("xcf", "kra", "ora", "ai"):
        for file in sorted(FOLDER.glob(f"*.{kind}")):
            print(f"{file.name:28} {file.stat().st_size:8,} bytes")


if __name__ == "__main__":
    main()
