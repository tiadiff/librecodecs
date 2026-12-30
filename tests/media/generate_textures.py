"""Generates the textures of the test suite: files for graphics cards that look like the pictures beside them.

The files are committed, so running this script is only needed to add or change one.

Requirements: pip install numpy pillow
"""

import struct
from pathlib import Path

import numpy as np
from PIL import Image

FOLDER = Path(__file__).parent

BC1, BC4, BC6, BC7 = 71, 80, 95, 98  # numbers of Direct3D
MASKS, LETTERS = 0x40, 0x4


def header(size: tuple[int, int], *, flags: int, letters: bytes = b"\0" * 4, bits: int = 0, masks: tuple = (0,) * 4,
           levels: int = 1) -> bytes:
    width, height = size
    description = struct.pack("<2I4s5I", 32, flags, letters, bits, *masks)
    return struct.pack("<4s7I44x", b"DDS ", 124, 0x21007, height, width, 0, 0, levels) + description + bytes(20)


def new_header(size: tuple[int, int], number: int, levels: int = 1) -> bytes:
    return header(size, flags=LETTERS, letters=b"DX10", levels=levels) + struct.pack("<5I", number, 3, 0, 1, 0)


def blocks_of(pixels: np.ndarray) -> np.ndarray:
    """All squares of 16 pixels, as floating-point numbers."""
    height, width, channels = pixels.shape
    whole = np.pad(pixels, ((0, -height % 4), (0, -width % 4), (0, 0)), mode="edge").astype(np.float64)
    rows, columns = whole.shape[0] // 4, whole.shape[1] // 4
    return whole.reshape(rows, 4, columns, 4, channels).swapaxes(1, 2).reshape(rows * columns, 16, channels)


def ends_of(blocks: np.ndarray, most: float) -> tuple[np.ndarray, np.ndarray]:
    """The line that comes closest to the colours of every block."""
    middle = blocks.mean(axis=1, keepdims=True)
    around = blocks - middle
    _, directions = np.linalg.eigh(np.einsum("bpi,bpj->bij", around, around))
    direction = directions[:, :, -1]
    along = np.einsum("bpi,bi->bp", around, direction)
    ends = [middle[:, 0] + chosen(along, axis=1)[:, None] * direction for chosen in (np.min, np.max)]
    return np.clip(ends[0], 0, most), np.clip(ends[1], 0, most)


def nearest(blocks: np.ndarray, palette: np.ndarray) -> np.ndarray:
    """Which entry of the palette of its block every pixel gets."""
    return np.square(blocks[:, :, None] - palette[:, None]).sum(axis=-1).argmin(axis=-1)


def pack(fields: list[tuple[np.ndarray, int]], size: int) -> bytes:
    """Puts numbers behind each other, beginning with the lowest bits."""
    result = bytearray()
    columns = [(np.broadcast_to(values, len(fields[-1][0])).tolist(), bits) for values, bits in fields]
    for i in range(len(fields[-1][0])):
        number = place = 0
        for values, bits in columns:
            number |= values[i] << place
            place += bits
        assert place == 8 * size
        result += number.to_bytes(size, "little")
    return bytes(result)


def with_first_below(first: np.ndarray, second: np.ndarray, chosen: np.ndarray, most: int) -> tuple:
    """The first pixel must be in the lower half of the line, so that a bit can be left out."""
    swap = chosen[:, 0] > most // 2
    return (
        np.where(swap[:, None], second, first),
        np.where(swap[:, None], first, second),
        np.where(swap[:, None], most - chosen, chosen),
    )


def pack_bc1(colors: np.ndarray) -> bytes:
    blocks = blocks_of(colors)
    steps = np.array([31, 63, 31])
    low, high = (np.round(end / 255 * steps).astype(np.int64) for end in ends_of(blocks, 255))
    numbers = [end[:, 0] << 11 | end[:, 1] << 5 | end[:, 2] for end in (low, high)]
    swap = numbers[0] > numbers[1]
    low, high = np.where(swap[:, None], high, low), np.where(swap[:, None], low, high)
    bigger, smaller = np.maximum(*numbers), np.minimum(*numbers)
    first, second = high / steps * 255, low / steps * 255
    palette = np.stack([first, second, (2 * first + second) / 3, (first + 2 * second) / 3], axis=1)
    chosen = nearest(blocks, palette)
    chosen[bigger == smaller] = 0  # this order would mean something else
    return pack([(bigger, 16), (smaller, 16), *((chosen[:, i], 2) for i in range(16))], 8)


def pack_bc4(values: np.ndarray) -> bytes:
    blocks = blocks_of(values[..., None])
    high, low = blocks.max(axis=(1, 2)), blocks.min(axis=(1, 2))
    between = [(high * (7 - i) + low * i) / 7 for i in range(1, 7)]
    chosen = nearest(blocks, np.stack([high, low, *between], axis=1)[..., None])
    chosen[high == low] = 0
    ends = [(end.astype(np.int64), 8) for end in (high, low)]
    return pack([*ends, *((chosen[:, i], 3) for i in range(16))], 8)


def together(*halves: bytes) -> bytes:
    """Blocks of 8 bytes that belong together."""
    return np.stack([np.frombuffer(half, "V8") for half in halves], axis=1).tobytes()


WEIGHTS = np.array([0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64])


def pack_bc7(colors: np.ndarray) -> bytes:
    """Mode 6: 7 bits for each number, and one more that all four of an end share."""
    blocks = blocks_of(colors)
    ends = []
    for end in ends_of(blocks, 255):
        lowest = (end.mean(axis=1).round().astype(np.int64) & 1)[:, None]
        ends.append(np.clip(((end - lowest) / 2).round().astype(np.int64), 0, 127) << 1 | lowest)
    palette = (ends[0][:, None] * (64 - WEIGHTS)[:, None] + ends[1][:, None] * WEIGHTS[:, None] + 32) >> 6
    first, second, chosen = with_first_below(*ends, nearest(blocks, palette), 15)
    fields = [(np.int64(1 << 6), 7)]
    for channel in range(4):
        fields += [(first[:, channel] >> 1, 7), (second[:, channel] >> 1, 7)]
    fields += [(first[:, 0] & 1, 1), (second[:, 0] & 1, 1), (chosen[:, 0], 3)]
    return pack(fields + [(chosen[:, i], 4) for i in range(1, 16)], 16)


def pack_bc6(light: np.ndarray) -> bytes:
    """Mode 11: 10 bits for each number. What is stored are the bits of floating-point numbers, as if they were whole."""
    blocks = blocks_of(light.astype(np.float16).view(np.uint16)) * 64 / 31
    ends = [(end / 64).astype(np.int64) for end in ends_of(blocks, 0xFFFF)]
    first, second = (((end << 16) + 0x8000) >> 10 for end in ends)
    palette = (first[:, None] * (64 - WEIGHTS)[:, None] + second[:, None] * WEIGHTS[:, None] + 32) >> 6
    first, second, chosen = with_first_below(*ends, nearest(blocks, palette), 15)
    fields = [(np.int64(3), 5)]
    fields += [(end[:, channel], 10) for end in (first, second) for channel in range(3)]
    return pack([*fields, (chosen[:, 0], 3), *((chosen[:, i], 4) for i in range(1, 16))], 16)


def to_light(colors: np.ndarray) -> np.ndarray:
    values = colors.astype(np.float64) / 255
    return np.where(values <= 0.04045, values / 12.92, ((values + 0.055) / 1.055) ** 2.4)


def smaller(pixels: np.ndarray) -> np.ndarray:
    height, width, channels = pixels.shape
    return np.asarray(Image.fromarray(pixels).resize((width // 2, height // 2), Image.Resampling.BOX))


def write_textures(target: Path) -> None:
    half = np.asarray(Image.open(target / "picture-half.png").convert("RGBA"))
    whole = np.asarray(Image.open(target / "picture-alpha.png"))
    colors, opacity = half[..., :3], np.zeros(half.shape[:2])
    size, whole_size = half.shape[1::-1], whole.shape[1::-1]

    # The smaller ones are upside down, so that nobody takes them for the whole.
    levels = [half, smaller(half)[::-1], smaller(smaller(half))[::-1]]
    data = new_header(size, BC7, len(levels)) + b"".join(pack_bc7(level) for level in levels)
    (target / "picture-half-blocks.dds").write_bytes(data)

    data = header(whole_size, flags=LETTERS, letters=b"DXT5")
    data += together(pack_bc4(whole[..., 3]), pack_bc1(whole[..., :3]))
    (target / "picture-alpha.dds").write_bytes(data)

    # How much something shines, instead of the opacity
    data = header(size, flags=LETTERS, letters=b"DXT5") + together(pack_bc4(opacity), pack_bc1(colors))
    (target / "picture-half-dull.dds").write_bytes(data)

    data = new_header(size, BC6) + pack_bc6(to_light(colors))
    (target / "picture-half-light.dds").write_bytes(data)

    grey = np.asarray(Image.fromarray(colors).convert("L"))
    (target / "picture-half-grey.dds").write_bytes(new_header(size, BC4) + pack_bc4(grey))

    reduced = (colors / 255 * [31, 63, 31]).round().astype(np.uint16)
    data = header(size, flags=MASKS, bits=16, masks=(0xF800, 0x7E0, 0x1F, 0))
    data += (reduced[..., 0] << 11 | reduced[..., 1] << 5 | reduced[..., 2]).astype("<u2").tobytes()
    (target / "picture-half-masks.dds").write_bytes(data)


if __name__ == "__main__":
    write_textures(FOLDER)
