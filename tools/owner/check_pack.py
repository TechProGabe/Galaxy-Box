#!/usr/bin/env python3
"""Gives every file of your pack to the console's own checks, and lists all that they refuse.

  check_pack.py --pack FOLDER                   all files
  check_pack.py --pack FOLDER --only .bdl .bck  only names that end so
  check_pack.py ... --out FILE                  the list also into a file. It has names, numbers and the checks' messages, nothing else

Last, the numbers by which archives share pictures: wherever two are equal, so must be the pictures, byte for byte, and their size, format
and mipmaps. This reads all of them, and is left out with --only.

The game stops at the first file that it refuses. This goes on, so one run shows them all. The checks are the program's own code, run on
the made-up console as the game calls them: archive lists, textures and meshes as at the end of a load, models and animations, layouts,
their animations, fonts and texture lists, particles, sound banks, wave tables, packed sequences, and the small tables of the sound. Of
collision the game has no check, so lines are shot through each of them with the game's own function. For cameras, tables of numbers and texts the console has no check; they are counted at the end. Most of those are the tables of
what stands where in a map (jmp/placement/... in a map's archive), which have names without an ending on the disc too. A file is good if nothing is
said about it here, but the game can still trip over it. The pack is only read.

It needs clang++ and a build whose functions are all still there, in build-xbox/debug (--build for another folder):
    GXB_START_GAME=1 GXB_DEVELOPER=1 python3 tools/build.py --debug

Exit code 1: something was refused. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import collections
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CONSOLE = ROOT / "tests" / "console"
SECTOR, HEADER = 2048, 4096  # docs/prep-tool.md, "The pack"
VERSION = int(re.search(r"\bkVersion = (\d+)", (ROOT / "include" / "gxb" / "pack_core.h").read_text(encoding="utf-8"))[1])
ARCHIVE = 2                  # the kind of a list of files
OFFSETS, ONE_WAY = 1 << 8, 1 << 10  # GXB_TEX_* in include/gxb/texture.h
PARTS = ("pixels", "vertices", "commands")
# As tests/console/checks.cpp numbers them
LIST, TEXTURES, MODEL, ANIMATION, LAYOUT, MOVES, FONT, PARTICLES, PALETTE, SOUND, PACKED, COLLISION, TABLES = range(13)
CHECKS = {LIST: "archive list", TEXTURES: "textures", MODEL: "model", ANIMATION: "animation", LAYOUT: "layout", MOVES: "layout animation", FONT: "font",
          PARTICLES: "particles", PALETTE: "texture list", SOUND: "banks and wave tables", PACKED: "packed sequence", COLLISION: "collision"}
SOUND_TABLES = (".bme", ".bmt", ".cit", ".brs", ".bct", ".csw")  # GxbTable's order. A .bmt elsewhere is a model's materials
CHECKS.update({TABLES + i: f"sound's {name}" for i, name in enumerate(SOUND_TABLES)})
BY_START = {b"2D3J": MODEL, b"1D3J": ANIMATION, b"CAPJ": PARTICLES, b"JPAC": PARTICLES}
BY_NAME = {".brlyt": LAYOUT, ".brlan": MOVES, ".brfnt": FONT, ".tpl": PALETTE, ".jpc": PARTICLES, ".kcl": COLLISION}


class Pack:
    """The files of a pack: {path: (kind, sector, bytes)}. The gxprep tool and the console check its hashes; this doesn't."""

    def __init__(self, folder):
        self.folder = folder
        with open(self.part(0), "rb") as f:
            head = f.read(HEADER)
        if head[:8] != b"GXBPACK\0" or struct.unpack_from("<I", head, 8)[0] != VERSION:
            raise ValueError(f"{self.part(0)} isn't a pack of version {VERSION}")
        parts, self.per_part, sectors, toc_size, names_size = struct.unpack_from("<5I", head, 0x10)
        with open(self.part(parts - 1), "rb") as f:
            f.seek(HEADER + (sectors - (parts - 1) * self.per_part) * SECTOR)
            toc = f.read((toc_size + SECTOR - 1) // SECTOR * SECTOR)
            names = f.read(names_size).split(b"\0")
        count = struct.unpack_from("<I", toc, 4)[0]
        self.files = {}
        by_hash = {path_hash(name): name.decode("ascii") for name in names if name}
        for i in range(count):
            key, sector, size, _, kind = struct.unpack_from("<Q3IH", toc, 64 + 24 * i)
            self.files[by_hash[key]] = (kind, sector, size)

    def part(self, number):
        return self.folder / ("GALAXY.GXP" if not number else f"GALAXY.{number:03}")

    def read(self, sector, size):
        data = b""
        while len(data) < size:
            part, inside = divmod(sector * SECTOR + len(data), self.per_part * SECTOR)
            with open(self.part(part), "rb") as f:
                f.seek(HEADER + inside)
                piece = f.read(min(size - len(data), self.per_part * SECTOR - inside))
            if not piece:
                raise ValueError(f"{self.part(part)} is cut off")
            data += piece
        return data


def path_hash(name):
    value = 0xCBF29CE484222325
    for byte in name.lower():
        value = (value ^ byte) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return value


def which_check(path, kind, start, has_parts):
    """The number of the check for a file, or None if the console has none for it."""
    end = os.path.splitext(path)[1]
    if kind == ARCHIVE:
        return LIST
    if path == "audiores/smr.szs":
        return SOUND
    if path.startswith("audiores/"):
        if end in SOUND_TABLES:
            return TABLES + SOUND_TABLES.index(end)
        return PACKED if start == b"Yaz0" else None
    return BY_START.get(start, BY_NAME.get(end, TEXTURES if has_parts else None))


def program(folder):
    cxx = os.environ.get("CXX", "clang++")
    sources = [CONSOLE / "checks.cpp", CONSOLE / "xbox" / "machine.cpp", CONSOLE / "xbox" / "cpu.cpp"]
    flags = ["-std=c++20", "-O2", "-ffp-contract=off", "-Wall", "-Wextra", "-Werror", "-pthread", "-I", ROOT / "include", "-I", ROOT / "src"]
    if subprocess.run([cxx, *flags, *sources, "-o", folder / "checks"]).returncode:
        sys.exit("tests/console/checks.cpp doesn't build")
    return folder / "checks"


class Console:
    """One made-up console, that takes a file at a time."""

    def __init__(self, exe, build):
        self.command, self.process = [exe, build], None

    def ask(self, check, pieces):
        if not self.process:
            self.process = subprocess.Popen(self.command, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        answer = b""
        try:
            self.process.stdin.write(struct.pack("<5I", check, *map(len, pieces)) + b"".join(pieces))
            self.process.stdin.flush()
            answer = self.process.stdout.readline()
        except BrokenPipeError:
            answer = self.process.stdout.readline()
        words = answer.decode("utf-8", "replace").strip()
        if not words or words.startswith("crash: "):
            self.close()
        return words or "the made-up console ended without a word"

    def close(self):
        if self.process:
            self.process.stdin.close() if not self.process.stdin.closed else None
            self.process.wait()
            self.process = None


def levels(model):
    """How deep the joints of a converted model hang on each other: what its functions need of the stack goes by that."""
    at = 32
    while at + 24 <= len(model):
        name, size = struct.unpack_from("<4sI", model, at)
        if name == b"1FNI":
            place, level, most = at + struct.unpack_from("<I", model, at + 20)[0], 0, 0
            while place + 4 <= min(at + size, len(model)):
                kind = struct.unpack_from("<H", model, place)[0]
                level += (kind == 1) - (kind == 2)
                most = max(most, level)
                if not kind:
                    break
                place += 4
            return most
        if size < 8:
            break
        at += size
    return 0


def look_at(pack, exe, build, only=(), jobs=None):
    """[(path, check, message)] of what was refused, {check: files}, {ending: files without a check}, [(levels, model)]"""
    refused, checked, unchecked, deep = [], collections.Counter(), collections.Counter(), []
    own = threading.local()
    consoles = []

    def one(path):
        kind, sector, size = pack.files[path]
        pieces = [pack.files.get(f"{path}/{part}") for part in PARTS]
        start = pack.read(sector, min(size, 4))
        check = which_check(path, kind, start, any(pieces))
        if check is None:
            return path, None, None
        if not hasattr(own, "console"):
            own.console = Console(exe, build)
            consoles.append(own.console)
        data = [pack.read(sector, size), *(pack.read(*piece[1:]) if piece else b"" for piece in pieces)]
        if check == MODEL:
            deep.append((levels(data[0]), path))
        return path, check, own.console.ask(check, data)

    def is_part(path):
        whole, _, last = path.rpartition("/")
        return last in PARTS and whole in pack.files and pack.files[whole][0] != ARCHIVE

    paths = [path for path in sorted(pack.files) if not is_part(path) and (not only or path.endswith(tuple(only)))]
    try:
        with ThreadPoolExecutor(jobs or min(os.cpu_count() or 1, 8)) as pool:
            for path, check, words in pool.map(one, paths):
                if check is None:
                    table = "/jmp/" in path or path.startswith("jmp/")
                    unchecked[os.path.splitext(path)[1] or ("tables of a map" if table else "no ending")] += 1
                    continue
                checked[check] += 1
                if words != "ok":
                    refused.append((path, check, words))
    finally:
        for console in consoles:
            console.close()
    return refused, checked, unchecked, deep


def pictures_of(pack, path):
    """[(number, what it has to be equal in, bytes, message or None)] for the pictures that an archive's list names."""
    _, sector, size = pack.files[path]
    data = pack.read(sector, size)
    folders, entries, parts, names = struct.unpack_from("<3HI", data, 6)
    rows = [struct.unpack_from("<4IH2B", data, 32 + 12 * folders + 20 * i) for i in range(entries + parts)]
    at = 32 + 12 * folders + 20 * (entries + parts) + names
    if at == size:
        return []
    base, found, inside, files = sector + -(-size // SECTOR), [], collections.Counter(), {}
    for i in range(struct.unpack_from("<I", data, at)[0]):
        number, bytes_, _, _, part, same = struct.unpack_from("<Q3I2H", data, at + 16 + 24 * i)
        offset = inside[part]
        inside[part] += bytes_
        if not number:
            continue
        *_, first, owner, _, _ = rows[entries + part]
        if owner not in files:
            files[owner] = pack.read(base + rows[owner][3], rows[owner][2])
        # GxbTexture: flags 8, nv_format 0x0C, pixel_offset 0x24, width and height 0x34 (docs/texture-format.md)
        records = [m.start() for m in re.finditer(b"GXBT", files[owner]) if m.start() % 4 == 0 and len(files[owner]) >= m.start() + 64]
        records = [files[owner][r:r + 64] for r in records]
        records = [r for r in records if struct.unpack_from("<2I", r, 0x24) == (offset, bytes_)]
        looks = {(r[5], r[0x0C:0x10], r[0x34:0x38]) for r in records}
        wrong = None
        if len(looks) != 1:
            wrong = f"picture {i} has a number and {len(looks)} kinds of records"
        elif any(struct.unpack_from("<I", r, 8)[0] & (OFFSETS | ONE_WAY) != (OFFSETS | ONE_WAY if number >> 63 else 0) for r in records):
            wrong = f"picture {i} has a number, but its texels may be rewritten" + (" in the way of all others only" if number >> 63 else "")
        elif same and found[same - 1][0] != number:
            wrong = f"picture {i} is said to be the same as {same - 1}, which has another number"
        start, skip = divmod(offset, SECTOR)
        pixels = pack.read(base + first + start, skip + bytes_)[skip:]
        found += [(0, None, 0, None)] * (i - len(found))
        found.append((number, (bytes_, min(looks, default=None), hashlib.sha256(pixels).digest()), bytes_, wrong))
    return [one for one in found if one[0]]


def look_at_pictures(pack, jobs=None):
    """[(path, message)], and how many pictures have a number, how many different ones, and the bytes of both"""
    wrong, known, count, total = [], {}, 0, 0
    lists = [path for path in sorted(pack.files) if pack.files[path][0] == ARCHIVE]
    with ThreadPoolExecutor(jobs or min(os.cpu_count() or 1, 8)) as pool:
        for path, found in zip(lists, pool.map(lambda path: pictures_of(pack, path), lists)):
            for number, content, bytes_, message in found:
                count, total = count + 1, total + bytes_
                first = known.setdefault(number, (content, path))
                if first[0] != content:
                    message = f"picture {number:016x} is another one than in {first[1]}"
                if message:
                    wrong.append((path, message))
    return wrong, (count, len(known), total, sum(content[0] for content, _ in known.values()))


def endings(unchecked):
    """The most frequent first. What an archive or a stream has many of, by number (.0, .1..), is one kind."""
    kinds = collections.Counter()
    for end, count in unchecked.items():
        kinds["numbered" if end[1:].isdigit() else end] += count
    return kinds.most_common()


def report(refused, checked, unchecked, deep=()):
    lines = [f"refused: {len(refused)} of {sum(checked.values())} files that the console checks"]
    same = collections.defaultdict(list)
    for path, check, words in refused:
        words = re.sub(r"\b(layout|layout animation|font) [0-9a-fA-F]{8}, ", r"\1, ", words)
        # Alike but for the numbers: that is one cause
        same[check, re.sub(r"\d+", "#", words[:200])].append((path, words))
    for (check, words), files in sorted(same.items(), key=lambda item: -len(item[1])):
        lines += ["", f"{len(files)} times, {CHECKS[check]}: {words}"]
        lines += [f"  {path}: {text}" for path, text in files]
    lines += ["", "looked at:", *(f"  {count:6} {CHECKS[check]}" for check, count in sorted(checked.items()))]
    lines += ["", "the models with the most levels in their hierarchy:", *(f"  {n:6} {path}" for n, path in sorted(deep, reverse=True)[:5])]
    lines += ["", "the console has no check for:", "  " + (", ".join(f"{count} {end}" for end, count in endings(unchecked)) or "nothing")]
    return lines


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--pack", type=Path, required=True, help="the folder with GALAXY.GXP")
    parser.add_argument("--build", type=Path, default=ROOT / "build-xbox" / "debug", help="where default.xbe and default.map are")
    parser.add_argument("--only", nargs="+", default=[], metavar="END")
    parser.add_argument("--jobs", type=int)
    parser.add_argument("--out", type=Path)
    options = parser.parse_args(argv)
    names = options.build / "default.map"
    if not names.exists() or "gxb_particles_fault(" not in names.read_text(encoding="utf-8", errors="replace"):
        sys.exit("that build doesn't have all checks. Make it with: GXB_START_GAME=1 GXB_DEVELOPER=1 python3 tools/build.py --debug")
    if options.out and ROOT in options.out.resolve().parents:
        sys.exit("--out can't be inside this repository")
    pack = Pack(options.pack)
    with tempfile.TemporaryDirectory(prefix="gxb-checks-") as folder:
        found = look_at(pack, program(Path(folder)), options.build, options.only, options.jobs)
    lines, wrong = report(*found), []
    if not options.only:
        wrong, (count, different, total, once) = look_at_pictures(pack, options.jobs)
        lines += ["", f"pictures with a number: {count}, {total} bytes; {different} different ones, {once} bytes; wrong: {len(wrong)}"]
        lines += [f"  {path}: {message}" for path, message in wrong]
    text = "\n".join(lines) + "\n"
    print(text, end="")
    if options.out:
        options.out.write_text(text, encoding="utf-8")
    return 1 if found[0] or wrong else 0


if __name__ == "__main__":
    sys.exit(main())
