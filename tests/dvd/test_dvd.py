#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Tests the game's file loading and its start (card S06) without a console.

    GXB_START_GAME=1 python3 tools/build.py && python3 tests/dvd/test_dvd.py      needs clang++ (or CXX=...) and Rust's cargo
    python3 tests/dvd/test_dvd.py --trace                                         also prints every step of the start

0. test_place.cpp: which of the scene's heaps a file goes to (src/sdk/dvd/place.h), for made-up stages in many orders.
1. test_archive.cpp: src/sdk/dvd/archive.h with address and undefined-behavior checks, every archive of two made-up packs, then with
   damage of every kind.
2. test_load.cpp: build-xbox/default.xbe itself, on a made-up console (tests/console/): an interpreter for its CPU, the few kernel calls we
   use, and a slow disk. The game's own FileLoader, FileHolder and JKRArchive load every archive, and every file must be what this
   script finds in the pack with a parser of its own. Then scene changes in the middle of loads, reads beside them, a heap that is
   too small, damage, and a disk that stops.
3. test_start.cpp: the same program from its entry point through gxbGameMain to the file select, and out of the game from the logo scene.

What this can't show: the real kernel, disk, GPU, caches and speed. console.h says what stands in for unfinished cards.
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tests" / "pack"))
import run as packs  # noqa: E402

HEAD = 4096  # of the pack's first part. The made-up packs have only one
SECTOR = 2048
SHARED = {}  # pictures by their pack and number
ENVIRONMENT = dict(os.environ, ASAN_OPTIONS="detect_leaks=0" + (":symbolize=0" if sys.platform == "darwin" else ""))


def fnv(name):
    value = 0x811C9DC5
    for c in name.lower().encode():
        value = (value ^ c) * 0x01000193 & 0xFFFFFFFF
    return value


def yaz0(data):
    """What is in it. Written from the format, not from our two unpackers."""
    size, at, out = struct.unpack_from(">I", data, 4)[0], 16, bytearray()
    while True:
        flags, at = data[at], at + 1
        for bit in range(7, -1, -1):
            if len(out) >= size:
                assert len(out) == size
                return bytes(out)
            if flags >> bit & 1:
                out.append(data[at])
                at += 1
                continue
            link, at = data[at] << 8 | data[at + 1], at + 2
            count = (link >> 12) + 2
            if count == 2:
                count, at = data[at] + 0x12, at + 1
            for _ in range(count):
                out.append(out[-1 - (link & 0xFFF)])


def archive(data, list_at, size, out):
    """Writes the files of the list at `list_at`, from docs/prep-tool.md, "Archives"."""
    magic, version, folder_count, entry_count, part_count, names_size, _, _, _, _ = struct.unpack_from("<4s4H5I", data, list_at)
    assert (magic, version) == (b"GXAR", 2), list_at
    folders_at = list_at + 32
    entries_at = folders_at + 12 * folder_count
    names_at = entries_at + 20 * (entry_count + part_count)
    pictures_at = names_at + names_size
    pictures = 0
    if pictures_at != list_at + size:
        pictures, *zeros = struct.unpack_from("<4I", data, pictures_at)
        assert pictures and zeros == [0, 0, 0] and pictures_at % 4 == 0 and pictures_at + 16 + 24 * pictures == list_at + size
    base = (list_at + size + SECTOR - 1) // SECTOR * SECTOR
    rows = [struct.unpack_from("<4IH2B", data, entries_at + 20 * i) for i in range(entry_count + part_count)]
    names = [data[names_at + r[1]:data.index(b"\0", names_at + r[1])].decode("shift_jis") for r in rows]
    # The pictures fill the parts they are in, and equal numbers have equal bytes
    inside, numbers = {}, []
    for i in range(pictures):
        number, bytes_, address, following, part, same = struct.unpack_from("<Q3I2H", data, pictures_at + 16 + 24 * i)
        assert (address, following) == (0, 0) and names[entry_count + part] == "pixels"
        assert same == (numbers.index(number) + 1 if number and number in numbers else 0)
        numbers.append(number)
        at = base + rows[entry_count + part][3] * SECTOR + inside.get(part, 0)
        inside[part] = inside.get(part, 0) + bytes_
        content = data[at:at + bytes_]
        assert not number or SHARED.setdefault((id(data), number), content) == content
    assert all(rows[entry_count + part][2] == bytes_ for part, bytes_ in inside.items())
    paths = {}

    def walk(folder, prefix):
        _, first, count, _, _ = struct.unpack_from("<I4H", data, folders_at + 12 * folder)
        for i in range(first, first + count):
            assert rows[i][0] == fnv(names[i]), names[i]
            paths[i] = prefix + names[i]
            if rows[i][6] & 2:
                walk(rows[i][2], paths[i] + "/")

    walk(0, "")
    parts = {}
    for i in range(entry_count, entry_count + part_count):
        parts.setdefault(rows[i][4], []).append((names[i], base + rows[i][3] * SECTOR, rows[i][2]))
    for i in range(entry_count):
        _, _, bytes_, sector, ident, attributes, flags = rows[i]
        if flags & 2:
            continue
        at = base + sector * SECTOR
        assert " " not in paths[i]
        out.append(f"F {paths[i]} {at} {bytes_} {ident} {attributes} {flags >> 2 & 1} {flags & 1}")
        packed = data[at:at + bytes_]
        assert (attributes & 0x84 == 0x84) == (packed[:4] == b"Yaz0"), paths[i]
        if attributes & 0x84:
            out.append(f"U {yaz0(packed).hex()}")
        out += [f"P {name} {where} {n}" for name, where, n in parts.get(i, [])]
        if flags & 4:
            out.append("N")
            archive(data, at, bytes_, out)
            out.append("E")


def expected(folder, out):
    """What the tests must find: archives with their files, loose files, folders in /StageData. Offsets are from the file's start."""
    data = (folder / "GALAXY.GXP").read_bytes()
    files = packs.parse(folder)
    lines, stages = [], set()
    top = {path for path, (_, _, _, flags) in files.items() if not any(path.startswith(p + "/") for p in parents(path, files))}
    for path in sorted(top):
        sector, content, kind, _ = files[path]
        if path.startswith("stagedata/") and path.count("/") > 1:
            stages.add(path.split("/")[1])
        if kind == 2:
            lines.append(f"A {path} {HEAD + sector * SECTOR} {len(content)}")
            archive(data, HEAD + sector * SECTOR, len(content), lines)
        elif not any(path.endswith(end) for end in ("/pixels", "/vertices", "/commands")):
            lines.append(f"L {path} {HEAD + sector * SECTOR} {len(content)}")
    if folder.name == "tiny":
        assert sum(line.startswith("U ") for line in lines) == 2, "the two sequences should be packed"
    lines += [f"D {name}" for name in sorted(stages)]
    out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    against_manifest(folder, lines)


def against_manifest(folder, lines):
    """The packer wrote down every file and its size, also those in archives. This script's parser must have found the same."""
    rows = [row.split("\t") for row in (folder / "manifest.txt").read_text(encoding="utf-8").splitlines() if row and row[0] != "#"]
    should = {row[4].lower(): int(row[2]) for row in rows}
    found, stack, last = {}, [], ""
    for line in lines:
        kind, *words = line.split()
        if kind in "AL":
            stack, last = [words[0]], words[0]
            found[last] = int(words[2])
        elif kind == "F":
            last = f"{stack[-1]}/{words[0]}"
            found[last] = int(words[2])
        elif kind == "P":
            found[f"{last}/{words[0]}"] = int(words[2])
        elif kind == "N":
            stack.append(last)
        elif kind == "E":
            stack.pop()
    found = {path.lower(): size for path, size in found.items()}  # the lists keep the case, the table of contents doesn't
    if found != should:
        wrong = sorted(set(found.items()) ^ set(should.items()))
        sys.exit(f"{folder.name}: this script and the packer disagree on {len(wrong)} files: {wrong[:6]}")


def parents(path, files):
    pieces = path.split("/")
    return [p for p in ("/".join(pieces[:i]) for i in range(1, len(pieces))) if p in files and files[p][2] == 2]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=ROOT / "build-xbox", help="where default.xbe and default.map are")
    parser.add_argument("--trace", action="store_true", help="print every step of the start")
    parser.add_argument("--rounds", type=int, default=20000, help="damaged archives to try")
    options = parser.parse_args()
    # The game itself is in every build. The driver's start is only in those that draw.
    if "gxb::nv2a::device_start(" not in (options.build / "default.map").read_text(encoding="utf-8", errors="replace"):
        sys.exit("this default.xbe never starts the game. Build it with: GXB_START_GAME=1 python3 tools/build.py")
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")

    with tempfile.TemporaryDirectory(prefix="gxb-dvd-") as folder:
        temp = Path(folder)
        for name in ("tiny", "stage", "loud"):
            packs.cargo("-p", "gxfixture", "--", "--size", name, temp / name)
        flags = [cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-pthread", "-I", ROOT / "include", "-I", ROOT / "src"]
        console = sorted((ROOT / "tests" / "console" / "xbox").glob("*.cpp"))
        chip = ROOT / "tests" / "audio" / "chip.cpp"
        jobs = [[*flags, "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", HERE / "test_archive.cpp",
                 "-o", temp / "test_archive"]]
        jobs += [[*flags, "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", HERE / "test_place.cpp", "-o", temp / "test_place"]]
        jobs += [[*flags, "-O2", *console, *more, HERE / f"{name}.cpp", "-o", temp / name] for name, more in (("test_load", []), ("test_start", [chip]))]
        with ThreadPoolExecutor() as pool:
            list(pool.map(packs.run, jobs))

        print(packs.run([temp / "test_place"], env=ENVIRONMENT).strip())
        for name in ("tiny", "stage"):
            expected(temp / name, temp / f"{name}.txt")
            print(name, packs.run([temp / "test_archive", temp / name / "GALAXY.GXP", temp / f"{name}.txt", options.rounds],
                                  env=ENVIRONMENT).strip())
        program = temp / "test_load"

        def load(name, what, code=0):
            return packs.run([program, options.build, temp / name / "GALAXY.GXP", temp / f"{name}.txt", what], code).strip()

        for name in ("tiny", "stage"):
            for what in ("all", "cancel"):
                print(name, load(name, what))
        print("stage", load("stage", "rooms"))
        print("stage", load("stage", "shared"))
        for what, words in {"full": "out of memory", "neither": "scene.gddr", "damage": "is damaged", "unread": "can't read",
                            "lender": "uses a picture in it", "written": "wrote to a picture"}.items():
            if words == "wrote to a picture" and words.encode() not in (options.build / "default.xbe").read_bytes():
                continue  # only a developer build looks
            text = load("stage", what, 3)
            if words not in text:
                sys.exit(f"{what}: the message should say '{words}':\n{text}")
            print(f"{what}: {text.splitlines()[0]}")
        for name, what in (("loud", "quit"), ("stage", "silent"), ("loud", "broken"), ("loud", "trace" if options.trace else "")):
            print(packs.run([temp / "test_start", options.build, temp / name / "GALAXY.GXP", what]).strip())
    print("all good")


if __name__ == "__main__":
    main()
