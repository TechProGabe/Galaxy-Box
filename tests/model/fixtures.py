# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes the made-up packs (tests/fixtures/gen) and takes their models and animations out, as the PC tool converted them.

Each becomes one file: the number of parts (1 to 4), their sizes, then the file itself and its pixels, vertices and commands."""
import os
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SECTOR, HEAD = 2048, 4096       # docs/pack-format.md
KINDS = ("bdl", "bmd", "bmt", "bck", "bca", "btk", "brk", "bpk", "bpa", "btp", "bva", "blk", "bla", "bxk", "bxa")
PARTS = ("pixels", "vertices", "commands")


def make(folder):
    cargo = os.environ.get("CARGO", "cargo")
    made = []
    for size in ("tiny", "stage"):
        made.append(folder / size)
        command = [cargo, "run", "--quiet", "--locked", "-p", "gxfixture", "--", "--size", size, str(made[-1])]
        result = subprocess.run(command, cwd=ROOT / "prep", capture_output=True, encoding="utf-8", errors="replace")
        if result.returncode:
            sys.exit(f"the made-up pack can't be made (needs cargo, or --packs):\n{result.stderr[-2000:]}")
    return made


def archives(data):
    at = data.find(b"GXAR")
    while at >= 0:
        magic, version, folders, count, parts, names = struct.unpack_from("<4s4HI", data, at)
        if version == 1 and at % 4 == 0:
            yield at, folders, count, parts, names
        at = data.find(b"GXAR", at + 1)


def models(packs, out):
    out.mkdir(exist_ok=True)
    seen, total = set(), 0
    for pack in packs:
        data = (Path(pack) / "GALAXY.GXP").read_bytes()
        for at, folders, count, parts, names_size in archives(data):
            entries = at + 32 + 12 * folders
            names = entries + 20 * (count + parts)
            size = names + names_size - at
            base = (at + size + SECTOR - 1) // SECTOR * SECTOR
            if names + names_size > len(data):
                continue
            rows = [struct.unpack_from("<4IH2B", data, entries + 20 * i) for i in range(count + parts)]

            def name(row):
                return data[names + row[1]:data.index(b"\0", names + row[1])].decode("shift_jis", "replace")

            for i, row in enumerate(rows[:count]):
                kind = name(row).rsplit(".", 1)[-1].lower()
                if row[6] & 2 or kind not in KINDS:
                    continue
                pieces = [data[base + row[3] * SECTOR:][:row[2]]] + [b""] * 3
                for part in rows[count:]:
                    if part[4] == i:
                        pieces[1 + PARTS.index(name(part))] = data[base + part[3] * SECTOR:][:part[2]]
                whole = struct.pack("<5I", 4, *map(len, pieces)) + b"".join(pieces)
                if whole not in seen:
                    seen.add(whole)
                    (out / f"{total:04}_{Path(name(row)).name}").write_bytes(whole)
                    total += 1
    if not total:
        sys.exit("no models in the made-up packs")
    return total
