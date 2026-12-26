#!/usr/bin/env python3
"""Turns the counters that a training build saved on the console into the profile that release builds are made with (O13).

    python3 tools/pgo.py merge pgo1.bin pgo2.bin        with build-xbox/default.exe and default.map, into port/pgo/galaxy.profdata
    python3 tools/pgo.py merge pgo.bin --exe default.exe --map default.map --out galaxy.profdata
    python3 tools/pgo.py unload default.xbe             the training build's names and records are no longer loaded into memory
    python3 tools/pgo.py tool                           only installs llvm-profdata, for tests/pgo
    python3 tools/pgo.py --make-mirror                  lead only: collect the files for our mirror release

What a training build needs, how the counters are saved, and why it goes this way: docs/performance.md, "PGO". `merge` runs in Actions. It gets
LLVM's own llvm-profdata, pinned in port/pgo/tool.json, from our mirror release or, without --mirror-only, from Rust's servers. The EXE
and the map must be from the very same build as the counters, or they are refused (exit code 3). SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import hashlib
import json
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import setup
import sym

REPO = Path(__file__).resolve().parent.parent
PINS = REPO / "port" / "pgo" / "tool.json"
PROFILE = REPO / "port" / "pgo" / "galaxy.profdata"

# The file of counters: a head of text and zeros, then the counters as they are in memory. The console writes it (O03).
HEAD, MAGIC = 256, b"GXBPGO1 "
PLACE = re.compile(r", counters ([0-9a-f]{8})-([0-9a-f]{8})$")

# Sections of the EXE. Clang makes them; the names are LLVM's, without what comes after the $.
COUNTERS, RECORDS, NAMES = ".lprfc", ".lprfd", ".lprfn"
PRELOAD = 2  # a flag of an XBE's section

# A record of raw version 11, for 32-bit programs:  name u64, function's hash u64, counters u32, bitmap u32, (new) u32, function u32,
# values u32, number of counters u32, value sites u16[3], (new) u16, bitmap's bytes u32, 4 unused. `counters` counts from the record itself.
OLD = struct.Struct("<QQIIIIII3HHI4x")
# One of version 10, which llvm-profdata 22 reads
NEW = struct.Struct("<QQIIIII3HxxI")
MAGIC_32 = int.from_bytes(b"\xfflprofR\x81", "big")
VERSION = 10 | 1 << 56  # counted in the compiler's middle: -fprofile-generate, not -fprofile-instr-generate


class PgoError(Exception):
    pass


class Exe:
    """The sections of a linked program, with zeros where the file has nothing."""

    def __init__(self, data):
        pe = struct.unpack_from("<I", data, 0x3C)[0] if data[:2] == b"MZ" and len(data) > 0x40 else len(data)
        if data[pe:pe + 4] != b"PE\0\0":
            raise PgoError("not an EXE")
        count, optional = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
        base, self.sections = struct.unpack_from("<I", data, pe + 24 + 28)[0], {}
        for i in range(count):
            name, size, address, raw_size, raw = struct.unpack_from("<8s4I", data, pe + 24 + optional + 40 * i)
            self.sections[name.rstrip(b"\0").decode("ascii", "replace")] = base + address, data[raw:raw + min(size, raw_size)].ljust(size, b"\0")

    def section(self, name):
        if name not in self.sections:
            raise PgoError(f"the EXE has no section {name}: it isn't a training build")
        return self.sections[name]


def names_hashes(names):
    """The hashes of the names in the section, or None if it is compressed. Lists of names, with zeros between them."""
    found, at = set(), 0

    def number():
        nonlocal at
        value = shift = 0
        while True:
            byte = names[at]
            at += 1
            value |= (byte & 127) << shift
            shift += 7
            if byte < 128:
                return value
    while at < len(names):
        if not names[at]:
            at += 1
            continue
        size, packed = number(), number()
        if packed:
            return None
        found.update(int.from_bytes(hashlib.md5(name).digest()[:8], "little") for name in names[at:at + size].split(b"\1"))
        at += size
    return found


def raw_profile(exe, counters, start):
    """A raw profile of version 10, as LLVM's own runtime would have written it. `start`: the address of the first counter given."""
    at, records = exe.section(RECORDS)
    names = exe.section(NAMES)[1]
    known, out, place = names_hashes(names), [], 0
    count = len(records) // 8 * 8
    found = []
    while place < count:
        if not any(records[place:place + 8]):  # between the records of two files
            place += 8
            continue
        if place + OLD.size > count:
            raise PgoError("the last record is cut off")
        found.append((at + place, OLD.unpack_from(records, place)))
        place += OLD.size
    if not found:
        raise PgoError("the EXE has no records")
    delta = NEW.size * len(found)  # large enough that no offset goes below 0
    for i, (address, (name, function_hash, counter, bitmap, _, _, _, number, a, b, c, _, bitmap_size)) in enumerate(found):
        offset = (address + counter & 0xFFFFFFFF) - start
        if known is not None and name not in known or a or b or c or bitmap_size or not number:
            raise PgoError(f"record {i} makes no sense. Was it another compiler, or built without -disable-vp?")
        if offset < 0 or offset % 8 or offset + 8 * number > len(counters):
            raise PgoError(f"the counters of record {i} are outside of those that were saved")
        # LLVM reads a counter's place from its record, and expects each record 48 bytes after the last
        out.append(NEW.pack(name, function_hash, offset + delta - NEW.size * i, 0, 0, 0, number, 0, 0, 0, 0))
    head = struct.pack("<16Q", MAGIC_32, VERSION, 0, len(out), 0, len(counters) // 8, 0, 0, 0, len(names), delta, 0, 0, 0, 0, 2)
    return head + b"".join(out) + counters + names + bytes(-len(names) % 8)


def read_counters(data, exe, symbols, name, force=False):
    """(address of the first counter, the counters) of a file from the console. It must be whole and from this EXE."""
    if not data.startswith(MAGIC) or len(data) < HEAD:
        raise PgoError(f"{name}: not a file of counters of this version")
    text = data[len(MAGIC):HEAD].split(b"\0")[0].decode("ascii", "replace")
    place = PLACE.search(text)
    if not place:
        raise PgoError(f"{name}: its head doesn't say where the counters were")
    problems = [] if force else sym.check_build(text, symbols)
    if problems:
        raise sym.SymError(f"{name}: " + "; ".join(problems))
    start, end = (int(word, 16) for word in place.groups())
    section, inside = exe.section(COUNTERS)
    if not section <= start < end <= section + len(inside) or (end - start) % 8:
        raise PgoError(f"{name}: its counters aren't where this EXE has them")
    counters = data[HEAD:]
    if len(counters) != end - start:
        raise PgoError(f"{name}: {len(counters)} bytes of counters and not {end - start}. Was the console turned off while it saved?")
    if not any(counters):
        raise PgoError(f"{name}: nothing was counted")
    return start, counters


def pins():
    """port/pgo/tool.json in the form that setup.py wants: the same repo as our other tools, but a release of its own."""
    own = json.loads(PINS.read_text(encoding="utf-8"))
    return {**own, "mirror": {**setup.load_pins()["mirror"], "tag": own["mirror_tag"]}}


def program(install=True, mirror_only=False):
    """llvm-profdata's path. It is downloaded if it isn't there, unless `install` is False."""
    host = setup.host_name()
    folder = setup.install_tool(pins(), "profdata", host, mirror_only) if install else setup.tool_dir(pins(), "profdata", host)
    return folder / "bin" / ("llvm-profdata" + (".exe" if host.startswith("windows") else ""))


def profdata(*args, mirror_only=False):
    """Runs llvm-profdata, and says what it said. A warning is an error: it leaves functions out and goes on."""
    result = subprocess.run([str(program(mirror_only=mirror_only)), *(str(a) for a in args)], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if result.returncode or "warning:" in result.stderr:
        raise PgoError(f"llvm-profdata {args[0]}: {result.stderr.strip()[-2000:]}")
    return result.stdout


def merge(files, exe, symbols, out, force=False, mirror_only=False):
    with tempfile.TemporaryDirectory(prefix="gxb-pgo-") as folder:
        raw = []
        for number, file in enumerate(files):
            start, counters = read_counters(Path(file).read_bytes(), exe, symbols, file, force)
            raw.append(Path(folder) / f"{number}.profraw")
            raw[-1].write_bytes(raw_profile(exe, counters, start))
        made = Path(folder) / "made.profdata"
        profdata("merge", *raw, "-o", made, mirror_only=mirror_only)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(made.read_bytes())


def unload(data):
    """The XBE with the names and records not loaded at start, and how many bytes of memory that saves."""
    data, saved, done = bytearray(data), 0, []
    if data[:4] != b"XBEH":
        raise PgoError("not an XBE")
    base = struct.unpack_from("<I", data, 0x104)[0]
    count, table = struct.unpack_from("<2I", data, 0x11C)
    for at in range(table - base, table - base + 56 * count, 56):
        flags, _, size, _, _, name = struct.unpack_from("<6I", data, at)
        name = data[name - base:].split(b"\0", 1)[0].decode("ascii", "replace")
        if name in (RECORDS, NAMES):
            done.append(name)
            if flags & PRELOAD:
                struct.pack_into("<I", data, at, flags & ~PRELOAD)
                saved += -(-size // 4096) * 4096
    if sorted(done) != sorted((RECORDS, NAMES)):
        raise PgoError("the XBE has no names and records: it isn't a training build")
    return bytes(data), saved


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--make-mirror", action="store_true", help="collect the files of the mirror release; uploads nothing")
    commands = parser.add_subparsers(dest="command")
    merging = commands.add_parser("merge", help="files of counters into one profile")
    merging.add_argument("files", nargs="+", type=Path)
    merging.add_argument("--exe", type=Path, default=REPO / "build-xbox" / "default.exe")
    merging.add_argument("--map", type=Path, help="default.map beside the EXE")
    merging.add_argument("--out", type=Path, default=PROFILE)
    merging.add_argument("--mirror-only", action="store_true", help="llvm-profdata only from our release")
    merging.add_argument("--force", action="store_true", help="don't compare the builds")
    unloading = commands.add_parser("unload", help="don't load the names and records of a training build")
    unloading.add_argument("xbe", type=Path)
    tool = commands.add_parser("tool", help="install llvm-profdata")
    tool.add_argument("--mirror-only", action="store_true", help="only from our release")
    options = parser.parse_args(argv)
    try:
        if options.make_mirror:
            setup.make_mirror(pins())
        elif options.command == "merge":
            symbols = sym.Map((options.map or options.exe.with_suffix(".map")).read_text(encoding="utf-8", errors="replace"))
            merge(options.files, Exe(options.exe.read_bytes()), symbols, options.out, options.force, options.mirror_only)
            print(f"{options.out}: {options.out.stat().st_size} bytes from {len(options.files)} files")
        elif options.command == "unload":
            data, saved = unload(options.xbe.read_bytes())
            options.xbe.write_bytes(data)
            print(f"{options.xbe}: {saved} bytes less in memory")
        elif options.command == "tool":
            print(program(mirror_only=options.mirror_only))
        else:
            parser.error("say merge, unload or tool")
    except (sym.SymError, setup.HashMismatch) as error:
        print(f"pgo: {error}", file=sys.stderr)
        return 3
    except (PgoError, setup.SetupError, OSError, struct.error, IndexError) as error:
        print(f"pgo: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
