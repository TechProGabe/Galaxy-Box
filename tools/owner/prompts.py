#!/usr/bin/env python3
"""Lists every place where the game shows a picture of a control: pictures in its texts, in its picture font and in its layouts.

  prompts.py --pack FOLDER --out FOLDER        writes three kinds of files there

  prompts.txt         the picture font's characters with their sizes, which texts and layouts use which of them, and the layouts' pictures
  picture-font.png    every character of the picture font at three times its size, with its number below
  layouts-1.png ...   the layouts' pictures, with their numbers as in prompts.txt
  texts.txt           only with --texts 51 49: the game's own words around these characters of the picture font, to see what a Remote is for there

Somebody has to look at the pictures: which of them show a Remote, a Nunchuk or a button is in no table. ALL OF IT IS FROM YOUR DISC: names,
and in the pictures the game's art. For looking and telling, never for the repository. The pack is only read. Without --texts
no text of the game is written out.
The two kinds of numbers: a tag's number in a text is the character's minus 48. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import collections
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from check_pack import Pack  # noqa: E402
from effect import NV, table, texel  # noqa: E402
from make_art import png_encode  # noqa: E402

FONT = "layoutdata/font.arc/picturefont.brfnt"
DOTS = ("111101101101111", "010110010010111", "111001111100111", "111001111001111", "101101111001001", "111100111001111", "111100111101111",
        "111001001001001", "111101111101111", "111101111001111")
BACK = (90, 110, 150)
CELL, ACROSS, DOWN = 144, 8, 6


class Picture:
    def __init__(self, w, h):
        self.w, self.h, self.rgba = w, h, bytearray((*BACK, 255) * (w * h))

    def put(self, x, y, c):
        if 0 <= x < self.w and 0 <= y < self.h:
            at = (y * self.w + x) * 4
            for i in range(3):
                self.rgba[at + i] = (self.rgba[at + i] * (255 - c[3]) + c[i] * c[3]) // 255

    def number(self, x, y, n):
        for digit in str(n):
            for i, dot in enumerate(DOTS[int(digit)]):
                if dot == "1":
                    for k in range(4):
                        self.put(x + i % 3 * 2 + k % 2, y + i // 3 * 2 + k // 2, (255, 255, 0, 255))
            x += 8

    def write(self, path):
        path.write_bytes(png_encode(self.w, self.h, bytes(self.rgba)))


class Texture:
    """A record (include/gxb/texture.h) at `at`, and its pixels."""

    def __init__(self, data, pixels, at):
        self.flags, code = struct.unpack_from("<II", data, at + 8)
        self.kind, self.palette = "P8" if code >> 8 & 0xFF == 0x0B else NV.get(code >> 8 & 0xFF), data[at + 7]
        offset, size = struct.unpack_from("<II", data, at + 0x24)
        self.w, self.h, self.stored_w, self.stored_h = struct.unpack_from("<4H", data, at + 0x30)
        self.texels = pixels[offset:offset + size]

    def look(self, x, y):
        if not self.flags & 2:  # not only padded, so maybe stored in another size
            x, y = x * self.stored_w // self.w, y * self.stored_h // self.h
        if self.kind is None:
            return 255, 0, 255, 255
        if self.kind == "P8":  # GXB_TEX_PALETTE_*
            v = texel(self.texels, "Y8", self.flags & 1, self.stored_w, self.stored_h, x, y)[0]
            low, high = (v & 15) * 17, (v >> 4) * 17
            return (low, low, low, high) if self.palette == 1 else (low,) * 4 if self.palette == 2 else (high,) * 4
        c = texel(self.texels, self.kind, self.flags & 1, self.stored_w, self.stored_h, x, y)
        return (*c[:3], c[2]) if self.flags & 8 else c


def blocks(data):
    """(name, place, size) of a layout's, an animation's or a font's blocks. The names are numbers in the console's byte order."""
    at, = struct.unpack_from("<H", data, 12)
    count, = struct.unpack_from("<H", data, 14)
    for _ in range(count):
        name, size = data[at:at + 4], struct.unpack_from("<I", data, at + 4)[0]
        yield (name[::-1] if name[3:4].isalpha() and not name[0:1].isalpha() else name).decode("latin-1"), at, size
        at += size


def text(data, at):
    return data[at:data.index(b"\0", at)].decode("shift_jis", "replace")


def pictures_in(data, at, end=None):
    """The numbers of the picture tags in a UTF-16 text, and the lengths of its lines, tags aside. A number counts as a character."""
    found, line, lines = [], 0, []
    end = len(data) if end is None else end
    while at + 1 < end:
        c, = struct.unpack_from("<H", data, at)
        if c == 0x1A:
            size, group, number = struct.unpack_from("<BBH", data, at + 2)
            if group == 3:
                found.append((number, len(lines) + 1, line))
                line += 1
            at += max(size, 6)
            continue
        at += 2
        if not c:
            break
        if c == 10:
            lines.append(line)
            line = 0
        else:
            line += 1
    return found, [*lines, line]


class Font:
    def __init__(self, data, pixels):
        at = next(at for name, at, _ in blocks(data) if name in ("FINF", "FNIF"))
        self.feed, self.other = struct.unpack_from("<bH", data, at + 9)[0], struct.unpack_from("<H", data, at + 10)[0]
        self.default = struct.unpack_from("<bBb", data, at + 12)
        glyph, width, codes = struct.unpack_from("<3I", data, at + 16)
        self.height, self.width, self.ascent = data[at + 28:at + 31]
        self.cell_w, self.cell_h, self.baseline, self.max_w, size, sheets, self.format, self.across, self.down, self.sheet_w, self.sheet_h, records = \
            struct.unpack_from("<BBbBIHHHHHHI", data, glyph)
        self.sheets = [Texture(data, pixels, records + i * size) for i in range(sheets)]
        self.glyphs, self.widths = {}, {}
        while codes:
            first, last, way, _, following = struct.unpack_from("<4HI", data, codes)
            info = codes + 12
            if way == 0:
                start, = struct.unpack_from("<H", data, info)
                self.glyphs.update({c: start + c - first for c in range(first, last + 1)})
            elif way == 1:
                self.glyphs.update({c: struct.unpack_from("<H", data, info + 2 * (c - first))[0] for c in range(first, last + 1)})
            else:
                count, = struct.unpack_from("<H", data, info)
                self.glyphs.update(struct.unpack_from("<HH", data, info + 2 + 4 * i) for i in range(count))
            codes = following
        self.glyphs = {c: g for c, g in sorted(self.glyphs.items()) if g != 0xFFFF}
        while width:
            first, last, following = struct.unpack_from("<HHI", data, width)
            self.widths.update({g: struct.unpack_from("<bBb", data, width + 8 + 3 * (g - first)) for g in range(first, last + 1)})
            width = following

    def look(self, glyph, x, y):
        sheet, inside = divmod(glyph, self.across * self.down)
        down, across = divmod(inside, self.across)
        return self.sheets[sheet].look(across * (self.cell_w + 1) + 1 + x, down * (self.cell_h + 1) + 1 + y)


def tell_font(font, uses, out):
    cells = [(c, g, [[font.look(g, x, y) for x in range(font.cell_w)] for y in range(font.cell_h)]) for c, g in font.glyphs.items()]
    say = [f"picture font: cells {font.cell_w}x{font.cell_h}, baseline {font.baseline}, font {font.width}x{font.height}, ascent {font.ascent}, line {font.feed}; "
           f"{len(font.sheets)} sheets {font.sheet_w}x{font.sheet_h}, {font.across}x{font.down} cells, GX format {font.format}, stored as "
           f"{sorted({str(s.kind) for s in font.sheets})}",
           "number, tag, glyph, left, width, step, where it isn't clear (left, top, right, bottom), used in texts, in layouts"]
    size, across = (font.cell_w * 3 + 12, font.cell_h * 3 + 24), 10
    picture = Picture(across * size[0], (len(cells) + across - 1) // across * size[1])
    for i, (code, glyph, rows) in enumerate(cells):
        ink = [(x, y) for y, row in enumerate(rows) for x, c in enumerate(row) if c[3] > 16]
        box = (min(x for x, _ in ink), min(y for _, y in ink), max(x for x, _ in ink) + 1, max(y for _, y in ink) + 1) if ink else ()
        say.append(f"{code} {code - 48} {glyph} {' '.join(map(str, font.widths.get(glyph, font.default)))} {box} "
                   f"{uses['texts'][code]} {uses['layouts'][code]}{' its letter in a program: ' + chr(code) if 48 <= code < 127 else ''}")
        left, top = i % across * size[0] + 6, i // across * size[1] + 4
        for y in range(font.cell_h * 3):
            for x in range(font.cell_w * 3):
                picture.put(left + x, top + y, rows[y // 3][x // 3])
        picture.number(left, top + font.cell_h * 3 + 4, code)
    picture.write(out / "picture-font.png")
    return say


def words_in(data, at, wanted):
    """A text on one line, with the wanted pictures as [51.1], [51.2] and so on, and other tags left out"""
    said, seen = "", collections.Counter()
    while True:
        c, = struct.unpack_from("<H", data, at)
        if not c:
            return said
        if c == 0x1A:
            size, group, number = struct.unpack_from("<BBH", data, at + 2)
            if group == 3 and number + 48 in wanted:
                seen[number + 48] += 1
                said += f"[{number + 48}.{seen[number + 48]}]"
            at += max(size, 6)
            continue
        said += " / " if c == 10 else chr(c)
        at += 2


def messages(pack):
    """(file, name, its bytes, where its text begins) of every message in the pack"""
    for path in sorted(pack.files):
        if not path.endswith(".bmg"):
            continue
        data = pack.read(*pack.files[path][1:])
        at, parts = 0x20, {}
        for _ in range(struct.unpack_from("<I", data, 12)[0]):
            size, = struct.unpack_from("<I", data, at + 4)
            parts["INF1" if data[at:at + 4] in (b"INF1", b"1FNI") else "DAT1" if data[at:at + 4] in (b"DAT1", b"1TAD") else at] = at
            at += size
        names = {}
        ids = pack.files.get(path.rsplit("/", 1)[0] + "/messageid.tbl")
        if ids:
            for row in table(pack.read(*ids[1:])):
                cells, numbers = [c for c in row if isinstance(c, str)], [c for c in row if isinstance(c, int)]
                if cells and numbers:
                    names[numbers[0]] = cells[0]
        count, size = struct.unpack_from("<HH", data, parts["INF1"] + 8)
        for i in range(count):
            start, = struct.unpack_from("<I", data, parts["INF1"] + 16 + i * size)
            yield path, str(names.get(i, i)), data, parts["DAT1"] + 8 + start


def tell_texts(pack, uses, wanted, words):
    say = []
    for path, name, data, at in messages(pack):
        found, lines = pictures_in(data, at)
        if found:
            if any(n + 48 in wanted for n, _, _ in found):
                words.append(f"{path.split('/')[0]} {name}: {words_in(data, at, wanted)}")
            uses["texts"].update(n + 48 for n, _, _ in found)
            say.append(f"{path.split('/')[0]} {name}: " + ", ".join(f"{n + 48} in line {line} after {before}" for n, line, before in found)
                       + f"; lines of {'/'.join(map(str, lines))}")
    return say


def tell_layout(path, data, moves, uses):
    """What it says about one layout, and {picture's file: [pane and size]}"""
    textures, fonts, materials, panes = [], [], [], collections.defaultdict(list)
    say = []
    for name, at, _ in blocks(data):
        if name in ("txl1", "fnl1"):
            count, = struct.unpack_from("<H", data, at + 8)
            (textures if name == "txl1" else fonts).extend(text(data, at + 12 + struct.unpack_from("<I", data, at + 12 + 8 * i)[0]) for i in range(count))
        elif name == "mat1":
            count, = struct.unpack_from("<H", data, at + 8)
            for i in range(count):
                place = at + struct.unpack_from("<I", data, at + 12 + 4 * i)[0]
                maps = struct.unpack_from("<I", data, place + 0x3C)[0] & 15
                materials.append([struct.unpack_from("<H", data, place + 0x40 + 4 * m)[0] for m in range(maps)])
        elif name in ("pic1", "txt1"):
            pane = data[at + 12:at + 28].split(b"\0")[0].decode("shift_jis", "replace")
            x, y, _, _, _, turn, sx, sy, w, h = struct.unpack_from("<10f", data, at + 36)
            box = f"{pane} {w * sx:.0f}x{h * sy:.0f} at {x:.0f},{y:.0f}{f' turned {turn:.0f}' if turn else ''}"
            if name == "pic1":
                material, = struct.unpack_from("<H", data, at + 76 + 16)
                for m in materials[material] if material < len(materials) else ():
                    panes[textures[m].lower() if m < len(textures) else "?"].append(box)
            else:
                _, used, _, font = struct.unpack_from("<4H", data, at + 76)
                start, = struct.unpack_from("<I", data, at + 88)
                fw, fh = struct.unpack_from("<2f", data, at + 100)
                whole = data[at + start:at + start + used] if used else b""
                tags, _ = pictures_in(whole + b"\0\0", 0)
                codes = [n + 48 for n, _, _ in tags]
                if font < len(fonts) and fonts[font].lower() == "picturefont.brfnt":
                    codes += [c for c, in struct.iter_unpack("<H", whole[:len(whole) // 2 * 2]) if c]
                    say.append(f"{path}: {box}: letters of {fw:.0f}x{fh:.0f} from the picture font: {codes or 'none at first'}")
                elif codes:
                    say.append(f"{path}: {box}: pictures {codes} in its own text")
                uses["layouts"].update(codes)
    for where, move in moves:
        for name, at, _ in blocks(move):
            if name == "pai1":
                count, = struct.unpack_from("<H", move, at + 12)
                for i in range(count):
                    panes[text(move, at + 20 + struct.unpack_from("<I", move, at + 20 + 4 * i)[0]).lower()].append(f"put in by {where}")
    return say, panes


def tell_layouts(pack, uses, out):
    archives = collections.defaultdict(dict)
    for path in pack.files:
        if "layoutdata/" in path and ".arc/" in path and not path.endswith("/pixels"):
            archive, name = path.split(".arc/", 1)
            archives[archive + ".arc"][name] = path
    texts, say, shown = [], ["number, file, size, panes with their size and what else shows it"], []
    for archive, files in sorted(archives.items()):
        read = {name: pack.read(*pack.files[path][1:]) for name, path in files.items() if name.endswith((".brlyt", ".brlan", ".tpl"))}
        moves = [(name.rsplit("/", 1)[-1][:-6], data) for name, data in sorted(read.items()) if name.endswith(".brlan")]
        panes = collections.defaultdict(list)
        for name, data in sorted(read.items()):
            if name.endswith(".brlyt"):
                more, mine = tell_layout(f"{archive}/{name}", data, moves, uses)
                texts += more
                for key, value in mine.items():
                    panes[key] += value
        for name, data in sorted(read.items()):
            pixels = pack.files.get(f"{files[name]}/pixels")
            if not name.endswith(".tpl") or not pixels:
                continue
            _, count, entries = struct.unpack_from("<3I", data)
            for i in range(count):
                head, = struct.unpack_from("<I", data, entries + 8 * i)
                picture = Texture(data, pack.read(*pixels[1:]), struct.unpack_from("<I", data, head + 8)[0])
                if picture.w < 12 and picture.h < 12:
                    continue
                shown.append(picture)
                say.append(f"{len(shown)} {archive}/{name} {picture.w}x{picture.h} {picture.kind}: {'; '.join(sorted(set(panes[name.rsplit('/', 1)[-1]]))) or 'no pane'}")
    room = ACROSS * DOWN
    for page in range(0, len(shown), room):
        sheet = Picture(ACROSS * CELL, -(-len(shown[page:page + room]) // ACROSS) * CELL)
        for i, picture in enumerate(shown[page:page + room]):
            left, top = i % ACROSS * CELL + 4, i // ACROSS * CELL + 2
            scale = max(picture.w / (CELL - 10), picture.h / (CELL - 20), 0.5)
            for y in range(int(picture.h / scale)):
                for x in range(int(picture.w / scale)):
                    sheet.put(left + x, top + y, picture.look(int(x * scale), int(y * scale)))
            sheet.number(left, top + CELL - 14, page + i + 1)
        sheet.write(out / f"layouts-{page // room + 1}.png")
    return texts, say


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--pack", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--texts", type=int, nargs="+", default=[], metavar="NUMBER")
    options = parser.parse_args()
    words = []
    pack, uses = Pack(options.pack), {"texts": collections.Counter(), "layouts": collections.Counter()}
    options.out.mkdir(parents=True, exist_ok=True)
    texts = tell_texts(pack, uses, options.texts, words)
    if words:
        (options.out / "texts.txt").write_text("\n".join(words) + "\n", encoding="utf-8")
    in_layouts, pictures = tell_layouts(pack, uses, options.out)
    font = Font(pack.read(*pack.files[FONT][1:]), pack.read(*pack.files[FONT + "/pixels"][1:]))
    lines = [*tell_font(font, uses, options.out), "", f"{len(texts)} texts with pictures", *texts, "",
             f"{len(in_layouts)} layouts' own texts with pictures", *in_layouts, "", f"{len(pictures) - 1} pictures of layouts", *pictures]
    (options.out / "prompts.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"{len(font.glyphs)} characters, {len(texts)} texts, {len(in_layouts)} layouts' texts, {len(pictures) - 1} pictures: {options.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
