#!/usr/bin/env python3
"""Generates music that consists of notes: a tracker module, and what the sound chips of two consoles played.

All of it is made here, byte by byte, so the repository contains no music of anybody else. Usage:

    python generate_music.py [folder]
"""

import gzip
import math
import struct
import sys
from pathlib import Path


def module() -> bytes:
    """A second of 440 Hz in the format of the Amiga. Two of its four channels are used, left and right."""
    clock = 7093789.2 / 2  # of the PAL version
    period = 254  # an A, but one of the Amiga. The sound for it is as long as it takes to make it a real one.
    waves = 14
    wave_length = round(waves * clock / (period * 440) / 2) * 2
    wave = bytes(round(100 * math.sin(2 * math.pi * waves * i / wave_length)) & 0xFF for i in range(wave_length))
    empty = struct.pack(">22sHBBHH", b"", 0, 0, 0, 0, 1)
    instrument = struct.pack(
        ">22sHBBHH",
        b"sine",
        wave_length // 2,  # all lengths are in words
        0,  # fine tuning
        64,  # volume
        0,  # where the loop begins
        wave_length // 2,
    )
    note = bytes([period >> 8, period & 0xFF, 1 << 4, 0])
    silence = bytes(4)
    end = bytes([0, 0, 0x0D, 0])  # goes on with the next pattern
    rows = [note * 2 + silence * 2] + [silence * 4] * 6 + [end + silence * 3] + [silence * 4] * 56
    return b"".join(
        [
            struct.pack("20s", b"LibreCodecs test"),
            instrument,
            empty * 30,
            bytes([1, 127]),  # one pattern
            bytes(128),  # the order of the patterns
            b"M.K.",
            b"".join(rows),
            wave,
        ]
    )


def nintendo() -> bytes:
    """Two tracks, with 440 and 880 Hz. Nobody knows how long they are."""
    load_address = 0x8000
    clock = 1789773
    timers = [round(clock / (16 * frequency)) - 1 for frequency in (440, 880)]
    table = load_address + 0x40
    init = bytes(
        [
            0x0A,  # ASL A: the number of the track
            0xAA,  # TAX
            *(0xA9, 0x01, 0x8D, 0x15, 0x40),  # LDA #$01, STA $4015: only the first channel
            *(0xA9, 0xBF, 0x8D, 0x00, 0x40),  # LDA #$BF, STA $4000: a square wave at full volume
            *(0xA9, 0x08, 0x8D, 0x01, 0x40),  # LDA #$08, STA $4001: always the same frequency
            *(0xBD, table & 0xFF, table >> 8, 0x8D, 0x02, 0x40),  # LDA table,X, STA $4002
            *(0xBD, (table + 1) & 0xFF, table >> 8, 0x8D, 0x03, 0x40),  # LDA table+1,X, STA $4003
            0x60,  # RTS
        ]
    )
    play = bytes([0x60])
    code = init + play
    code = code.ljust(table - load_address, b"\0") + struct.pack("<2H", *timers)
    header = struct.pack(
        "<5sBBBHHH32s32s32sH8sHBB4s",
        b"NESM\x1a",
        1,
        len(timers),  # tracks
        1,  # the first one
        load_address,
        load_address,  # INIT
        load_address + len(init),  # PLAY
        b"The Game",
        b"The Composer",
        b"2026 Nobody",
        16639,  # microseconds between two calls of PLAY
        bytes(8),
        19997,
        0,
        0,
        bytes(4),
    )
    return header + code


def master_system() -> bytes:
    """A second of 440 Hz, with nothing to repeat, compressed as usual."""
    clock = 3579545
    tone = round(clock / (32 * 440))
    samples = 44100
    commands = bytes(
        [
            *(0x50, 0x80 | tone & 0x0F, 0x50, tone >> 4),  # the first channel
            *(0x50, 0x90),  # at full volume
            *(0x50, 0xBF, 0x50, 0xDF, 0x50, 0xFF),  # the others are silent
            *(0x61, samples & 0xFF, samples >> 8),  # wait
            0x66,  # the end
        ]
    )
    header = bytearray(0x40)
    struct.pack_into("<4sIII", header, 0, b"Vgm ", len(header) + len(commands) - 4, 0x150, clock)
    struct.pack_into("<I", header, 0x18, samples)
    struct.pack_into("<I", header, 0x34, 0x0C)  # where the commands begin, counted from here
    return gzip.compress(bytes(header) + commands, mtime=0)


def main() -> None:
    folder = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).parent)
    for name, data in {
        "music.mod": module(),
        "music.nsf": nintendo(),
        "music.vgz": master_system(),
    }.items():
        (folder / name).write_bytes(data)
        print(f"{name:<24} {len(data):8,} bytes")


if __name__ == "__main__":
    main()
