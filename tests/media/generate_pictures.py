"""Generates the HEIC and AVIF pictures of the test suite.

All of them look like picture.png when they are opened correctly, however they are stored: sideways, as a
mirror image, or in tiles like the photos of a phone. The files are committed, so running this script is
only needed to add or change one.

Requirements: pip install pillow pillow-heif
"""

import io
import math
import struct
from pathlib import Path

import pillow_heif
from PIL import Image, ImageCms, ImageDraw, ImageOps

FOLDER = Path(__file__).parent
SIZE = (320, 240)
TILE = 128
ORIENTATION = 0x0112


def draw_pattern() -> Image.Image:
    """Colour gradients, with shapes that show when something is turned, mirrored or shifted."""
    width, height = SIZE
    red = Image.linear_gradient("L").rotate(90).resize(SIZE)
    green = Image.linear_gradient("L").resize(SIZE)
    picture = Image.merge("RGB", (red, green, Image.new("L", SIZE, 128)))
    draw = ImageDraw.Draw(picture)
    draw.rectangle((width // 8, height // 8, width // 3, height // 3), fill=(208, 32, 32))
    draw.ellipse((width // 2, height // 2, width * 3 // 4, height * 7 // 8), fill=(32, 192, 32))
    draw.polygon(((width * 5 // 8, height // 8), (width * 7 // 8, height // 8), (width * 7 // 8, height // 3)), fill=(32, 32, 208))
    return picture


def exif_with(orientation: int) -> Image.Exif:
    exif = Image.Exif()
    exif[0x010F] = "LibreCodecs"  # maker
    exif[0x0132] = "2026:01:02 03:04:05"
    exif[ORIENTATION] = orientation
    return exif


def store_as(picture: Image.Image, orientation: int) -> Image.Image:
    """The pixels that turn into the picture when the orientation is applied."""
    inverse = {1: 1, 2: 2, 3: 3, 4: 4, 5: 5, 6: 8, 7: 7, 8: 6}[orientation]
    turned = picture.copy()
    turned.getexif()[ORIENTATION] = inverse
    return ImageOps.exif_transpose(turned)


def save_heic(picture: Image.Image, target, orientation: int = 1, **options) -> None:
    stored = store_as(picture, orientation)
    heif = pillow_heif.from_pillow(stored)
    heif.save(target, quality=90, exif=exif_with(orientation).tobytes(), **options)


# --- Phones store a photo as a grid of small pictures. pillow-heif cannot write that, so it is done here. -------------


def box(kind: str, *content: bytes) -> bytes:
    data = b"".join(content)
    return struct.pack(">I4s", len(data) + 8, kind.encode()) + data


def full_box(kind: str, version: int, flags: int, *content: bytes) -> bytes:
    return box(kind, struct.pack(">I", version << 24 | flags), *content)


def parse_boxes(data: bytes) -> dict[str, bytes]:
    """The content of the boxes in some data, by their type; of several with the same type, the first."""
    boxes: dict[str, bytes] = {}
    position = 0
    while position + 8 <= len(data):
        size, kind = struct.unpack_from(">I4s", data, position)
        boxes.setdefault(kind.decode("latin-1"), data[position + 8 : position + size])
        position += size
    return boxes


def encode_tile(tile: Image.Image) -> tuple[bytes, bytes]:
    """Returns the decoder configuration and the compressed data of a small picture."""
    buffer = io.BytesIO()
    pillow_heif.from_pillow(tile).save(buffer, quality=90)
    file = parse_boxes(buffer.getvalue())
    meta = parse_boxes(file["meta"][4:])
    properties = parse_boxes(parse_boxes(meta["iprp"])["ipco"])
    return properties["hvcC"], file["mdat"]


def write_grid(picture: Image.Image, target: Path, profile: bytes) -> None:
    """Writes a file like a phone that was held upright: stored sideways, with a profile and Exif data."""
    stored = picture.rotate(-90, expand=True)  # the file says to turn it back by 90 degrees
    columns = math.ceil(stored.width / TILE)
    rows = math.ceil(stored.height / TILE)
    canvas = Image.new("RGB", (columns * TILE, rows * TILE))
    canvas.paste(stored)
    tiles = [
        encode_tile(canvas.crop((x * TILE, y * TILE, (x + 1) * TILE, (y + 1) * TILE)))
        for y in range(rows)
        for x in range(columns)
    ]
    configuration = tiles[0][0]
    assert all(tile[0] == configuration for tile in tiles)

    grid_id = len(tiles) + 1
    exif_id = grid_id + 1
    tile_ids = range(1, grid_id)
    # The orientation in the Exif data has to be ignored: it says the same as the property of the picture.
    exif = struct.pack(">I", 6) + b"Exif\0\0" + exif_with(6).tobytes().removeprefix(b"Exif\0\0")
    grid = struct.pack(">BBBBHH", 0, 0, rows - 1, columns - 1, stored.width, stored.height)
    media = [tile[1] for tile in tiles] + [exif]

    def item(identifier: int, kind: bytes, hidden: bool) -> bytes:
        return full_box("infe", 2, int(hidden), struct.pack(">HH4s", identifier, 0, kind), b"\0")

    def reference(kind: str, source: int, targets) -> bytes:
        return box(kind, struct.pack(f">HH{len(targets)}H", source, len(targets), *targets))

    properties = [
        box("hvcC", configuration),
        full_box("ispe", 0, 0, struct.pack(">II", TILE, TILE)),
        full_box("ispe", 0, 0, struct.pack(">II", stored.width, stored.height)),
        box("colr", b"prof", profile),
        full_box("pixi", 0, 0, bytes([3, 8, 8, 8])),
        box("irot", bytes([1])),
    ]
    essential = 0x80
    associations = {identifier: [1 | essential, 2, 4] for identifier in tile_ids}
    associations[grid_id] = [3, 4, 5, 6 | essential]

    def build(media_position: int) -> bytes:
        locations = []
        position = media_position
        for identifier, data in zip([*tile_ids, exif_id], media):
            locations.append(struct.pack(">HHHHII", identifier, 0, 0, 1, position, len(data)))
            position += len(data)
        locations.append(struct.pack(">HHHHII", grid_id, 1, 0, 1, 0, len(grid)))  # the grid is inside "idat"
        meta = full_box(
            "meta",
            0,
            0,
            full_box("hdlr", 0, 0, struct.pack(">I4s12x", 0, b"pict"), b"\0"),
            full_box("pitm", 0, 0, struct.pack(">H", grid_id)),
            full_box(
                "iinf",
                0,
                0,
                struct.pack(">H", len(media) + 1),
                *(item(identifier, b"hvc1", True) for identifier in tile_ids),
                item(grid_id, b"grid", False),
                item(exif_id, b"Exif", True),
            ),
            full_box("iref", 0, 0, reference("dimg", grid_id, tile_ids), reference("cdsc", exif_id, [grid_id])),
            box(
                "iprp",
                box("ipco", *properties),
                full_box(
                    "ipma",
                    0,
                    0,
                    struct.pack(">I", len(associations)),
                    *(struct.pack(">HB", key, len(values)) + bytes(values) for key, values in associations.items()),
                ),
            ),
            box("idat", grid),
            full_box("iloc", 1, 0, struct.pack(">BBH", 0x44, 0, len(locations)), *locations),
        )
        return box("ftyp", b"heic", struct.pack(">I", 0), b"mif1heic") + meta

    header_size = len(build(0)) + 8
    target.write_bytes(build(header_size) + box("mdat", *media))


def main() -> None:
    picture = draw_pattern()
    picture.save(FOLDER / "picture.png", optimize=True)
    transparent = picture.copy()
    transparent.putalpha(Image.linear_gradient("L").resize(SIZE))
    transparent.save(FOLDER / "picture-alpha.png", optimize=True)
    profile = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()

    save_heic(picture, FOLDER / "picture.heic")
    save_heic(picture, FOLDER / "picture-sideways.heic", orientation=6)
    save_heic(picture, FOLDER / "picture-mirrored.heic", orientation=7)
    save_heic(transparent, FOLDER / "picture-alpha.heic")
    write_grid(picture, FOLDER / "picture-grid.heic", profile)
    picture.save(FOLDER / "picture.avif", quality=85)
    store_as(picture, 8).save(FOLDER / "picture-sideways.avif", quality=85, exif=exif_with(8), icc_profile=profile)
    transparent.save(FOLDER / "picture-alpha.avif", quality=85)
    for file in sorted(FOLDER.glob("picture*")):
        print(f"{file.name:24} {file.stat().st_size:8,} bytes")


if __name__ == "__main__":
    main()
