"""Generates the Dolby Vision films of the test suite, and what they have to look like.

Profile 5, and profile 10.0 with AV1, have pictures in a colour space of their own. With each one comes a list of
instructions, the RPU, which says how to get from there to ordinary colours. No free encoder makes such films, so it is
done here: the script draws a picture, converts it, and adds the instructions to the stream.

All pictures of a film look the same, but they are stored in different ways, one for each kind of instructions. The
same picture in HDR10 is what they are compared with. The files are committed: running this script is only needed to
add or change one.

Requirements: pip install numpy, and an ffmpeg.exe with libx265 and libaom, in the PATH or as the first argument
"""

import struct
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np

FOLDER = Path(__file__).parent
WIDTH = 256
HEIGHT = 144
DEPTH = 10
CODES = 1 << DEPTH

# --- Colours ----------------------------------------------------------------------------------------------------------

M1 = 2610 / 16384
M2 = 2523 / 4096 * 128
C1 = 3424 / 4096
C2 = 2413 / 4096 * 32
C3 = 2392 / 4096 * 32

# The constants of profile 5, as they are written into the stream: from the stored signal to those of three kinds of
# cones, and from there to other cones, whose signals do not overlap.
SIGNAL_TO_CONES = np.array([[8192, 799, 1681], [8192, -933, 1091], [8192, 267, -5545]])
SIGNAL_OFFSET = np.array([0, 1 << 27, 1 << 27])
CONES_TO_CONES = np.array([[17081, -349, -349], [-349, 17081, -349], [-349, -349, 17081]])

# From the primaries of BT.2020 to these cones, for white of the colour D65 (Hunt, Pointer, Estevez).
XYZ_TO_CONES = np.array([[0.40024, 0.7076, -0.08081], [-0.2263, 1.16532, 0.0457], [0.0, 0.0, 0.91822]])
PRIMARIES = np.array([[0.708, 0.292], [0.170, 0.797], [0.131, 0.046]])
WHITE = np.array([0.3127, 0.3290])
LUMA = np.array([0.2627, 0.6780, 0.0593])


def to_linear(signal: np.ndarray) -> np.ndarray:
    power = np.maximum(signal, 0) ** (1 / M2)
    return (np.maximum(power - C1, 0) / (C2 - C3 * power)) ** (1 / M1)


def to_signal(light: np.ndarray) -> np.ndarray:
    """The curve of SMPTE ST 2084, in which 1 stands for 10000 nits."""
    power = np.maximum(light, 0) ** M1
    return ((C1 + C2 * power) / (1 + C3 * power)) ** M2


def rgb_to_cones() -> np.ndarray:
    def to_xyz(chromaticity: np.ndarray) -> np.ndarray:
        x, y = chromaticity
        return np.array([x / y, 1, (1 - x - y) / y])

    columns = np.stack([to_xyz(primary) for primary in PRIMARIES], axis=1)
    rgb_to_xyz = columns * np.linalg.solve(columns, to_xyz(WHITE))
    matrix = XYZ_TO_CONES @ rgb_to_xyz
    return matrix / matrix.sum(axis=1, keepdims=True)  # white has the same signal for all cones


def draw() -> np.ndarray:
    """All hues from left to right, and from black to 1000 nits from top to bottom. Nothing in it is sharp."""
    x = (np.arange(WIDTH) + 0.5) / WIDTH
    y = (np.arange(HEIGHT) + 0.5) / HEIGHT
    grey = 0.72 * y[:, None]
    strength = 0.14 * np.sin(np.pi * y[:, None]) ** 2
    phases = 2 * np.pi * (x[None, :] - np.array([0, 1 / 3, 2 / 3])[:, None])
    return grey + strength * np.cos(phases)[:, None, :]


def halve(plane: np.ndarray) -> np.ndarray:
    """Chroma where decoders expect it: in the same column as every second pixel of luma, and between two rows."""
    padded = np.pad(plane, ((0, 0), (1, 1)), mode="edge")
    columns = (padded[:, :-2:2] + 2 * padded[:, 1:-1:2] + padded[:, 2::2]) / 4
    return (columns[0::2] + columns[1::2]) / 2


def to_hdr10(rgb: np.ndarray) -> list[np.ndarray]:
    luma = np.tensordot(LUMA, rgb, axes=1)
    blue = (rgb[2] - luma) / (2 * (1 - LUMA[2]))
    red = (rgb[0] - luma) / (2 * (1 - LUMA[0]))
    planes = [64 + 876 * luma, 512 + 896 * halve(blue), 512 + 896 * halve(red)]
    return [np.round(plane).astype(np.uint16) for plane in planes]


def to_dolby_vision(rgb: np.ndarray) -> list[np.ndarray]:
    cones = np.tensordot(rgb_to_cones(), to_linear(rgb), axes=1)
    cones = np.linalg.solve(CONES_TO_CONES / (1 << 14), cones.reshape(3, -1))
    signal = np.linalg.solve(SIGNAL_TO_CONES / (1 << 13), to_signal(cones)).reshape(rgb.shape)
    signal += (SIGNAL_OFFSET / (1 << 28))[:, None, None]
    assert signal.min() >= 0 and signal.max() < 1
    return [signal[0], halve(signal[1]), halve(signal[2])]


# --- Curves: what the decoder does with the numbers in the stream before anything else -----------------------------------

PRECISION = 23


def fixed(values) -> list[int]:
    return [round(value * (1 << PRECISION)) for value in values]


@dataclass
class Polynomial:
    coefficients: list[int]

    def __call__(self, signals: list[np.ndarray], component: int) -> np.ndarray:
        return sum(c / (1 << PRECISION) * signals[component] ** power for power, c in enumerate(self.coefficients))


@dataclass
class Regression:
    """A polynomial of all three components and of their products ("MMR")."""

    constant: int
    orders: list[list[int]]  # for the first to the third power: of x, y, z, xy, xz, yz and xyz

    def __call__(self, signals: list[np.ndarray], component: int) -> np.ndarray:
        x, y, z = signals
        terms = [x, y, z, x * y, x * z, y * z, x * y * z]
        total = np.full(x.shape, float(self.constant))
        for power, coefficients in enumerate(self.orders, start=1):
            total += sum(c * term**power for c, term in zip(coefficients, terms))
        return total / (1 << PRECISION)


@dataclass
class Curve:
    pivots: list[int] = field(default_factory=lambda: [0, CODES - 1])
    pieces: list[Polynomial | Regression] = field(default_factory=lambda: [Polynomial(fixed([0, 1]))])

    def __call__(self, signals: list[np.ndarray], component: int) -> np.ndarray:
        result = self.pieces[0](signals, component)
        for pivot, piece in zip(self.pivots[1:-1], self.pieces[1:]):
            result = np.where(signals[component] >= pivot / CODES, piece(signals, component), result)
        return np.clip(result, 0, 1)


def curve_through(function, pivots: list[int]) -> Curve:
    """A parabola between each two pivots, which meets the function at both ends and in the middle."""
    pieces = []
    for begin, end in zip(pivots, pivots[1:]):
        points = np.array([begin, (begin + end) / 2, end]) / CODES
        pieces.append(Polynomial(fixed(np.polyfit(points, function(points), 2)[::-1])))
    return Curve(pivots, pieces)


def bent(amount: float):
    return lambda s: s + amount * np.sin(2 * np.pi * s)


def turning(factors: list[list[float]]) -> Regression:
    """One for the second component that keeps the value in the middle of the scale: 0.5 stays 0.5."""
    constant = 0.5
    orders = []
    for power, (alone, with_x, with_z, with_both) in enumerate(factors, start=1):
        middle = 0.5**power
        constant -= middle * alone
        orders.append(fixed([-middle * with_x, alone, -middle * with_z, with_x, -middle * with_both, with_z, with_both]))
    return Regression(fixed([constant])[0], orders)


# One entry for each picture.
CURVES = [
    [Curve(), Curve(), Curve()],
    [
        curve_through(bent(0.05), [0, 100, 200, 300, 420, 540, 660, 800, 1023]),
        curve_through(bent(-0.04), [0, 400, 512, 600, 1023]),
        curve_through(bent(0.03), [0, 512, 1023]),
    ],
    [
        curve_through(bent(-0.04), [0, 300, 700, 1023]),
        Curve(pieces=[Regression(fixed([0.03])[0], [fixed([0.02, 0.92, -0.03, 0.05, 0.01, -0.02, 0.01])])]),
        Curve(
            pieces=[
                Regression(
                    fixed([-0.02])[0],
                    [fixed([-0.03, 0.02, 1.05, 0.02, -0.04, 0.03, 0.02]), fixed([0.03, -0.02, 0.04, 0.02, 0.03, -0.05, 0.02])],
                )
            ]
        ),
    ],
    [
        Curve(),
        Curve(
            [0, 512, 1023],
            [
                Polynomial(fixed([0.0, 0.9, 0.2])),
                turning([[0.8, 0.1, -0.05, 0.05], [0.1, 0.05, 0.05, -0.1], [0.1, -0.05, 0.1, 0.05]]),
            ],
        ),
        Curve(
            pieces=[
                Regression(
                    fixed([0.01])[0],
                    [
                        fixed([0.03, -0.02, 0.97, -0.02, 0.01, 0.02, -0.01]),
                        fixed([-0.03, 0.02, -0.01, 0.03, 0.02, -0.02, 0.04]),
                        fixed([0.02, -0.01, 0.03, 0.02, -0.04, 0.02, 0.03]),
                    ],
                )
            ]
        ),
    ],
]


def invert(signal: list[np.ndarray], curves: list[Curve]) -> list[np.ndarray]:
    """The numbers from which the curves make the signal."""
    codes = np.arange(CODES) / CODES
    mapped = curves[0]([codes, codes, codes], 0)
    assert np.all(np.diff(mapped) >= 0)
    luma = np.abs(signal[0][..., None] - mapped).argmin(axis=-1)
    beside = halve(luma / CODES)
    chroma = [signal[1].copy(), signal[2].copy()]
    for _ in range(30):
        for c in (1, 2):
            chroma[c - 1] += signal[c] - curves[c]([beside, *chroma], c)
    planes = [luma, *(np.round(plane * CODES) for plane in chroma)]
    assert all(plane.min() >= 0 and plane.max() < CODES for plane in planes)
    return [plane.astype(np.uint16) for plane in planes]


# --- The instructions -------------------------------------------------------------------------------------------------


class BitWriter:
    def __init__(self) -> None:
        self.bits: list[int] = []

    def put(self, count: int, value: int) -> None:
        self.bits += [value >> shift & 1 for shift in range(count - 1, -1, -1)]

    def put_ue(self, value: int) -> None:
        """An exponential Golomb code."""
        length = (value + 1).bit_length()
        self.put(2 * length - 1, value + 1)

    def put_se(self, value: int) -> None:
        self.put_ue(2 * value - 1 if value > 0 else -2 * value)

    def put_coefficient(self, value: int) -> None:
        self.put_se(value >> PRECISION)
        self.put(PRECISION, value & ((1 << PRECISION) - 1))

    def align(self, bit: int = 0) -> None:
        self.bits += [bit] * (-len(self.bits) % 8)

    def to_bytes(self) -> bytes:
        self.align()
        return np.packbits(np.array(self.bits, dtype=np.uint8)).tobytes()


def checksum(data: bytes) -> int:
    """CRC-32 as in MPEG-2."""
    value = 0xFFFFFFFF
    for byte in data:
        value ^= byte << 24
        for _ in range(8):
            value = (value << 1 ^ (0x04C11DB7 if value & 0x80000000 else 0)) & 0xFFFFFFFF
    return value


def write_rpu(curves: list[Curve]) -> bytes:
    writer = BitWriter()
    writer.put(6, 2)  # rpu_type
    writer.put(11, 18)  # rpu_format
    writer.put(4, 0)  # vdr_rpu_profile
    writer.put(4, 0)  # vdr_rpu_level
    writer.put(1, 1)  # vdr_seq_info_present_flag
    writer.put(1, 0)  # chroma_resampling_explicit_filter_flag
    writer.put(2, 0)  # coefficient_data_type: fixed point
    writer.put_ue(PRECISION)
    writer.put(2, 1)  # vdr_rpu_normalized_idc
    writer.put(1, 1)  # BL_video_full_range_flag
    writer.put_ue(DEPTH - 8)  # of these pictures
    writer.put_ue(DEPTH - 8)  # of a second layer, which there is not
    writer.put_ue(12 - 8)  # of the result
    writer.put(1, 0)  # spatial_resampling_filter_flag
    writer.put(3, 0)  # reserved
    writer.put(1, 0)  # el_spatial_resampling_filter_flag
    writer.put(1, 1)  # disable_residual_flag
    writer.put(1, 1)  # vdr_dm_metadata_present_flag
    writer.put(1, 0)  # use_prev_vdr_rpu_flag

    writer.put_ue(0)  # vdr_rpu_id
    writer.put_ue(0)  # mapping_color_space
    writer.put_ue(0)  # mapping_chroma_format_idc
    for curve in curves:
        writer.put_ue(len(curve.pivots) - 2)
        for before, pivot in zip([0, *curve.pivots], curve.pivots):
            writer.put(DEPTH, pivot - before)
    writer.put_ue(0)  # num_x_partitions_minus1
    writer.put_ue(0)  # num_y_partitions_minus1
    for curve in curves:
        for piece in curve.pieces:
            if isinstance(piece, Polynomial):
                writer.put_ue(0)
                writer.put_ue(len(piece.coefficients) - 2)
                if len(piece.coefficients) == 2:
                    writer.put(1, 0)  # linear_interp_flag
                coefficients = piece.coefficients
            else:
                writer.put_ue(1)
                writer.put(2, len(piece.orders) - 1)
                coefficients = [piece.constant, *(c for order in piece.orders for c in order)]
            for coefficient in coefficients:
                writer.put_coefficient(coefficient)

    writer.put_ue(0)  # affected_dm_metadata_id
    writer.put_ue(0)  # current_dm_metadata_id
    writer.put_ue(1)  # scene_refresh_flag
    for value in SIGNAL_TO_CONES.flat:
        writer.put(16, int(value) & 0xFFFF)
    for value in SIGNAL_OFFSET:
        writer.put(32, int(value))
    for value in CONES_TO_CONES.flat:
        writer.put(16, int(value) & 0xFFFF)
    writer.put(16, 0xFFFF)  # signal_eotf
    writer.put(16 + 16 + 32, 0)  # its parameters
    writer.put(5, 12)  # signal_bit_depth
    writer.put(2, 2)  # signal_color_space
    writer.put(2, 0)  # signal_chroma_format
    writer.put(2, 1)  # signal_full_range_flag
    writer.put(12, 7)  # source_min_PQ: 0.0001 nits
    writer.put(12, 3079)  # source_max_PQ: 1000 nits
    writer.put(10, 42)  # source_diagonal

    writer.put_ue(2)  # num_ext_blocks
    writer.align()
    writer.put_ue(5)
    writer.put(8, 1)  # the darkest, the brightest and the average pixel
    for value in (0, 3079, 1200):
        writer.put(12, value)
    writer.put(4, 0)
    writer.put_ue(8)
    writer.put(8, 6)  # what HDR10 says about the screen and the film
    for value in (1000, 1, 800, 200):
        writer.put(16, value)
    data = writer.to_bytes()
    return data + struct.pack(">IB", checksum(data), 0x80)


# --- Streams ------------------------------------------------------------------------------------------------------------


def add_to_hevc(stream: bytes, instructions: list[bytes]) -> bytes:
    """Every picture is followed by its instructions, in a unit of a kind that other decoders skip."""

    def make_unit(data: bytes) -> bytes:
        escaped = bytearray()
        zeros = 0
        for byte in data:
            if zeros >= 2 and byte <= 3:
                escaped.append(3)
                zeros = 0
            escaped.append(byte)
            zeros = zeros + 1 if byte == 0 else 0
        return b"\0\0\0\1" + bytes([62 << 1, 1, 25]) + bytes(escaped)

    units = [b"\0\0\0\1" + unit.rstrip(b"\0") for unit in stream.replace(b"\0\0\0\1", b"\0\0\1").split(b"\0\0\1")[1:]]
    result = b""
    pending = iter(instructions)
    for unit in units:
        result += unit
        if unit[4] >> 1 & 0x3F < 32:  # a picture, which is in one piece here
            result += make_unit(next(pending))
    assert next(pending, None) is None
    return result


def add_to_av1(stream: bytes, instructions: list[bytes]) -> bytes:
    """The stream is in an IVF file. Here the instructions come first, wrapped like many other things."""

    def leb128(value: int) -> bytes:
        return bytes([value & 0x7F | 0x80, value >> 7]) if value > 0x7F else bytes([value])

    def make_unit(data: bytes) -> bytes:
        writer = BitWriter()
        writer.put(8, 0xB5)  # the United States
        writer.put(16, 0x3B)  # Dolby
        writer.put(32, 0x800)
        writer.put(27, 0x01BE6841)
        if len(data) > 0xFF:
            writer.put(8, (len(data) >> 8) - 1)
            writer.put(1, 1)
        writer.put(8, len(data) & 0xFF)
        writer.put(1, 0)
        for byte in data:
            writer.put(8, byte)
        writer.put(17, 0x400)
        writer.align(1)
        content = bytes([4]) + writer.to_bytes() + b"\x80"
        return bytes([5 << 3 | 2]) + leb128(len(content)) + content

    result = stream[:32]
    position = 32
    for data in instructions:
        size, time = struct.unpack_from("<IQ", stream, position)
        frame = stream[position + 12 : position + 12 + size]
        position += 12 + size
        assert frame[:2] == b"\x12\0"  # the delimiter
        # The headers come before everything else that belongs to the picture.
        begin = 2
        while frame[begin] >> 3 & 0xF == 1:
            begin += 2 + frame[begin + 1]
        frame = frame[:begin] + make_unit(data) + frame[begin:]
        result += struct.pack("<IQ", len(frame), time) + frame
    assert position == len(stream)
    return result


def announce(movie: bytes) -> bytes:
    """Gives the stream in an MP4 file the name of Dolby Vision, and adds the box with the number of the profile."""
    configuration = struct.pack(">I4sBBHI16x", 32, b"dvcC", 1, 0, 5 << 9 | 1 << 3 | 1 << 2 | 1, 0)
    data = bytearray(movie)
    entry = data.index(b"hvc1", data.index(b"stsd"))
    data[entry : entry + 4] = b"dvh1"
    begin = entry - 4
    end = begin + struct.unpack_from(">I", data, begin)[0]
    data[end:end] = configuration
    # The boxes around it get larger. The pictures are in front of all of them, so they stay where they are.
    for kind in (b"dvh1", b"stsd", b"stbl", b"minf", b"mdia", b"trak", b"moov"):
        begin = data.rindex(kind, 0, begin + 8) - 4
        size = struct.unpack_from(">I", data, begin)[0]
        struct.pack_into(">I", data, begin, size + len(configuration))
    assert data.index(b"mdat") < data.index(b"moov")
    return bytes(data)


def main() -> None:
    ffmpeg = sys.argv[1] if len(sys.argv) > 1 else "ffmpeg"
    exact = ["-fflags", "+bitexact", "-flags:v", "+bitexact", "-map_metadata", "-1"]

    def run(arguments: list[str], content: bytes) -> None:
        subprocess.run([ffmpeg, "-hide_banner", "-loglevel", "error", "-y", *arguments], input=content, check=True)

    def encode(pictures: list[list[np.ndarray]], levels: str, target: Path, *options: str) -> None:
        content = b"".join(plane.tobytes() for picture in pictures for plane in picture)
        source = ["-f", "rawvideo", "-pix_fmt", "yuv420p10le", "-color_range", levels]
        source += ["-s", f"{WIDTH}x{HEIGHT}", "-r", "5", "-i", "-"]
        run([*source, *options, *exact, str(target)], content)

    x265 = ["-c:v", "libx265", "-preset", "slow", "-x265-params"]
    common = "log-level=error:lossless=1:profile=main10:bframes=0:pools=1:frame-threads=1:slices=1:info=0"
    colors = "colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc"
    aom = ["-c:v", "libaom-av1", "-cpu-used", "4", "-crf", "0", "-g", "1", "-threads", "1"]

    rgb = draw()
    signal = to_dolby_vision(rgb)
    pictures = [invert(signal, curves) for curves in CURVES]
    instructions = [write_rpu(curves) for curves in CURVES]

    with tempfile.TemporaryDirectory() as name:
        folder = Path(name)
        encode([to_hdr10(rgb)], "tv", FOLDER / "dolby-vision-hdr10.mp4", *x265, f"{common}:{colors}", "-tag:v", "hvc1")

        encode(pictures, "pc", folder / "plain.hevc", *x265, common)
        (folder / "complete.hevc").write_bytes(add_to_hevc((folder / "plain.hevc").read_bytes(), instructions))
        run(["-r", "5", "-i", str(folder / "complete.hevc"), "-c", "copy", "-tag:v", "hvc1", *exact, str(folder / "plain.mp4")], b"")
        (FOLDER / "dolby-vision-5.mp4").write_bytes(announce((folder / "plain.mp4").read_bytes()))

        encode(pictures, "pc", folder / "plain.ivf", *aom)
        (folder / "complete.ivf").write_bytes(add_to_av1((folder / "plain.ivf").read_bytes(), instructions))
        run(["-i", str(folder / "complete.ivf"), "-c", "copy", *exact, str(FOLDER / "dolby-vision-10.mkv")], b"")

    for file in sorted(FOLDER.glob("dolby-vision-*")):
        print(f"{file.name:<24} {file.stat().st_size:>7} bytes")


if __name__ == "__main__":
    main()
