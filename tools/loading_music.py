#!/usr/bin/env python3
"""Makes the loading screen's music out of a WAV file.

    python3 tools/loading_music.py SONG.wav LOADING.GXM

Put LOADING.GXM beside default.xbe. It plays while the game files are checked, and begins anew when it is over. Without the file
the loading screen is silent. The song: 16 bits, stereo or mono, 8,000 to 48,000 Hz. Best is 48,000 Hz, which the sound chip
plays as it is. Three minutes are about 10 MB, and are read a piece at a time.

Only the samples are read. Names, tags and pictures in the WAV don't get into the new file, and nothing about this computer or
the time does: the same samples always give the same bytes.

The file: 512 bytes of head (KIND below, the rest zeros), then rows. A row is ROW bytes of the left side and as many of the right, each
in blocks of Xbox ADPCM: 64 samples in 36 bytes, docs/audio-format.md. src/hw/loading_music.cpp reads it. ROW is a whole number of blocks
and of the disk's sectors, so the disk can write it straight into the sound chip's memory.
"""

import argparse
import array
import hashlib
import struct
import sys
import wave
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

KIND = struct.Struct("<8sIII")  # name with the version, rate in Hz, bytes of one side in a row, rows
NAME = b"GXMUSIC1"
SECTOR, BLOCK, SAMPLES = 512, 36, 64
ROW = 28 * SECTOR * BLOCK // 4  # 129,024: 4.8 s at 48,000 Hz
ROW_SAMPLES = ROW // BLOCK * SAMPLES

STEPS = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173,
    190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818,
    18500, 20350, 22385, 24623, 27086, 29794, 32767]
MOVES = (-1, -1, -1, -1, 2, 4, 6, 8)


def encode(samples):
    """Whole blocks of one side. Each begins with a sample as it is, and with the step that the block before ended with."""
    out = bytearray(len(samples) // SAMPLES * BLOCK)
    steps, moves = STEPS, MOVES
    index = 0
    at = 0
    for first in range(0, len(samples), SAMPLES):
        value = samples[first]
        out[at], out[at + 1], out[at + 2] = value & 255, value >> 8 & 255, index
        place, high = at + 4, False
        for wanted in samples[first + 1:first + SAMPLES]:
            step = steps[index]
            off = wanted - value
            code = 0
            if off < 0:
                off, code = -off, 8
            size = min(off * 4 // step, 7)
            change = (step >> 3) + (step >> 2 if size & 1 else 0) + (step >> 1 if size & 2 else 0) + (step if size & 4 else 0)
            value = max(value - change, -32768) if code else min(value + change, 32767)
            index = min(max(index + moves[size], 0), 88)
            if high:
                out[place] |= (code | size) << 4
                place += 1
            else:
                out[place] = code | size
            high = not high
        at += BLOCK
    return bytes(out)


def read(path):
    """The rate, and the samples of the left and the right side."""
    try:
        with wave.open(str(path), "rb") as song:
            sides, width, rate, frames = song.getnchannels(), song.getsampwidth(), song.getframerate(), song.getnframes()
            if width != 2 or sides not in (1, 2) or not 8000 <= rate <= 48000:
                raise ValueError(f"{sides} sides of {width * 8} bits at {rate} Hz. It has to be 16 bits, stereo or mono, 8,000 to 48,000 Hz")
            samples = array.array("h", song.readframes(frames))
    except (wave.Error, EOFError) as error:
        raise ValueError(f"not a WAV file that can be read: {error}") from None
    if sys.byteorder == "big":
        samples.byteswap()
    if not samples:
        raise ValueError("there is no sound in it")
    return rate, samples[::sides], samples[sides - 1::sides]


def convert(rate, left, right):
    rows = -(-len(left) // ROW_SAMPLES)
    silence = array.array("h", bytes(2 * (rows * ROW_SAMPLES - len(left))))
    with ProcessPoolExecutor(2) as pool:
        sides = list(pool.map(encode, (left + silence, right + silence)))
    out = bytearray(KIND.pack(NAME, rate, ROW, rows).ljust(SECTOR, b"\0"))
    for row in range(rows):
        for side in sides:
            out += side[row * ROW:(row + 1) * ROW]
    return bytes(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("song", type=Path)
    parser.add_argument("out", type=Path)
    options = parser.parse_args()
    try:
        rate, left, right = read(options.song)
    except (OSError, ValueError) as error:
        sys.exit(f"{options.song}: {error}")
    made = convert(rate, left, right)
    options.out.write_bytes(made)
    print(f"{options.out}: {len(left) / rate:.1f} s at {rate} Hz, {len(made)} bytes, SHA-256 {hashlib.sha256(made).hexdigest()}")


if __name__ == "__main__":
    main()
