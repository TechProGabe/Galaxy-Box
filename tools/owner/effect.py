#!/usr/bin/env python3
"""Prints how the particles of an effect are drawn: colors, blending, alpha test, depth, and what is in their textures.

  effect.py --pack FOLDER BringBubble       every effect whose name, group or place in the game's lists has this word in it

For a glitch that somebody saw. The names and numbers are from your disc: for reading and telling, not for the repository. The pack is
only read. Of each texture it says what the middle and the outermost texels are, as red, green, blue and alpha: a square around a round
thing is an edge that isn't clear, or a blend that doesn't look at alpha. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import re
import struct
import sys
from pathlib import Path

from check_pack import Pack

MODES = ("replaced", "blended", "logic")
FACTORS = ("0", "1", "src/dst color", "1-src/dst color", "dst color", "1-dst color", "src alpha", "1-src alpha", "dst alpha", "1-dst alpha")
TESTS = ("never", "<", "<=", "=", "!=", ">=", ">", "always")
JOINS = ("and", "or", "xor", "xnor")
COLORS = ("tex", "prim * tex", "prim + tex * (1 - prim)", "env to prim by tex", "env + tex * prim", "prim")   # JPABaseShape::st_ca
ALPHAS = ("tex * prim", "prim")                                                                                # st_aa
SHAPES = ("point", "line", "billboard", "directed", "crossed", "rope", "crossed rope", "turned", "crossed turned", "directed board", "upright")
GX = {0: "I4", 1: "I8", 2: "IA4", 3: "IA8", 4: "RGB565", 5: "RGB5A3", 6: "RGBA8", 8: "C4", 9: "C8", 10: "C14", 14: "CMPR"}
NV = {0: "Y8", 1: "AY8", 2: "A1R5G5B5", 4: "A4R4G4B4", 5: "R5G6B5", 6: "A8R8G8B8", 0x0C: "DXT1", 0x0F: "DXT5", 0x19: "A8", 0x1A: "A8Y8", 0x10: "A1R5G5B5",
      0x11: "R5G6B5", 0x12: "A8R8G8B8", 0x13: "Y8", 0x1B: "AY8", 0x1D: "A4R4G4B4", 0x1F: "A8", 0x20: "A8Y8",
      0x28: "G8B8", 0x17: "G8B8"}
FLAGS = ("linear", "padded", "resized", "alpha from blue", "black holes", "levels made", "has alpha", "one-bit alpha", "offsets", "stored again as offsets")
WRAPS = ("clamped", "repeated", "mirrored")


def table(data):
    """The rows of a .bcsv in the console's byte order, columns by number: the texts and the whole numbers in it."""
    rows, columns, at, size = struct.unpack_from("<4I", data)
    fields = [struct.unpack_from("<IIHBB", data, 16 + 12 * i) for i in range(columns)]
    texts = at + rows * size

    def text(place):
        return data[place:data.index(b"\0", place)].decode("shift_jis", "replace")

    def cell(row, field):
        _, mask, offset, shift, kind = field
        place = at + row * size + offset
        if kind == 6:
            return text(texts + struct.unpack_from("<I", data, place)[0])
        if kind == 1:
            return text(place)
        if kind == 2:
            return struct.unpack_from("<f", data, place)[0]
        wide = {4: "<H", 5: "<B"}.get(kind, "<I")
        return (struct.unpack_from(wide, data, place)[0] & mask) >> shift
    return [[cell(row, field) for field in fields] for row in range(rows)]


def five_six_five(c):
    r, g, b = c >> 11, c >> 5 & 63, c & 31
    return r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2


def texel(data, name, linear, w, h, x, y):
    """(r, g, b, a) as the chip's unit gives it, without what the flags change."""
    if name in ("DXT1", "DXT5"):
        at = ((y // 4) * ((w + 3) // 4) + x // 4) * (8 if name == "DXT1" else 16)
        alpha = 255
        if name == "DXT5":
            a, b, bits = data[at], data[at + 1], int.from_bytes(data[at + 2:at + 8], "little")
            steps = [a, b, *([(a * (7 - i) + b * i) // 7 for i in range(1, 7)] if a > b else [*((a * (5 - i) + b * i) // 5 for i in range(1, 5)), 0, 255])]
            alpha, at = steps[bits >> 3 * (y % 4 * 4 + x % 4) & 7], at + 8
        one, two, bits = struct.unpack_from("<HHI", data, at)
        a, b, n = five_six_five(one), five_six_five(two), bits >> 2 * (y % 4 * 4 + x % 4) & 3
        if n < 2:
            return *(b if n else a), alpha
        if one > two or name == "DXT5":
            return *((p * (4 - n) + q * (n - 1)) // 3 for p, q in zip(a, b)), alpha
        return (*((p + q) // 2 for p, q in zip(a, b)), 255) if n == 2 else (0, 0, 0, 0)
    unit = {"Y8": 1, "AY8": 1, "A8": 1, "A8R8G8B8": 4}.get(name, 2)
    if linear:
        at = y * ((w * unit + 63) // 64 * 64) + x * unit
    else:
        at, bit, to = 0, 1, 1
        while bit < w or bit < h:
            if bit < w:
                at, to = at | (to if x & bit else 0), to * 2
            if bit < h:
                at, to = at | (to if y & bit else 0), to * 2
            bit *= 2
        at *= unit
    v = int.from_bytes(data[at:at + unit], "little")
    return {"Y8": lambda: (v, v, v, 255), "AY8": lambda: (v, v, v, v), "A8": lambda: (255, 255, 255, v),
            "A8Y8": lambda: (v & 255, v & 255, v & 255, v >> 8), "A8R8G8B8": lambda: (v >> 16 & 255, v >> 8 & 255, v & 255, v >> 24),
            "R5G6B5": lambda: (*five_six_five(v), 255), "G8B8": lambda: (v & 255, v >> 8, v & 255, v >> 8), "A4R4G4B4": lambda: tuple((v >> n & 15) * 17 for n in (8, 4, 0, 12)),
            "A1R5G5B5": lambda: (*((v >> n & 31) * 255 // 31 for n in (10, 5, 0)), 255 * (v >> 15))}[name]()


def texture(data, pixels, at, bends=False):
    name = data[at + 0x0C:at + 0x20].split(b"\0")[0].decode("ascii", "replace")
    record = at + 0x20 + struct.unpack_from("<I", data, at + 0x20 + 0x1C)[0]
    if bends and struct.unpack_from("<I", data, record + 8)[0] & 1 << 9:
        record += 64
    levels, _, _ = data[record + 5:record + 8]
    flags, code = struct.unpack_from("<II", data, record + 8)
    offset, _, _, source_w, source_h, w, h = struct.unpack_from("<3I4H", data, record + 0x24)
    gx, palette, wrap_s, wrap_t = data[record + 0x38:record + 0x3C]
    code = code >> 8 & 0xFF
    kind = NV.get(code, f"format {code:#x}")
    said = f"{name}: {GX.get(gx, gx)}{'' if palette == 255 else f' with palette {palette}'} {source_w}x{source_h}, on the console {kind} {w}x{h}, {levels} levels, " \
           f"{WRAPS[wrap_s]}/{WRAPS[wrap_t]}, {', '.join(n for i, n in enumerate(FLAGS) if flags >> i & 1) or 'no flags'}"
    if kind not in NV.values() or not pixels:
        return said
    if flags & 2:
        w, h = source_w, source_h

    def seen(places):
        found = [texel(pixels[offset:], kind, flags & 1, *struct.unpack_from("<2H", data, record + 0x34), x, y) for x, y in places]
        found = [(*c[:3], c[2]) if flags & 8 else c for c in found]
        return " ".join(f"{n} {min(c[i] for c in found)}-{max(c[i] for c in found)}" for i, n in enumerate("rgba"))
    edge = [(x, y) for x in range(w) for y in (0, h - 1)] + [(x, y) for y in range(h) for x in (0, w - 1)]
    every = [(x, y) for y in range(h) for x in range(w)]
    return f"{said}\n        outermost texels: {seen(edge)}; corners: {seen([(0, 0), (w - 1, 0), (0, h - 1), (w - 1, h - 1)])}; all: {seen(every)}"


def yaz0(data):
    size, at, out = *struct.unpack_from(">I", data, 4), 16, bytearray()
    while len(out) < size:
        code, at = data[at], at + 1
        for bit in range(7, -1, -1):
            if len(out) >= size:
                break
            if code >> bit & 1:
                out.append(data[at])
                at += 1
                continue
            word, at = data[at] << 8 | data[at + 1], at + 2
            length = (word >> 12) + 2
            if length == 2:
                length, at = data[at] + 0x12, at + 1
            for _ in range(length):
                out.append(out[-(word & 0xFFF) - 1])
    return bytes(out)


def plain(data):
    """particles.jpc as before version 3 of the pack, which has its effects in packed groups (prep/core/src/conv/jpc.rs)."""
    if data[4:8] != b"G1-2":
        return data
    count, _, textures, groups = struct.unpack_from("<HHII", data, 8)
    table = 20 + (count * 2 + 3 & ~3)
    places = [struct.unpack_from("<I", data, table + 8 * i)[0] for i in range(groups + 1)]
    effects = b"".join(yaz0(data[a:b]) for a, b in zip(places, places[1:]))
    return data[:12] + struct.pack("<I", 16 + len(effects)) + effects + data[textures:]


def resources(data):
    """{number: {block: its place}}, and the places of the textures"""
    count, textures, at = *struct.unpack_from("<HH", data, 8), 16
    found = {}
    for _ in range(count):
        number, blocks = struct.unpack_from("<HH", data, at)
        at += 8
        mine = found.setdefault(number, {})
        for _ in range(blocks):
            kind, size = struct.unpack_from("<II", data, at)
            mine[struct.pack(">I", kind).decode("ascii")] = at
            at += size
    at = struct.unpack_from("<I", data, 12)[0]
    return found, [at + 0x40 * i for i in range(textures)]


def tell(data, pixels, blocks, textures):
    at, ids = blocks["BSP1"], blocks.get("TDB1")
    flags, = struct.unpack_from("<I", data, at + 8)
    blend, test, ref0, ref1, depth, animated, frames, index, color = struct.unpack_from("<H8B", data, at + 0x18)
    kind = flags & 15
    lines = [f"    {SHAPES[kind] if kind < len(SHAPES) else kind}, {struct.unpack_from('<2f', data, at + 0x10)} large, flags {flags:08x}",
             f"    color: {COLORS[min(flags >> 15 & 7, 5)]}; alpha: {ALPHAS[flags >> 18 & 1]}; prim {data[at + 0x26:at + 0x2A].hex(' ')}"
             f"{', moving' if color & 2 else ''}; env {data[at + 0x2A:at + 0x2E].hex(' ')}{', moving' if color & 8 else ''}",
             f"    {MODES[min(blend & 3, 2)]}: src * {FACTORS[min(blend >> 2 & 15, 9)]} + dst * {FACTORS[min(blend >> 6 & 15, 9)]}; alpha {TESTS[test & 7]} {ref0} "
             f"{JOINS[test >> 3 & 3]} {TESTS[test >> 5]} {ref1}; depth {'tested ' + TESTS[depth >> 1 & 7] if depth & 1 else 'not tested'}{', written' if depth & 16 else ''}"]
    extra = [words for bit, words in ((20, "ITS TEXTURE IS THROWN ON IT FROM THE CAMERA"), (24, "the texture moves"), (25, "twice across"), (26, "twice down"),
                                      (27, "the parent isn't drawn"), (28, "the children aren't drawn")) if flags >> bit & 1]
    lines += ["    " + ", ".join(extra)] if extra else []

    def show(what, n, bends=False):
        n = struct.unpack_from("<H", data, ids + 8 + 2 * n)[0] if ids else -1
        lines.append(f"    {what} {n}, {texture(data, pixels, textures[n], bends)}" if 0 <= n < len(textures) else f"    {what}: none")
    if animated & 1:
        for i, n in enumerate(data[at + 0x34:at + 0x34 + frames]):
            show(f"picture {i}: texture", n)
    else:
        show("texture", index)
    if "SSP1" in blocks:
        lines.append(f"    has children, flags {struct.unpack_from('<I', data, blocks['SSP1'] + 8)[0]:08x}")
        show("the children's texture", data[blocks["SSP1"] + 0x45])
    if "ETX1" in blocks:
        at = blocks["ETX1"]
        flags, *matrix = struct.unpack_from("<I6f", data, at + 8)
        if flags & 1:
            lines.append(f"    BENT by the matrix {[round(v, 4) for v in matrix]} * 2^{struct.unpack_from('<b', data, at + 0x24)[0]}")
            show("bent by texture", data[at + 0x25], True)
        if flags & 0x100:
            show("times a second texture", data[at + 0x26])
    return lines


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--pack", type=Path, required=True)
    parser.add_argument("words", nargs="+")
    options = parser.parse_args()
    pack = Pack(options.pack)

    def read(path):
        entry = pack.files.get("particledata/effect.arc/" + path)
        return pack.read(*entry[1:]) if entry else b""
    words = [word.lower() for word in options.words]
    names = [next(cell for cell in row if isinstance(cell, str)) for row in table(read("particlenames.bcsv"))]
    wanted = {name for name in names if any(word in name.lower() for word in words)}
    for row in table(read("autoeffectlist.bcsv")):
        texts = [cell for cell in row if isinstance(cell, str)]
        if any(word in text.lower() for word in words for text in texts):
            print("in the list:", *(cell if isinstance(cell, str) else round(cell, 4) for cell in row), sep=" | ")
            # The list says Splash, and the effects of it are Splash00, Splash01 and so on
            wanted |= {name for name in names for text in texts for word in text.split() if name == word or re.fullmatch(re.escape(word) + r"\d\d", name)}
    data, pixels = plain(read("particles.jpc")), read("particles.jpc/pixels")
    found, textures = resources(data)
    for name in sorted(wanted):
        print(f"\n{name}, number {names.index(name)}")
        print("\n".join(tell(data, pixels, found[names.index(name)], textures)) if names.index(name) in found else "    isn't in particles.jpc")
    if not wanted:
        print("no effect has such a name")
    return 0 if wanted else 1


if __name__ == "__main__":
    sys.exit(main())
