"""Generates the raw photos of the test suite, as cameras and phones write them.

All of them look like picture.png, or picture-half.png when nothing in them is compressed much. Most of them hold a
finished photo next to what the sensor has seen, which is black then, so that nobody can mix them up. The others only
have what the sensor has seen. The files are committed, so running this script is only needed to add or change one.

Nothing in them comes from a real camera. The formats are written here, because no library does that.

Requirements: pip install numpy pillow, and cjxl, which is a part of libjxl, in the search path
"""

import io
import re
import struct
import subprocess
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

from generate_other_pictures import (
    ADOBE_RGB,
    DAYLIGHT,
    SCREEN,
    adapt_to_paper,
    change_primaries,
    matrix_to_xyz,
    screen_profile,
    to_light,
)

FOLDER = Path(__file__).parent
PHONE_SCREEN = [(0.680, 0.320), (0.265, 0.690), (0.150, 0.060)]
WHITE_PAPER = np.array([0.9642, 1.0, 0.8249])

BYTE, TEXT, SHORT, LONG, RATIO, UNDEFINED, SIGNED_RATIO, FLOAT, DOUBLE = 1, 2, 3, 4, 5, 7, 10, 11, 12
CODES = {BYTE: "B", SHORT: "H", LONG: "I", UNDEFINED: "B", FLOAT: "f", DOUBLE: "d"}

JPEG, LOSSLESS_JPEG, VC5, JPEG_XL = 6, 7, 9, 52546
MOSAIC, LINEAR = 32803, 34892
PHOTO_OF_THE_SAME, MASK = 1, 65540


# --- TIFF files ------------------------------------------------------------------------------------------------------


class Place:
    """Stands for where something is in the file: some data, or another directory."""

    def __init__(self, target):
        self.target = target


class TiffFile:
    """Puts a file together from directories. These map the numbers of properties to their type and values."""

    def __init__(self, order: str, magic: bytes = b"", header: bytes = b""):
        self.order = order
        self.magic = magic or struct.pack(order + "H", 42)
        self.header = header
        self.places: dict[int, int] = {}

    def pack(self, kind: int, values) -> bytes:
        if kind == TEXT:
            return values.encode() + b"\0"
        if kind in (RATIO, SIGNED_RATIO):
            numbers = [part for value in values for part in (round(value * 1_000_000), 1_000_000)]
            return struct.pack(f"{self.order}{len(numbers)}{'I' if kind == RATIO else 'i'}", *numbers)
        if isinstance(values, bytes):
            return values
        numbers = [self.places.get(id(value.target), 0) if isinstance(value, Place) else value for value in values]
        return struct.pack(f"{self.order}{len(numbers)}{CODES[kind]}", *numbers)

    def collect(self, directory: dict, directories: list, blocks: list) -> None:
        directories.append(directory)
        for _, values in directory.values():
            for value in values if isinstance(values, list) else []:
                if isinstance(value, Place) and isinstance(value.target, dict):
                    self.collect(value.target, directories, blocks)
                elif isinstance(value, Place):
                    blocks.append(value.target)

    def pack_directory(self, directory: dict, place: int, following: int) -> bytes:
        entries = b""
        values_place = place + 2 + 12 * len(directory) + 4
        values = b""
        for tag, (kind, content) in sorted(directory.items()):
            data = self.pack(kind, content)
            size = struct.calcsize("=" + CODES[kind]) if kind in CODES else 1 if kind == TEXT else 8
            if len(data) <= 4:
                field = data.ljust(4, b"\0")
            else:
                field = struct.pack(self.order + "I", values_place + len(values))
                values += data + b"\0" * (len(data) % 2)
            entries += struct.pack(self.order + "HHI", tag, kind, len(data) // size) + field
        count = struct.pack(self.order + "H", len(directory))
        return count + entries + struct.pack(self.order + "I", following) + values

    def write(self, chain: list[dict]) -> bytes:
        directories: list[dict] = []
        blocks: list[bytes] = []
        for directory in chain:
            self.collect(directory, directories, blocks)
        first = 8 + len(self.header)
        for _ in range(2):  # The first time, it is only found out where everything will be.
            content = b""
            for directory in directories:
                self.places[id(directory)] = first + len(content)
                index = next((i for i, member in enumerate(chain) if member is directory), len(chain))
                following = self.places.get(id(chain[index + 1]), 0) if index + 1 < len(chain) else 0
                content += self.pack_directory(directory, first + len(content), following)
            for block in blocks:
                self.places[id(block)] = first + len(content)
                content += block + b"\0" * (len(block) % 2)
        mark = b"II" if self.order == "<" else b"MM"
        return mark + self.magic + struct.pack(self.order + "I", first) + self.header + content


# --- Compression -----------------------------------------------------------------------------------------------------


def encode_jpeg(picture: Image.Image, **options) -> bytes:
    buffer = io.BytesIO()
    picture.save(buffer, "JPEG", quality=95, subsampling=0, **options)
    return buffer.getvalue()


def encode_lossless_jpeg(samples: np.ndarray, bits: int) -> bytes:
    """The kind of JPEG in which cameras store numbers: rows of pixels with several channels each."""
    height, width, channels = samples.shape
    values = samples.astype(np.int64)
    guesses = np.empty_like(values)
    guesses[:, 1:] = values[:, :-1]
    guesses[1:, 0] = values[:-1, 0]
    guesses[0, 0] = 1 << (bits - 1)
    stream = []
    for difference in (values - guesses).reshape(-1).tolist():
        size = abs(difference).bit_length()
        stream.append(f"{size:05b}")  # All 17 sizes have a code of five bits.
        if size:
            stream.append(f"{difference if difference > 0 else difference + (1 << size) - 1:0{size}b}")
    text = "".join(stream)
    text += "1" * (-len(text) % 8)
    data = int(text, 2).to_bytes(len(text) // 8, "big").replace(b"\xff", b"\xff\0")
    table = b"\0" + bytes([0, 0, 0, 0, 17] + [0] * 11) + bytes(range(17))
    frame = struct.pack(">BHHB", bits, height, width, channels)
    frame += b"".join(bytes([i, 0x11, 0]) for i in range(channels))
    scan = bytes([channels]) + b"".join(bytes([i, 0]) for i in range(channels)) + bytes([1, 0, 0])
    segments = [(0xC4, table), (0xC3, frame), (0xDA, scan)]
    header = b"".join(struct.pack(">BBH", 0xFF, marker, len(content) + 2) + content for marker, content in segments)
    return b"\xff\xd8" + header + data + b"\xff\xd9"


def encode_jpeg_xl(samples: np.ndarray, *options: str) -> bytes:
    """Numbers with 16 bits, which are declared to be proportional to light."""
    height, width, channels = samples.shape
    kind, colors = (b"P5", "Gra_D65_Rel_Lin") if channels == 1 else (b"P6", "RGB_D65_SRG_Rel_Lin")
    with tempfile.TemporaryDirectory() as folder:
        source, target = Path(folder) / "samples.pnm", Path(folder) / "samples.jxl"
        source.write_bytes(kind + f"\n{width} {height}\n65535\n".encode() + samples.astype(">u2").tobytes())
        command = ["cjxl", str(source), str(target), "--quiet", "-x", f"color_space={colors}", *options]
        subprocess.run(command, check=True)
        return target.read_bytes()


def split_in_waves(numbers: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """The sum of two neighbours in every row, and by how much their difference is not what the others suggest."""
    first, second = numbers[:, 0::2], numbers[:, 1::2]
    sums = first + second
    expected = np.empty_like(sums)
    expected[:, 1:-1] = (sums[:, :-2] - sums[:, 2:] + 4) >> 3
    expected[:, 0] = (3 * sums[:, 0] - 4 * sums[:, 1] + sums[:, 2] + 4) >> 3
    expected[:, -1] = (-3 * sums[:, -1] + 4 * sums[:, -2] - sums[:, -3] + 4) >> 3
    return sums, first - second - expected


class Vc5Writer:
    """What cameras of GoPro use. What the bits stand for is only written down in the decoder."""

    def __init__(self):
        source = (FOLDER / "../../src/image/vc5.cpp").read_text(encoding="utf-8")
        table = re.search(r"kCodes\[\] = \{(.*?)\n\};", source, re.DOTALL).group(1)
        self.numbers, self.zeros, place = {}, {}, 0
        for entry in re.findall(r"\{([\d, ]+)\}", table):
            length, number, zeros = (*map(int, entry.split(",")), 0, 0)[:3]
            code = f"{place >> (26 - length):0{length}b}"
            place += 1 << (26 - length)
            if number:
                self.numbers[number] = code
            else:
                self.zeros[zeros] = code
        magnitudes = np.arange(256)
        self.meanings = magnitudes + (magnitudes**3 * 768 / 255**3).astype(int)

    def write_numbers(self, numbers: np.ndarray, factor: int) -> bytes:
        wanted = np.abs(numbers.reshape(-1)) / factor
        above = np.clip(np.searchsorted(self.meanings, wanted), 1, 255)
        closer = np.where(wanted - self.meanings[above - 1] < self.meanings[above] - wanted, above - 1, above)
        text, zeros = [], 0

        def write_zeros() -> None:
            nonlocal zeros
            for run in sorted((run for run in self.zeros if run), reverse=True):
                text.append(self.zeros[run] * (zeros // run))
                zeros %= run

        for number, sign in zip(closer.tolist(), (numbers.reshape(-1) < 0).tolist(), strict=True):
            if number == 0:
                zeros += 1
                continue
            write_zeros()
            text.append(self.numbers[number] + ("1" if sign else "0"))
        write_zeros()
        text.append(self.zeros[0])  # the end
        return self.to_words("".join(text))

    @staticmethod
    def to_words(text: str) -> bytes:
        text += "0" * (-len(text) % 32)
        return int(text, 2).to_bytes(len(text) // 8, "big")

    def write(self, mosaic: np.ndarray, factor: int) -> bytes:
        """Takes numbers from 0 to 1, with red in the first row and column."""
        height, width = mosaic.shape
        steps = np.round(4095 * np.log(mosaic * 112 + 1) / np.log(113)).astype(int)
        red, green1, green2, blue = steps[0::2, 0::2], steps[0::2, 1::2], steps[1::2, 0::2], steps[1::2, 1::2]
        green = (green1 + green2) >> 1
        channels = [green, ((red - green) >> 1) + 2048, ((blue - green) >> 1) + 2048, ((green1 - green2) >> 1) + 2048]
        stream = b"VC-5"

        def tell(tag: int, value: int) -> None:
            nonlocal stream
            stream += struct.pack(">hH", tag, value)

        def store(band: int, data: bytes) -> None:
            tell(-0x2000, 0)  # that a part begins, which nobody has to know
            tell(-0x6000 - (len(data) // 4 >> 16), len(data) // 4 & 0xFFFF)
            nonlocal stream
            stream += data

        for tag, value in [(12, 4), (20, width), (21, height), (84, 4), (106, 2), (107, 2), (108, 1), (102, 12)]:
            tell(tag, value)
        tell(109, 0x2800)  # The two smaller sizes are stored with a quarter of the brightness.
        tell(-0x4004, 2)  # something that has to be skipped
        stream += b"\0" * 8
        for number, numbers in enumerate(channels):
            bands = []
            for level in range(3):
                numbers = np.pad(numbers, ((0, numbers.shape[0] % 2), (0, numbers.shape[1] % 2)), mode="edge")
                sums, across = split_in_waves(numbers >> (2 if level else 0))
                numbers, down = (part.T for part in split_in_waves(sums.T))
                across, both = (part.T for part in split_in_waves(across.T))
                bands = [across, down, both, *bands]
            tell(62, number)
            tell(48, 0)
            tell(35, 16)
            store(0, numbers.astype(">u2").tobytes() + b"\0\0" * (numbers.size % 2))
            for band, differences in enumerate(bands, 1):
                tell(48, band)
                tell(53, factor)
                store(band, self.write_numbers(differences, factor))
        return stream


def pack_bits(samples: np.ndarray, bits: int) -> bytes:
    """Numbers one after the other without a gap. Every row begins with a new byte."""
    rows = []
    for row in samples.tolist():
        text = "".join(f"{value:0{bits}b}" for value in row)
        text += "0" * (-len(text) % 8)
        rows.append(int(text, 2).to_bytes(len(text) // 8, "big"))
    return b"".join(rows)


# --- What is in the files --------------------------------------------------------------------------------------------


def store_as(picture: Image.Image, orientation: int) -> Image.Image:
    """The pixels that turn into the picture when the orientation is applied."""
    inverse = {1: None, 3: Image.Transpose.ROTATE_180, 6: Image.Transpose.ROTATE_90, 8: Image.Transpose.ROTATE_270}
    return picture.transpose(inverse[orientation]) if inverse[orientation] is not None else picture


def about_the_shot() -> dict:
    return {
        33434: (RATIO, [0.01]),  # seconds
        34855: (SHORT, [200]),  # ISO
        36867: (TEXT, "2026:01:02 03:04:05"),
        37500: (UNDEFINED, b"LibreCodecs\0 only knows what this is"),
    }


def about_the_photo(orientation: int, exif: dict | None = None) -> dict:
    photo = {
        271: (TEXT, "LibreCodecs"),
        272: (TEXT, "Camera"),
        274: (SHORT, [orientation]),
        306: (TEXT, "2026:01:02 03:04:05"),
    }
    return photo | ({34665: (LONG, [Place(exif)])} if exif else {})


def finished_photo(data: bytes, size: tuple[int, int], kind: int = PHOTO_OF_THE_SAME) -> dict:
    return {
        254: (LONG, [kind]),
        256: (LONG, [size[0]]),
        257: (LONG, [size[1]]),
        258: (SHORT, [8, 8, 8]),
        259: (SHORT, [LOSSLESS_JPEG]),  # DNG has the same number for both kinds
        262: (SHORT, [6]),
        273: (LONG, [Place(data)]),
        277: (SHORT, [3]),
        278: (LONG, [size[1]]),
        279: (LONG, [len(data)]),
    }


def seen_by_the_sensor(size: tuple[int, int], channels: int, bits: int, compression: int) -> dict:
    return {
        254: (LONG, [0]),
        256: (LONG, [size[0]]),
        257: (LONG, [size[1]]),
        258: (SHORT, [bits] * channels),
        259: (SHORT, [compression]),
        262: (SHORT, [LINEAR if channels == 3 else MOSAIC]),
        277: (SHORT, [channels]),
        284: (SHORT, [1]),
    }


def dng_version(oldest: tuple[int, int]) -> dict:
    return {
        50706: (BYTE, [1, 7, 0, 0]),
        50707: (BYTE, [*oldest, 0, 0]),
        50708: (TEXT, "LibreCodecs Camera"),
    }


def camera_colors(neutral: tuple[float, float, float], calibrated: bool = False) -> dict:
    """A camera whose colours are those of a screen, apart from how sensitive it is to each of them."""
    to_eye = matrix_to_xyz(SCREEN, DAYLIGHT)
    from_eye = np.diag(neutral) @ np.linalg.inv(to_eye)
    colors = {
        50721: (SIGNED_RATIO, from_eye.reshape(-1).tolist()),
        50728: (RATIO, list(neutral)),
        50778: (SHORT, [21]),
        50940: (FLOAT, [0, 0, 0.5, 0.5, 1, 1]),  # nothing is made brighter
    }
    if calibrated:
        forward = adapt_to_paper(to_eye)
        assert np.allclose(forward.sum(axis=1), WHITE_PAPER, atol=2e-3)
        colors[50964] = (SIGNED_RATIO, forward.reshape(-1).tolist())
    return colors


def mosaic_of(light: np.ndarray, pattern: tuple[int, int, int, int], neutral) -> np.ndarray:
    seen = light * np.array(neutral)
    mosaic = np.empty(light.shape[:2])
    for i, color in enumerate(pattern):
        mosaic[i // 2 :: 2, i % 2 :: 2] = seen[i // 2 :: 2, i % 2 :: 2, color]
    return mosaic


def gain_map(area: tuple[int, int, int, int], gains: np.ndarray) -> bytes:
    """Says how much brighter every place has to become. Everything in it has the highest byte first."""
    rows, columns = gains.shape
    content = struct.pack(">10I", *area, 0, 1, 1, 1, rows, columns)
    content += struct.pack(">4d", 1 / (rows - 1), 1 / (columns - 1), 0, 0)
    content += struct.pack(">I", 1) + gains.astype(">f4").tobytes()
    return struct.pack(">5I", 1, 9, 0x01030000, 1, len(content)) + content


# --- The files -------------------------------------------------------------------------------------------------------


def write_phone_photo(target: Path, picture: Image.Image) -> None:
    """Like an iPhone: the newest version of DNG, on its side, in the colours of its screen, and with the sky apart."""
    wide = to_numbers(change_primaries(to_light(np.asarray(picture)), PHONE_SCREEN))
    stored = store_as(Image.fromarray(wide), 6)
    photo = encode_jpeg(stored, icc_profile=screen_profile(PHONE_SCREEN, 2.2))
    black = encode_jpeg_xl(np.zeros((stored.height, stored.width, 3), np.uint16), "--distance=1")
    sensor = seen_by_the_sensor(stored.size, 3, 10, JPEG_XL) | {
        322: (LONG, [stored.width]),
        323: (LONG, [stored.height]),
        324: (LONG, [Place(black)]),
        325: (LONG, [len(black)]),
    }
    sky = encode_jpeg(Image.new("RGB", stored.size, "white"))
    first = finished_photo(photo, stored.size) | about_the_photo(6, about_the_shot()) | dng_version((1, 7))
    first |= camera_colors((1, 1, 1)) | {330: (LONG, [Place(sensor), Place(finished_photo(sky, stored.size, MASK))])}
    file = TiffFile(">", header=b"APPLEDNG\0\0")
    target.write_bytes(file.write([first]))


def write_large_phone_photo(target: Path, picture: Image.Image) -> None:
    """The finished photo only has a quarter of the pixels, but the file says how bright every part has to be."""
    large = picture.resize((2 * picture.width, 2 * picture.height), Image.Resampling.BICUBIC)
    light = to_light(np.asarray(large))
    # The left half is stored darker, and the map makes up for that.
    columns, steps = 17, 3
    gains = np.linspace(4, 1, columns)
    place = (np.arange(large.width) + 0.5) / large.width * (columns - 1)
    stored = light / np.interp(place, np.arange(columns), gains)[None, :, None]
    tile = 256
    canvas = np.zeros((-(-large.height // tile) * tile, -(-large.width // tile) * tile, 3), np.uint16)
    canvas[: large.height, : large.width] = np.round(stored * 65535)
    tiles = [
        encode_jpeg_xl(canvas[y : y + tile, x : x + tile], "--distance=0.3")
        for y in range(0, canvas.shape[0], tile)
        for x in range(0, canvas.shape[1], tile)
    ]
    table = np.repeat(gains[None, :, None], steps, axis=2).astype("<f4")
    tones = struct.pack("<2I4dI5f", 1, columns, 1, 1 / (columns - 1), 0, 0, steps, *[0.2] * 5) + table.tobytes()
    sensor = seen_by_the_sensor(large.size, 3, 16, JPEG_XL) | {
        322: (LONG, [tile]),
        323: (LONG, [tile]),
        324: (LONG, [Place(data) for data in tiles]),
        325: (LONG, [len(data) for data in tiles]),
        52525: (UNDEFINED, tones),
    }
    first = finished_photo(encode_jpeg(picture), picture.size) | about_the_photo(1, about_the_shot())
    first |= dng_version((1, 7)) | camera_colors((1, 1, 1)) | {330: (LONG, [Place(sensor)])}
    target.write_bytes(TiffFile("<").write([first]))


def write_linear_photo(target: Path, picture: Image.Image) -> None:
    """There is no photo in it, only the light, with fewer steps where it is bright. It is stored in tiles."""
    neutral = (0.5, 1.0, 0.8)
    light = to_light(np.asarray(picture)) * np.array(neutral)
    table = np.round((np.arange(4096) / 4095) ** 2 * 65000).astype(int) + 500
    numbers = np.round(np.sqrt(light) * 4095).astype(np.uint16)
    tile = 64
    canvas = np.zeros((-(-picture.height // tile) * tile, -(-picture.width // tile) * tile, 3), np.uint16)
    canvas[: picture.height, : picture.width] = numbers
    tiles = [
        encode_lossless_jpeg(canvas[y : y + tile, x : x + tile], 12)
        for y in range(0, canvas.shape[0], tile)
        for x in range(0, canvas.shape[1], tile)
    ]
    first = seen_by_the_sensor(picture.size, 3, 12, LOSSLESS_JPEG) | about_the_photo(1, about_the_shot())
    first |= dng_version((1, 1)) | camera_colors(neutral, calibrated=True) | {
        322: (LONG, [tile]),
        323: (LONG, [tile]),
        324: (LONG, [Place(data) for data in tiles]),
        325: (LONG, [len(data) for data in tiles]),
        50712: (SHORT, table.tolist()),
        50714: (LONG, [500, 500, 500]),
        50717: (LONG, [65500, 65500, 65500]),
    }
    target.write_bytes(TiffFile(">").write([first]))


def write_mosaic_photo(target: Path, picture: Image.Image) -> None:
    """Like Android: upside down, every pixel has one colour, the corners are dark, and the edges are of no use."""
    neutral = (0.6, 1.0, 0.7)
    left, top, border = 4, 2, 6
    light = to_light(np.asarray(store_as(picture, 3)))
    inside = np.pad(light, ((border, border), (border, border), (0, 0)), mode="edge")
    pattern = (1, 0, 2, 1)
    mosaic = mosaic_of(inside, pattern, neutral)
    rows, columns = 9, 13
    down, right = np.meshgrid(np.linspace(-1, 1, rows), np.linspace(-1, 1, columns), indexing="ij")
    gains = 1 + 0.5 * (down**2 + right**2)
    y = (np.arange(mosaic.shape[0]) + 0.5) / mosaic.shape[0] * (rows - 1)
    x = (np.arange(mosaic.shape[1]) + 0.5) / mosaic.shape[1] * (columns - 1)
    by_column = np.stack([np.interp(x, np.arange(columns), row) for row in gains])
    everywhere = np.stack([np.interp(y, np.arange(rows), column) for column in by_column.T], axis=1)
    black, white, bits = 64, 4095, 12
    active = np.round(mosaic / everywhere * (white - black) + black).astype(int)
    sensor = np.full((active.shape[0] + top, active.shape[1] + left), black)
    sensor[top:, left:] = active
    size = (sensor.shape[1], sensor.shape[0])
    strip = 16
    strips = [pack_bits(sensor[row : row + strip], bits) for row in range(0, size[1], strip)]
    first = seen_by_the_sensor(size, 1, bits, 1) | about_the_photo(3) | about_the_shot()
    del first[37500]
    first |= dng_version((1, 1)) | camera_colors(neutral) | {
        273: (LONG, [Place(data) for data in strips]),
        278: (LONG, [strip]),
        279: (LONG, [len(data) for data in strips]),
        33421: (SHORT, [2, 2]),
        33422: (BYTE, list(pattern)),
        50713: (SHORT, [2, 2]),
        50714: (LONG, [black] * 4),
        50717: (LONG, [white]),
        50719: (LONG, [border, border]),
        50720: (LONG, list(picture.size)),
        50829: (LONG, [top, left, size[1], size[0]]),
        51009: (UNDEFINED, gain_map((0, 0, *active.shape), gains)),
    }
    target.write_bytes(TiffFile("<").write([first]))


def write_sorted_mosaic(target: Path, picture: Image.Image) -> None:
    """Like the converter of Adobe: JPEG XL works better when the pixels of one colour are next to each other."""
    neutral = (0.7, 1.0, 0.8)
    mosaic = mosaic_of(to_light(np.asarray(picture)), (0, 1, 1, 2), neutral)
    numbers = np.round(mosaic * 16000).astype(np.uint16)
    together = np.block([[numbers[0::2, 0::2], numbers[0::2, 1::2]], [numbers[1::2, 0::2], numbers[1::2, 1::2]]])
    data = encode_jpeg_xl(together[..., None], "--distance=0.1")
    small = picture.resize((64, 48))
    sensor = seen_by_the_sensor(picture.size, 1, 16, JPEG_XL) | {
        273: (LONG, [Place(data)]),
        278: (LONG, [picture.height]),
        279: (LONG, [len(data)]),
        33421: (SHORT, [2, 2]),
        33422: (BYTE, [0, 1, 1, 2]),
        50717: (LONG, [16000]),
        50975: (LONG, [2]),
        52547: (LONG, [2]),
    }
    first = finished_photo(encode_jpeg(small), small.size) | about_the_photo(1, about_the_shot())
    first |= dng_version((1, 7)) | camera_colors(neutral) | {330: (LONG, [Place(sensor)])}
    target.write_bytes(TiffFile("<").write([first]))


def write_gopro_photo(target: Path, picture: Image.Image) -> None:
    """Mirrored, and with nothing in it but what the sensor has seen."""
    neutral = (0.5, 1.0, 0.6)
    pattern = (0, 1, 1, 2)
    mirrored = picture.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
    data = Vc5Writer().write(mosaic_of(to_light(np.asarray(mirrored)), pattern, neutral), 6)
    first = seen_by_the_sensor(picture.size, 1, 16, VC5) | about_the_photo(2, about_the_shot())
    first |= dng_version((1, 1)) | camera_colors(neutral) | {
        322: (LONG, [picture.width]),
        323: (LONG, [picture.height]),
        324: (LONG, [Place(data)]),
        325: (LONG, [len(data)]),
        33421: (SHORT, [2, 2]),
        33422: (BYTE, list(pattern)),
        50714: (LONG, [0]),
        50717: (LONG, [16383]),
    }
    target.write_bytes(TiffFile("<").write([first]))


def imagine_scene(width: int, height: int) -> np.ndarray:
    """A house on a meadow, as light. Unlike in the other pictures, there is nothing in it that no camera could see."""
    random = np.random.default_rng(1)

    def clouds(columns: int, rows: int) -> np.ndarray:
        noise = Image.fromarray(random.random((rows, columns)).astype(np.float32))
        return np.asarray(noise.resize((width, height), Image.Resampling.BICUBIC))[..., None]

    down = np.linspace(0, 1, height)[:, None, None]
    sky = np.array([0.16, 0.30, 0.60]) + down * np.array([0.8, 0.7, 0.45]) + clouds(5, 4) * 0.2
    meadow = np.array([0.10, 0.16, 0.05]) * (0.4 + 0.8 * clouds(40, 30) + 0.5 * clouds(12, 9))
    scene = np.where(down < 0.6, sky, meadow)
    parts = [
        ((0.25, 0.30, 0.75, 0.80), (0.42, 0.33, 0.25)),  # walls
        ((0.20, 0.20, 0.80, 0.30), (0.25, 0.07, 0.05)),  # roof
        ((0.62, 0.10, 0.68, 0.20), (0.20, 0.09, 0.07)),
        ((0.45, 0.55, 0.55, 0.80), (0.07, 0.05, 0.04)),  # door
        ((0.05, 0.62, 0.15, 0.72), (0.70, 0.55, 0.08)),
        ((0.85, 0.50, 0.90, 0.85), (0.03, 0.03, 0.03)),
    ]
    parts += [((x, y, x + 0.08, y + 0.1), (0.02, 0.04, 0.08)) for x in (0.30, 0.62) for y in (0.38, 0.56)]
    for (left, top, right, bottom), color in parts:
        area = np.s_[round(top * height) : round(bottom * height), round(left * width) : round(right * width)]
        scene[area] = np.array(color) * (0.85 + 0.3 * clouds(30, 22)[area])
    return np.clip(scene, 0, 1)


def write_camera_photo(target: Path) -> None:
    """Like most cameras: the finished photo is small, and has more contrast and stronger colours than the scene. The
    sensor has seen four times as many pixels, but its lens bends all lines and leaves the corners dark."""
    scene = np.rot90(imagine_scene(240, 180))  # clockwise is upright again
    size = (scene.shape[1], scene.shape[0])
    bright = scene**0.75 / (scene**0.75 + 0.35 * (1 - scene) ** 1.2)
    grey = bright @ np.array([0.2126, 0.7152, 0.0722])
    finished = Image.fromarray(to_numbers(grey[..., None] + (bright - grey[..., None]) * 1.25))

    # Where everything is on the sensor: a distance of 1 is in the corners.
    width, height = 2 * size[0], 2 * size[1]
    half = np.hypot(width, height) / 2
    down, right = np.mgrid[0:height, 0:width] + 0.5 - np.array([height, width]).reshape(2, 1, 1) / 2
    distance = np.hypot(down, right) / half
    in_photo = np.linspace(0, 1.4, 2000)
    stretch = np.interp(distance, in_photo * (1.02 - 0.1 * in_photo**2), in_photo) / distance
    y = np.clip((down * stretch + height / 2) / 2 - 0.5, 0, size[1] - 1.001)
    x = np.clip((right * stretch + width / 2) / 2 - 0.5, 0, size[0] - 1.001)
    top, left = y.astype(int), x.astype(int)
    below, beside = (y - top)[..., None], (x - left)[..., None]
    seen = (scene[top, left] * (1 - beside) + scene[top, left + 1] * beside) * (1 - below)
    seen += (scene[top + 1, left] * (1 - beside) + scene[top + 1, left + 1] * beside) * below
    seen *= 0.7 * np.exp(-0.5 * distance**2)[..., None]

    neutral, pattern = (0.55, 1.0, 0.65), (1, 2, 0, 1)
    black, white = 256, 4095
    numbers = np.round(mosaic_of(seen, pattern, neutral) * (white - black) + black).astype(int)
    data = encode_lossless_jpeg(numbers.reshape(height, width // 2, 2), 12)
    sensor = seen_by_the_sensor((width, height), 1, 12, LOSSLESS_JPEG) | {
        273: (LONG, [Place(data)]),
        278: (LONG, [height]),
        279: (LONG, [len(data)]),
        33421: (SHORT, [2, 2]),
        33422: (BYTE, list(pattern)),
        50714: (LONG, [black]),
        50717: (LONG, [white]),
    }
    first = finished_photo(encode_jpeg(finished), size) | about_the_photo(6, about_the_shot())
    first |= dng_version((1, 1)) | camera_colors(neutral) | {330: (LONG, [Place(sensor)])}
    target.write_bytes(TiffFile("<").write([first]))


def write_nikon_photo(target: Path, picture: Image.Image) -> None:
    """The first directory only has a tiny picture. The photo is in the colours of Adobe, and nobody calls it one. The
    camera has already turned it, but not what the sensor has seen."""
    adobe = Image.fromarray(to_numbers(change_primaries(to_light(np.asarray(picture)), ADOBE_RGB), 563 / 256))
    photo = encode_jpeg(adobe)
    tiny = picture.resize((40, 30))
    black = bytes(picture.width * picture.height // 8)
    sensor = seen_by_the_sensor((picture.height, picture.width), 1, 12, 34713) | {
        273: (LONG, [Place(black)]),
        279: (LONG, [len(black)]),
        33421: (SHORT, [2, 2]),
        33422: (BYTE, [0, 1, 1, 2]),
    }
    preview = {
        254: (LONG, [0xFFFFFFFF]),
        259: (SHORT, [JPEG]),
        513: (LONG, [Place(photo)]),
        514: (LONG, [len(photo)]),
    }
    pixels = tiny.tobytes()
    first = finished_photo(pixels, tiny.size) | about_the_photo(8, about_the_shot() | {40961: (SHORT, [65535])})
    first |= {259: (SHORT, [1]), 262: (SHORT, [2]), 330: (LONG, [Place(preview), Place(sensor)])}
    target.write_bytes(TiffFile("<").write([first]))


def write_olympus_photo(target: Path, picture: Image.Image) -> None:
    """Only the notes of the maker say where the photo is, so it has to be searched for."""
    stored = store_as(picture, 8)
    photo = b"OLYMPUS\0II\x03\0" + encode_jpeg(stored)
    numbers = bytes(range(256)) * 64
    exif = about_the_shot() | {37500: (UNDEFINED, photo)}
    first = seen_by_the_sensor(stored.size, 1, 16, 1) | about_the_photo(8, exif)
    first |= {273: (LONG, [Place(numbers)]), 279: (LONG, [len(numbers)])}
    target.write_bytes(TiffFile("<", magic=b"RO").write([first]))


def write_minolta_photo(target: Path, picture: Image.Image) -> None:
    """A TIFF file in a block of its own. The notes of the maker hold the photo, but its first byte is wrong."""
    exif = about_the_shot() | {37500: (UNDEFINED, b"MLT0" + b"\0" + encode_jpeg(picture)[1:])}
    main = {256: (SHORT, [picture.width]), 257: (SHORT, [picture.height])} | about_the_photo(1, exif)
    tiff = TiffFile(">").write([main])
    blocks = b"\0PRD" + struct.pack(">I", 24) + bytes(24) + b"\0TTW" + struct.pack(">I", len(tiff)) + tiff
    target.write_bytes(b"\0MRM" + struct.pack(">I", len(blocks)) + blocks + bytes(64))


def write_mamiya_photo(target: Path, picture: Image.Image) -> None:
    """The photo is not compressed, and there is a smaller one as well."""

    def plain(photo: Image.Image) -> dict:
        pixels = photo.tobytes()
        return finished_photo(pixels, photo.size, 0) | {259: (SHORT, [1]), 262: (SHORT, [2])}

    black = bytes(picture.width * picture.height // 8)
    sensor = seen_by_the_sensor((picture.height, picture.width), 1, 12, 1) | {
        273: (LONG, [Place(black)]),
        279: (LONG, [len(black)]),
    }
    first = plain(store_as(picture.resize((40, 30)), 6)) | about_the_photo(6, about_the_shot())
    first |= {330: (LONG, [Place(sensor), Place(plain(store_as(picture, 6)))])}
    target.write_bytes(TiffFile(">").write([first]))


def write_fujifilm_photo(target: Path, picture: Image.Image) -> None:
    """The photo has Exif data of its own, which is all there is."""
    exif = TiffFile("<").write([about_the_photo(6, about_the_shot())])
    photo = encode_jpeg(store_as(picture, 6), exif=b"Exif\0\0" + exif)
    header = b"FUJIFILMCCD-RAW 0201FF129502" + b"Camera".ljust(32, b"\0") + b"0100".ljust(24, b"\0")
    start = 148
    header += struct.pack(">6I", start, len(photo), start + len(photo), 64, start + len(photo) + 64, 64)
    target.write_bytes(header.ljust(start, b"\0") + photo + bytes(128))


def write_canon_photo(target: Path, picture: Image.Image) -> None:
    """A film with one picture. What is known about the photo is spread over several small TIFF files."""

    def box(name: bytes, *content: bytes) -> bytes:
        data = b"".join(content)
        return struct.pack(">I4s", len(data) + 8, name) + data

    photo = encode_jpeg(store_as(picture, 8))
    small = encode_jpeg(picture.resize((64, 48)))
    main = TiffFile("<").write([about_the_photo(8)])
    exif = TiffFile("<").write([about_the_shot()])
    first = box(b"ftyp", b"crx \0\0\0\1crx isom")

    def tracks(place: int) -> bytes:
        sizes = box(b"stsz", struct.pack(">3I", 0, len(photo), 1))
        places = box(b"co64", struct.pack(">2IQ", 0, 1, place))
        return box(b"trak", box(b"mdia", box(b"minf", box(b"stbl", sizes, places))))

    about = box(b"uuid", bytes.fromhex("85c0b687820f11e08111f4ce462b6a48"), box(b"CMT1", main), box(b"CMT2", exif))
    preview = box(b"PRVW", struct.pack(">I4HI", 0, 1, 64, 48, 1, len(small)), small)
    second = box(b"uuid", bytes.fromhex("eaf42b5e1c984b88b9fbb7dc406e4d16"), bytes(8), preview)
    before = len(first) + len(box(b"moov", about, tracks(0))) + len(second) + 8
    target.write_bytes(first + box(b"moov", about, tracks(before)) + second + box(b"mdat", photo, bytes(64)))


def write_old_canon_photo(target: Path, picture: Image.Image) -> None:
    """Heaps in heaps, each with its directory at the end."""

    def heap(entries: list[tuple[int, bytes]]) -> bytes:
        content = b""
        directory = struct.pack("<H", len(entries))
        for tag, data in entries:
            directory += struct.pack("<HII", tag, len(data), len(content))
            content += data + b"\0" * (len(data) % 2)
        return content + directory + struct.pack("<I", len(content))

    photo = encode_jpeg(store_as(picture, 8))
    seconds = 1767323045  # the second of January 2026
    camera = heap([(0x080A, b"LibreCodecs\0Camera\0")])
    shape = struct.pack("<2Ifi3I", picture.height, picture.width, 1, 270, 8, 24, 1)
    properties = heap([(0x1810, shape), (0x180E, struct.pack("<3I", seconds, 0, 0)), (0x2807, camera)])
    header = b"II" + struct.pack("<I", 26) + b"HEAPCCDR" + bytes(12)
    target.write_bytes(header + heap([(0x2005, bytes(100)), (0x2007, photo), (0x300A, properties)]))


def to_numbers(light: np.ndarray, gamma: float = 2.2) -> np.ndarray:
    return np.round(np.clip(light, 0, 1) ** (1 / gamma) * 255).astype(np.uint8)


def main() -> None:
    picture = Image.open(FOLDER / "picture.png").convert("RGB")
    half = Image.open(FOLDER / "picture-half.png").convert("RGB")
    write_phone_photo(FOLDER / "picture-phone.dng", picture)
    write_large_phone_photo(FOLDER / "picture-phone-large.dng", picture)
    write_linear_photo(FOLDER / "picture-half-linear.dng", half)
    write_mosaic_photo(FOLDER / "picture-half-mosaic.dng", half)
    write_sorted_mosaic(FOLDER / "picture-mosaic.dng", picture)
    write_gopro_photo(FOLDER / "picture.gpr", picture)
    write_camera_photo(FOLDER / "picture-camera.dng")
    write_nikon_photo(FOLDER / "picture.nef", picture)
    write_olympus_photo(FOLDER / "picture.orf", picture)
    write_minolta_photo(FOLDER / "picture.mrw", picture)
    write_mamiya_photo(FOLDER / "picture-half.mef", half)
    write_fujifilm_photo(FOLDER / "picture.raf", picture)
    write_canon_photo(FOLDER / "picture.cr3", picture)
    write_old_canon_photo(FOLDER / "picture.crw", picture)
    for file in sorted(FOLDER.iterdir()):
        if file.suffix in (".dng", ".gpr", ".nef", ".orf", ".mrw", ".mef", ".raf", ".cr3", ".crw"):
            print(f"{file.name:24} {file.stat().st_size:8,} bytes")


if __name__ == "__main__":
    main()
