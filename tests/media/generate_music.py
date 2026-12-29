#!/usr/bin/env python3
"""Generates music that consists of notes: a tracker module, what the sound chips of two consoles played, and a song in
MIDI with its words.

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


def karaoke() -> bytes:
    """The beginning of a song that everybody knows, with a bass and the words. The sounds for it are in Windows."""
    quarter = 480
    lines = [
        ([60, 62, 64, 60], [1, 1, 1, 1], ["\\Fra", " Mar", "ti", "no"]),
        ([60, 62, 64, 60], [1, 1, 1, 1], ["/cam", "pa", "na", "ro"]),
        ([64, 65, 67], [1, 1, 2], ["/dor", "mi", " tu?"]),
    ]

    def number(value: int) -> bytes:
        result = [value & 0x7F]
        while value := value >> 7:
            result.insert(0, value & 0x7F | 0x80)
        return bytes(result)

    def track(messages: list[tuple[int, bytes]]) -> bytes:
        body = b""
        last = 0
        for time, message in sorted(messages, key=lambda item: item[0]):
            body += number(time - last) + message
            last = time
        body += bytes([0, 0xFF, 0x2F, 0])
        return b"MTrk" + struct.pack(">I", len(body)) + body

    def text(kind: int, content: str) -> bytes:
        return bytes([0xFF, kind, len(content)]) + content.encode("ascii")

    tempo = bytes([0xFF, 0x51, 3]) + (250_000).to_bytes(3, "big")  # microseconds for a quarter note
    melody = [(0, bytes([0xC0, 73]))]  # a flute
    bass = [(0, bytes([0xC1, 33]))]
    words = [(0, text(1, "@KMIDI KARAOKE FILE")), (0, text(1, "@TFra Martino")), (0, text(1, "@TTraditional"))]
    time = 0
    for keys, lengths, syllables in lines:
        for key, length, syllable in zip(keys, lengths, syllables):
            words.append((time, text(1, syllable)))
            melody.append((time, bytes([0x90, key + 12, 100])))
            melody.append((time + length * quarter - 60, bytes([0x80, key + 12, 0])))
            time += length * quarter
    for beat in range(time // quarter):
        bass.append((beat * quarter, bytes([0x91, 36 if beat % 2 == 0 else 43, 90])))
        bass.append((beat * quarter + 200, bytes([0x81, 36 if beat % 2 == 0 else 43, 0])))
    tracks = [track([(0, tempo)]), track(melody), track(bass), track(words)]
    return b"MThd" + struct.pack(">IHHH", 6, 1, len(tracks), quarter) + b"".join(tracks)


def main() -> None:
    folder = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).parent)
    for name, data in {
        "music.mod": module(),
        "music.nsf": nintendo(),
        "music.vgz": master_system(),
        "song.kar": karaoke(),
    }.items():
        (folder / name).write_bytes(data)
        print(f"{name:<24} {len(data):8,} bytes")


if __name__ == "__main__":
    main()
