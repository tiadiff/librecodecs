"""Generates the pictures of the test suite that are neither HEIC nor AVIF: Photoshop, OpenEXR, Targa and others.

All of them look like picture.png or picture-alpha.png when they are opened correctly, however strange the way is in
which they are stored. Those that are not compressed only have half of the size. The files are committed, so running
this script is only needed to add or change one.

Most formats are written here instead of by a library, because the libraries only write the usual variants.

Requirements: pip install numpy pillow, and cjxl, which is a part of libjxl, in the search path
"""

import io
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path

import numpy as np
from PIL import Image

FOLDER = Path(__file__).parent


# --- Colours ---------------------------------------------------------------------------------------------------------


def to_light(colors: np.ndarray) -> np.ndarray:
    """The light a screen sends out for colours between 0 and 255."""
    values = colors.astype(np.float64) / 255
    return np.where(values <= 0.04045, values / 12.92, ((values + 0.055) / 1.055) ** 2.4)


def matrix_to_xyz(primaries: list[tuple[float, float]], white: tuple[float, float]) -> np.ndarray:
    columns = np.array([[x, y, 1 - x - y] for x, y in primaries]).T
    target = np.array([white[0] / white[1], 1, (1 - white[0] - white[1]) / white[1]])
    return columns * np.linalg.solve(columns, target)


def to_lab(light: np.ndarray) -> np.ndarray:
    """How bright, how red and how yellow light looks on paper, as printers measure it."""
    white = np.array([0.9642, 1.0, 0.8249])
    xyz = light @ (adapt_to_paper(matrix_to_xyz(SCREEN, DAYLIGHT))).T / white
    root = np.where(xyz > (6 / 29) ** 3, np.cbrt(xyz), xyz * (29 / 6) ** 2 / 3 + 4 / 29)
    x, y, z = root[..., 0], root[..., 1], root[..., 2]
    return np.stack([116 * y - 16, 500 * (x - y), 200 * (y - z)], axis=-1)


def adapt_to_paper(matrix: np.ndarray) -> np.ndarray:
    """Profiles describe colours as they look under warmer light than that of a screen."""
    bradford = np.array([[0.8951, 0.2664, -0.1614], [-0.7502, 1.7135, 0.0367], [0.0389, -0.0685, 1.0296]])
    before = bradford @ matrix.sum(axis=1)
    after = bradford @ np.array([0.9642, 1.0, 0.8249])
    return np.linalg.inv(bradford) @ np.diag(after / before) @ bradford @ matrix


DAYLIGHT = (0.3127, 0.3290)
SCREEN = [(0.64, 0.33), (0.30, 0.60), (0.15, 0.06)]
ADOBE_RGB = [(0.64, 0.33), (0.21, 0.71), (0.15, 0.06)]
BT_2020 = [(0.708, 0.292), (0.170, 0.797), (0.131, 0.046)]


def change_primaries(light: np.ndarray, target: list[tuple[float, float]]) -> np.ndarray:
    matrix = np.linalg.inv(matrix_to_xyz(target, DAYLIGHT)) @ matrix_to_xyz(SCREEN, DAYLIGHT)
    return light @ matrix.T


def pack_profile(device: bytes, colors: bytes, target: bytes, tags: dict[bytes, bytes]) -> bytes:
    """An ICC profile: a header, a list of what is in it, and that."""
    name = b"LibreCodecs test\0"
    tags = {
        b"desc": struct.pack(">4s4xI", b"desc", len(name)) + name + bytes(78),
        b"cprt": struct.pack(">4s4x", b"text") + b"Public domain\0",
        b"wtpt": struct.pack(">4s4x3i", b"XYZ ", 63190, 65536, 54061),
    } | tags
    directory = struct.pack(">I", len(tags))
    content = b""
    beginning = 128 + 4 + 12 * len(tags)
    for name, data in tags.items():
        directory += name + struct.pack(">II", beginning + len(content), len(data))
        content += data + bytes(-len(data) % 4)
    size = beginning + len(content)
    header = struct.pack(">I4sI4s4s4s", size, bytes(4), 0x02100000, device, colors, target)
    header += struct.pack(">6H4s", 2026, 1, 1, 0, 0, 0, b"acsp") + bytes(28) + struct.pack(">3i", 63190, 65536, 54061)
    return header.ljust(128, b"\0") + directory + content


def screen_profile(primaries: list[tuple[float, float]], gamma: float) -> bytes:
    curve = struct.pack(">4s4xIH", b"curv", 1, round(gamma * 256)) + b"\0\0"
    adapted = adapt_to_paper(matrix_to_xyz(primaries, DAYLIGHT))
    tags = {}
    for index, letter in enumerate((b"r", b"g", b"b")):
        numbers = (round(value * 65536) for value in adapted[:, index])
        tags[letter + b"XYZ"] = struct.pack(">4s4x3i", b"XYZ ", *numbers)
        tags[letter + b"TRC"] = curve
    return pack_profile(b"mntr", b"RGB ", b"XYZ ", tags)


def ink_profile() -> bytes:
    """Inks that filter light as perfectly as those of a screen would. The table has five steps for each of the four."""
    steps = np.linspace(1, 0, 5)
    cyan, magenta, yellow, black = np.meshgrid(steps, steps, steps, steps, indexing="ij")
    lab = to_lab(to_light(np.stack([cyan * black, magenta * black, yellow * black], axis=-1) * 255))
    table = np.round(lab * [2.55, 1, 1] + [0, 128, 128]).clip(0, 255).astype(np.uint8).tobytes()
    identity = struct.pack(">9i", *(65536 * int(index % 4 == 0) for index in range(9)))
    curves = bytes(range(256))
    data = struct.pack(">4s4x4B", b"mft1", 4, 3, 5, 0) + identity + 4 * curves + table + 3 * curves
    return pack_profile(b"prtr", b"CMYK", b"Lab ", {b"A2B0": data})


# --- Photoshop -------------------------------------------------------------------------------------------------------


def pack_bits(row: bytes) -> bytes:
    """Bytes that are repeated are stored once, together with their number."""
    result = bytearray()
    position = 0
    while position < len(row):
        run = 1
        while run < 128 and position + run < len(row) and row[position + run] == row[position]:
            run += 1
        if run > 1:
            result += bytes([257 - run, row[position]])
            position += run
            continue
        begin = position
        while position < len(row) and position - begin < 128:
            if position + 1 < len(row) and row[position + 1] == row[position]:
                break
            position += 1
        result += bytes([position - begin - 1]) + row[begin:position]
    return bytes(result)


def write_photoshop(
    target: Path,
    mode: int,
    channels: list[np.ndarray],
    *,
    is_large: bool = False,
    is_packed: bool = True,
    has_opacity: bool = False,
    palette: bytes = b"",
    profile: bytes = b"",
    preview: bytes = b"",
    has_picture: bool = True,
) -> None:
    """The channels have to be big-endian already. The first one after the colours can be the opacity."""
    height, width = channels[0].shape
    depth = channels[0].dtype.itemsize * 8
    header = struct.pack(">4sH6xHIIHH", b"8BPS", 2 if is_large else 1, len(channels), height, width, depth, mode)

    def resource(number: int, data: bytes) -> bytes:
        return struct.pack(">4sHHI", b"8BIM", number, 0, len(data)) + data + bytes(len(data) % 2)

    resources = resource(1005, struct.pack(">IHHIHH", 72 << 16, 1, 1, 72 << 16, 1, 1))
    if preview:
        resources += resource(1036, struct.pack(">6IHH", 1, 160, 120, 480, 57600, len(preview), 24, 1) + preview)
    if profile:
        resources += resource(1039, profile)
    resources += resource(1057, struct.pack(">IBII", 1, has_picture, 0, 0))

    size = ">Q" if is_large else ">I"
    layers = b""
    if has_opacity:  # which only shows in the number of layers, of which there is one without a single pixel
        layer = struct.pack(">4iH", 0, 0, 0, 0, 0) + b"8BIMnorm" + bytes([255, 0, 0, 0]) + struct.pack(">III", 0, 0, 0)
        information = struct.pack(">h", -1) + layer + bytes(2)
        if depth == 8:
            layers = struct.pack(size, len(information)) + information + bytes(4)
        else:
            block = b"8BIM" + b"Lr16" + struct.pack(size, len(information)) + information
            layers = struct.pack(size, 0) + bytes(4) + block
            layers += bytes(-len(layers) % 4)

    data = header + struct.pack(">I", len(palette)) + palette
    data += struct.pack(">I", len(resources)) + resources + struct.pack(size, len(layers)) + layers
    rows = [row.tobytes() for channel in channels for row in channel]
    if is_packed:
        packed = [pack_bits(row) for row in rows]
        lengths = struct.pack(f">{len(packed)}{'I' if is_large else 'H'}", *map(len, packed))
        data += struct.pack(">H", 1) + lengths + b"".join(packed)
    else:
        data += struct.pack(">H", 0) + b"".join(rows)
    target.write_bytes(data)


def on_paper(colors: np.ndarray, opacity: np.ndarray) -> np.ndarray:
    """What Photoshop stores of a picture that is not opaque."""
    share = opacity[..., None] / 255
    return np.round(colors * share + 255 * (1 - share)).astype(np.uint8)


# --- OpenEXR and Radiance --------------------------------------------------------------------------------------------


def exr_attribute(name: str, kind: str, value: bytes) -> bytes:
    return name.encode() + b"\0" + kind.encode() + b"\0" + struct.pack("<I", len(value)) + value


def write_openexr(target: Path, parts: list[dict]) -> None:
    """Every part has a name, its channels by name, and may have a window and chromaticities."""
    has_parts = len(parts) > 1
    headers = b""
    contents = []
    for part in parts:
        channels = dict(sorted(part["channels"].items()))
        height, width = next(iter(channels.values())).shape
        left, top = part.get("position", (0, 0))
        whole = part.get("size", (width, height))
        listed = b""
        for name, values in channels.items():
            kind = {"float16": 1, "float32": 2}[values.dtype.name]
            listed += name.encode() + b"\0" + struct.pack("<IB3xII", kind, 0, 1, 1)
        header = exr_attribute("channels", "chlist", listed + b"\0")
        if "chromaticities" in part:
            header += exr_attribute("chromaticities", "chromaticities", struct.pack("<8f", *part["chromaticities"]))
        header += exr_attribute("compression", "compression", b"\x03")  # ZIP, 16 rows at a time
        header += exr_attribute(
            "dataWindow", "box2i", struct.pack("<4i", left, top, left + width - 1, top + height - 1)
        )
        header += exr_attribute("displayWindow", "box2i", struct.pack("<4i", 0, 0, whole[0] - 1, whole[1] - 1))
        header += exr_attribute("lineOrder", "lineOrder", b"\0")
        header += exr_attribute("pixelAspectRatio", "float", struct.pack("<f", 1))
        header += exr_attribute("screenWindowCenter", "v2f", struct.pack("<2f", 0, 0))
        header += exr_attribute("screenWindowWidth", "float", struct.pack("<f", 1))
        blocks = []
        for first in range(0, height, 16):
            rows = range(first, min(height, first + 16))
            raw = b"".join(values[row].tobytes() for row in rows for values in channels.values())
            shuffled = np.frombuffer(raw[0::2] + raw[1::2], dtype=np.uint8).astype(np.int16)
            shuffled[1:] = (shuffled[1:] - shuffled[:-1] + 128) & 255
            packed = zlib.compress(shuffled.astype(np.uint8).tobytes(), 9)
            blocks.append((top + first, packed if len(packed) < len(raw) else raw))
        if has_parts:
            header += exr_attribute("name", "string", part["name"].encode())
            header += exr_attribute("type", "string", b"scanlineimage")
            header += exr_attribute("chunkCount", "int", struct.pack("<i", len(blocks)))
        headers += header + b"\0"
        contents.append(blocks)
    data = struct.pack("<II", 20000630, 2 | (0x1000 if has_parts else 0)) + headers + (b"\0" if has_parts else b"")
    position = len(data) + 8 * sum(map(len, contents))
    tables = b""
    chunks = b""
    for number, blocks in enumerate(contents):
        for row, packed in blocks:
            tables += struct.pack("<Q", position + len(chunks))
            chunks += (struct.pack("<i", number) if has_parts else b"") + struct.pack("<iI", row, len(packed)) + packed
    target.write_bytes(data + tables + chunks)


def write_radiance(target: Path, light: np.ndarray) -> None:
    """Three colours share an exponent. The four numbers of a row are packed one after the other."""
    height, width, _ = light.shape
    mantissa, exponent = np.frexp(light.max(axis=2))
    scale = np.where(light.max(axis=2) > 1e-32, mantissa * 256 / np.maximum(light.max(axis=2), 1e-32), 0)
    pixels = np.dstack([light * scale[..., None], np.where(scale > 0, exponent + 128, 0)]).astype(np.uint8)
    data = f"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y {height} +X {width}\n".encode()
    for row in pixels:
        data += struct.pack(">BBH", 2, 2, width)
        for channel in row.T:
            position = 0
            while position < width:
                run = 1
                while run < 127 and position + run < width and channel[position + run] == channel[position]:
                    run += 1
                if run > 2:
                    data += bytes([128 + run, channel[position]])
                    position += run
                    continue
                begin = position
                while position < width and position - begin < 128:
                    if position + 2 < width and channel[position] == channel[position + 1] == channel[position + 2]:
                        break
                    position += 1
                data += bytes([position - begin]) + channel[begin:position].tobytes()
    target.write_bytes(data)


# --- Older and simpler ones ------------------------------------------------------------------------------------------


def write_targa(target: Path, pixels: np.ndarray, descriptor: int) -> None:
    """Rows from bottom to top, as most programs write them, with runs of equal pixels packed."""
    height, width, size = pixels.shape
    data = struct.pack("<3B5x4H2B", 0, 0, 10, 0, 0, width, height, 8 * size, descriptor)
    for row in pixels[::-1]:
        position = 0
        while position < width:
            run = 1
            while run < 128 and position + run < width and np.array_equal(row[position + run], row[position]):
                run += 1
            data += bytes([127 + run if run > 1 else 0]) + row[position].tobytes()
            position += run
    target.write_bytes(data)


def write_qoi(target: Path, pixels: np.ndarray) -> None:
    height, width, channels = pixels.shape
    data = bytearray(struct.pack(">4sIIBB", b"qoif", width, height, channels, 0))
    seen = [(0, 0, 0, 0)] * 64
    previous = (0, 0, 0, 255)
    run = 0
    for values in pixels.reshape(-1, channels).tolist():
        pixel = tuple(values) if channels == 4 else (*values, 255)
        if pixel == previous:
            run += 1
            if run == 62:
                data.append(0xC0 | run - 1)
                run = 0
            continue
        if run:
            data.append(0xC0 | run - 1)
            run = 0
        place = (pixel[0] * 3 + pixel[1] * 5 + pixel[2] * 7 + pixel[3] * 11) % 64
        red, green, blue = ((pixel[i] - previous[i] + 128) % 256 - 128 for i in range(3))
        if seen[place] == pixel:
            data.append(place)
        elif pixel[3] != previous[3]:
            data += bytes([0xFF, *pixel])
        elif all(-2 <= difference <= 1 for difference in (red, green, blue)):
            data.append(0x40 | red + 2 << 4 | green + 2 << 2 | blue + 2)
        elif -32 <= green <= 31 and -8 <= red - green <= 7 and -8 <= blue - green <= 7:
            data += bytes([0x80 | green + 32, red - green + 8 << 4 | blue - green + 8])
        else:
            data += bytes([0xFE, *pixel[:3]])
        seen[place] = pixel
        previous = pixel
    if run:
        data.append(0xC0 | run - 1)
    target.write_bytes(data + bytes([0, 0, 0, 0, 0, 0, 0, 1]))


def write_dpx(target: Path, values: np.ndarray, transfer: int) -> None:
    """Three numbers of 10 bits in every 32."""
    height, width, _ = values.shape
    header = bytearray(b"\xff" * 2048)
    struct.pack_into(">4sI8sII", header, 0, b"SDPX", 2048, b"V2.0\0\0\0\0", 2048 + 4 * width * height, 1)
    header[36:160] = bytes(124)  # its name
    struct.pack_into(">HHII", header, 768, 0, 1, width, height)
    struct.pack_into(">BBBBHHIII", header, 800, 50, transfer, transfer, 10, 1, 0, 2048, 0, 0)
    struct.pack_into(">II", header, 1628, 1, 1)  # the shape of a pixel
    words = values[..., 0].astype(np.uint32) << 22 | values[..., 1].astype(np.uint32) << 12
    words |= values[..., 2].astype(np.uint32) << 2
    target.write_bytes(bytes(header) + words.astype(">u4").tobytes())


def write_sun_raster(target: Path, pixels: np.ndarray) -> None:
    height, width, _ = pixels.shape
    raw = b"".join(row.tobytes() + bytes(width * 3 % 2) for row in pixels[..., ::-1])
    packed = bytearray()
    position = 0
    while position < len(raw):
        run = 1
        while run < 256 and position + run < len(raw) and raw[position + run] == raw[position]:
            run += 1
        if run > 2 or raw[position] == 0x80:
            packed += bytes([0x80, run - 1, raw[position]]) if run > 1 else bytes([0x80, 0])
        else:
            packed += raw[position : position + run]
        position += run
    target.write_bytes(struct.pack(">8I", 0x59A66A95, width, height, 24, len(packed), 2, 0, 0) + packed)


def write_jpeg_2000(target: Path, picture: Image.Image, profile: bytes) -> None:
    """Pillow only writes files that say that the colours are sRGB."""

    def box(kind: bytes, content: bytes) -> bytes:
        return struct.pack(">I4s", len(content) + 8, kind) + content

    buffer = io.BytesIO()
    picture.save(buffer, "JPEG2000", no_jp2=True, irreversible=True, quality_mode="dB", quality_layers=[44])
    size = struct.pack(">IIHBBBB", picture.height, picture.width, 3, 7, 7, 0, 0)
    target.write_bytes(
        box(b"jP  ", b"\r\n\x87\n")
        + box(b"ftyp", b"jp2 \0\0\0\0jp2 ")
        + box(b"jp2h", box(b"ihdr", size) + box(b"colr", bytes([2, 0, 0]) + profile))
        + box(b"jp2c", buffer.getvalue())
    )


def write_jpeg_xl(target: Path, picture: Image.Image, *options: str, **information) -> None:
    with tempfile.TemporaryDirectory() as folder:
        source = Path(folder) / "picture.png"
        picture.save(source, **information)
        subprocess.run(["cjxl", str(source), str(target), "--quiet", *options], check=True)


def write_bright_jpeg_xl(target: Path, light: np.ndarray) -> None:
    """For a screen with high dynamic range, on which white paper has 203 candelas per square metre."""
    share = np.clip(change_primaries(light, BT_2020), 0, None) * 203 / 10000
    power = share ** (2610 / 16384)
    signal = ((3424 / 4096 + 2413 / 128 * power) / (1 + 2392 / 128 * power)) ** (2523 / 32)
    height, width, _ = light.shape
    with tempfile.TemporaryDirectory() as folder:
        source = Path(folder) / "picture.ppm"
        numbers = np.round(signal * 65535).astype(">u2")
        source.write_bytes(f"P6 {width} {height} 65535\n".encode() + numbers.tobytes())
        colors = "color_space=RGB_D65_202_Rel_PeQ"
        subprocess.run(["cjxl", str(source), str(target), "--quiet", "--distance=0.5", "-x", colors], check=True)


# --- The pictures ----------------------------------------------------------------------------------------------------


def main() -> None:
    picture = Image.open(FOLDER / "picture.png").convert("RGB")
    colors = np.asarray(picture)
    see_through = Image.open(FOLDER / "picture-alpha.png").convert("RGBA")
    opacity = np.asarray(see_through)[..., 3]
    half_picture = picture.resize((160, 120), Image.BOX)
    half_picture.save(FOLDER / "picture-half.png", optimize=True)
    half = np.asarray(half_picture)
    light = to_light(colors)

    # Adobe RGB is what cameras offer besides sRGB.
    adobe_rgb = screen_profile(ADOBE_RGB, 2.2)
    wide = np.round(np.clip(change_primaries(light, ADOBE_RGB), 0, 1) ** (1 / 2.2) * 255).astype(np.uint8)
    wide_picture = Image.fromarray(wide)

    exif = Image.Exif()
    exif[0x010F] = "LibreCodecs"  # maker
    write_jpeg_xl(FOLDER / "picture.jxl", picture, "--distance=0.5", exif=exif)
    write_jpeg_xl(FOLDER / "picture-alpha.jxl", see_through, "--distance=0")
    write_jpeg_xl(FOLDER / "picture-wide.jxl", wide_picture, "--distance=0.5", icc_profile=adobe_rgb)
    write_bright_jpeg_xl(FOLDER / "picture-hdr.jxl", light)

    def planes(pixels: np.ndarray) -> list[np.ndarray]:
        return [pixels[..., index] for index in range(pixels.shape[2])]

    paper = on_paper(colors, opacity)
    deep = [(channel.astype(np.uint16) * 257).astype(">u2") for channel in [*planes(paper), opacity]]
    preview = io.BytesIO()
    half_picture.save(preview, "JPEG", quality=95, subsampling=0)
    nothing = np.full(opacity.shape, 255, dtype=np.uint8)
    write_photoshop(FOLDER / "picture.psd", 3, planes(wide), profile=adobe_rgb)
    write_photoshop(FOLDER / "picture-alpha.psd", 3, [*planes(paper), opacity], has_opacity=True)
    write_photoshop(FOLDER / "picture-alpha.psb", 3, deep, is_large=True, has_opacity=True)
    inks = [*planes(colors), nothing]  # stored the other way round: 255 stands for no ink
    write_photoshop(FOLDER / "picture-ink.psd", 4, inks, profile=ink_profile())
    lab = np.round(to_lab(light) * [2.55, 1, 1] + [0, 128, 128]).clip(0, 255).astype(np.uint8)
    write_photoshop(FOLDER / "picture-lab.psd", 9, planes(lab))
    write_photoshop(FOLDER / "picture-missing.psd", 3, [nothing] * 3, preview=preview.getvalue(), has_picture=False)

    # The finished picture is in the second part, together with one of its lights, which is not to be shown.
    share = opacity[..., None] / 255
    premultiplied = (light * share).astype(np.float16)
    layers = {f"Scene.Combined.{letter}": premultiplied[..., index] for index, letter in enumerate("RGB")}
    layers["Scene.Combined.A"] = share[..., 0].astype(np.float16)
    layers |= {f"Scene.Emit.{letter}": premultiplied[..., 0] for letter in "RGB"}
    distance = {"Scene.Depth.Z": np.full(opacity.shape, 3, dtype=np.float32)}
    write_openexr(
        FOLDER / "picture-alpha.exr",
        [{"name": "Scene.Depth", "channels": distance}, {"name": "Scene.Combined", "channels": layers}],
    )
    film = change_primaries(light, BT_2020).astype(np.float16)
    channels = {letter: film[..., index] for index, letter in enumerate("RGB")}
    chromaticities = [number for place in [*BT_2020, DAYLIGHT] for number in place]
    write_openexr(FOLDER / "picture.exr", [{"channels": channels, "chromaticities": chromaticities}])
    write_radiance(FOLDER / "picture.hdr", light)

    write_qoi(FOLDER / "picture-alpha.qoi", np.asarray(see_through))
    picture.save(FOLDER / "picture.pcx")
    picture.save(FOLDER / "picture.j2k", "JPEG2000", quality_mode="dB", quality_layers=[44])
    write_jpeg_2000(FOLDER / "picture-wide.jp2", wide_picture, adobe_rgb)

    # From here on, nothing is compressed, or not well.
    write_targa(FOLDER / "picture-half.tga", np.dstack([half[..., ::-1], np.zeros(half.shape[:2], np.uint8)]), 0)
    write_sun_raster(FOLDER / "picture-half.ras", half)
    half_picture.save(FOLDER / "picture-half.ppm")
    half_picture.save(FOLDER / "picture-half.sgi")
    density = np.log10(to_light(half) * (1 - 10 ** ((95 - 685) * 0.002 / 0.6)) + 10 ** ((95 - 685) * 0.002 / 0.6))
    write_dpx(FOLDER / "picture-half.dpx", np.round(685 + density * 0.6 / 0.002).clip(0, 1023), 1)
    grey = np.asarray(half_picture.convert("L")).astype(np.float64)
    values = to_light(grey).astype("<f4")[::-1]
    (FOLDER / "picture-half.pfm").write_bytes(b"Pf\n160 120\n-1.0\n" + values.tobytes())
    for file in sorted(FOLDER.glob("picture*")):
        print(f"{file.name:24} {file.stat().st_size:8,} bytes")


if __name__ == "__main__":
    main()
