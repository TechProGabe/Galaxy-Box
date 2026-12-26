"""PPM to PNG, for looking at the test pages. SPDX-License-Identifier: GPL-3.0-or-later"""
import struct
import zlib


def convert(ppm, png):
    with open(ppm, "rb") as f:
        kind, width, height, most = f.readline().split()     # test_nv2a.cpp writes them on one line
        width, height, most = int(width), int(height), int(most)
        data = f.read()
    if kind != b"P6" or most != 255:
        raise ValueError(ppm)
    rows = b"".join(b"\0" + data[y * width * 3:(y + 1) * width * 3] for y in range(height))

    def chunk(name, body):
        return struct.pack(">I", len(body)) + name + body + struct.pack(">I", zlib.crc32(name + body))

    with open(png, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))
