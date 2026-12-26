#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Turns our own pictures in assets/ into what the Xbox's dashboard shows.

    python3 src/sdk/nand/save_image.py              write save_image.inc, the picture of a save, compiled into the program
    python3 src/sdk/nand/save_image.py --check      fail if that file doesn't match assets/save_image.png
    python3 src/sdk/nand/save_image.py --xbx DIR    write DIR/SaveImage.xbx and DIR/TitleImage.xbx, for imagebld's
                                                    /DEFAULTSAVEIMAGE: and /TITLEIMAGE:

The format is a packed Direct3D resource: "XPR0", sizes, a texture's five words, and from 2048 on the DXT1 blocks. Only whole
numbers are used, so every computer writes the same bytes.
"""
import argparse
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import make_art  # noqa: E402

HEADER = 2048


def pack(p):
    return (p[0] * 31 + 127) // 255 << 11 | (p[1] * 63 + 127) // 255 << 5 | (p[2] * 31 + 127) // 255


def unpack(c):
    return (c >> 11) * 255 // 31, (c >> 5 & 63) * 255 // 63, (c & 31) * 255 // 31


def block(pixels):
    """The two colours of the block whose line fits best, out of every pair. 120 pairs of 16 pixels are quick enough."""
    best = None
    colours = sorted({pack(p) for p in pixels}, reverse=True)
    pairs = [(a, b) for i, a in enumerate(colours) for b in colours[i + 1:]] or [(colours[0], colours[0])]
    for a, b in pairs:
        one, two = unpack(a), unpack(b)
        table = [one, two, tuple((2 * x + y) // 3 for x, y in zip(one, two)), tuple((x + 2 * y) // 3 for x, y in zip(one, two))]
        if a == b:
            table = table[:1]  # equal colours select another mode, in which the first entry is the same
        error = bits = 0
        for i, p in enumerate(pixels):
            miss, index = min((sum((x - y) ** 2 for x, y in zip(p, entry)), k) for k, entry in enumerate(table))
            error += miss
            bits |= index << 2 * i
        if best is None or error < best[0]:
            best = error, a, b, bits
    return struct.pack("<HHI", *best[1:])


def dxt1(name):
    w, h, rgba = make_art.png_decode((ROOT / "assets" / name).read_bytes())
    at = lambda x, y: tuple(rgba[4 * (y * w + x):4 * (y * w + x) + 3])
    return w, b"".join(block([at(x + i % 4, y + i // 4) for i in range(16)]) for y in range(0, h, 4) for x in range(0, w, 4))


def xpr(size, data):
    power = size.bit_length() - 1
    form = 0x0C << 8 | 1 << 16 | power << 20 | power << 24 | 0x29  # DXT1, one level, two-dimensional
    head = struct.pack("<4s8I", b"XPR0", HEADER + len(data), HEADER, 0x00040001, 0, 0, form, 0, 0xFFFFFFFF)
    return head.ljust(HEADER, b"\0") + data


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--xbx", type=Path)
    args = parser.parse_args()
    if args.xbx:
        args.xbx.mkdir(parents=True, exist_ok=True)
        for source, name in (("save_image.png", "SaveImage.xbx"), ("title_image.png", "TitleImage.xbx")):
            (args.xbx / name).write_bytes(xpr(*dxt1(source)))
        return
    data = dxt1("save_image.png")[1]
    words = struct.unpack(f"<{len(data) // 4}I", data)
    text = "// assets/save_image.png as DXT1. Written by save_image.py; don't edit.\n"
    text += "".join(" ".join(f"0x{word:08x}," for word in words[i:i + 10]) + "\n" for i in range(0, len(words), 10))
    target = HERE / "save_image.inc"
    if args.check:
        if not target.exists() or target.read_text(encoding="ascii") != text:
            sys.exit("save_image.inc is out of date: run python3 src/sdk/nand/save_image.py")
        return
    target.write_text(text, encoding="ascii", newline="\n")


if __name__ == "__main__":
    main()
