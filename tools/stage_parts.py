#!/usr/bin/env python3
"""What fills the memory of a stage, by kind, and what packing or sharing would save (M11). Adds up `<report>.parts.txt` of `gxprep census`.

  stage_parts.py REPORT                the files that are always loaded, then the five galaxies that load the most, each in its fullest scenario
  stage_parts.py REPORT --stage S      every scenario of one galaxy
  stage_parts.py REPORT --all          one line for every scenario, for a table

A stage is what tools/stage_files.py calls "sure", without the files that are always loaded. Sizes are in memory: every file for the CPU
rounded up to 32 bytes, for the GPU to 128. "lz4" and "zlib" pack each file by itself and leave those that don't get smaller.
"again" is what is there a second time, in this stage or in the files that are always loaded. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import sys
from collections import defaultdict
from pathlib import Path

import stage_files

KINDS = {
    "joint animations": "bck bca",
    "other animations": "btk btp brk bpk blk bva bas banmt bmt brlan canm",
    "models": "bdl bmd",
    "collision": "kcl pa",
    "tables": "bcsv bcam",
    "layouts": "brlyt brfnt brfna tpl bti",
    "messages": "bmg",
    "effects": "jpc",
    "lists of archives": "arc",
}
KIND_OF = {e: kind for kind, all_ in KINDS.items() for e in all_.split()}
SHARED = ("picture", "shape", "draw")


def up(size, to):
    return (max(size, 1) + to - 1) // to * to


def kind_of(path, name):
    name = (path if name == "." else name).lower()
    if "jmp/" in name:
        return "tables"
    last = name.rsplit("/", 1)[-1]
    return KIND_OF.get(last.rsplit(".", 1)[-1] if "." in last else "", "rest")


class Parts:
    """The list, by the disc's file: [(kind, size, lz4, zlib, number, name)] for the CPU, [(size, number)] for the GPU and each of SHARED."""

    def __init__(self, text):
        self.cpu, self.kcl = defaultdict(list), defaultdict(list)
        self.gpu = {what: defaultdict(list) for what in ("gpu", *SHARED)}
        path = ""
        for line in text.splitlines():
            what, _, rest = line.partition(" ")
            if what == "in":
                path = rest.lower()
            elif what == "cpu":
                size, lz4, zlib, number, name = rest.split(" ", 4)
                self.cpu[path].append((kind_of(path, name), up(int(size), 32), min(up(int(size), 32), up(int(lz4), 32)),
                                       min(up(int(size), 32), up(int(zlib), 32)), int(number), name))
            elif what == "kcl":
                self.kcl[path].append([int(n) for n in rest.split(" ", 7)[:7]])
            elif what in self.gpu:
                size, number, _ = rest.split(" ", 2)
                self.gpu[what][path].append((int(size), int(number)))
        if not self.cpu:
            sys.exit("the list of parts is empty")


def again(items, seen):
    """Bytes of [(size, number)] whose number is in `seen` or came before."""
    seen, twice = set(seen), 0
    for size, number in items:
        twice += size if number in seen else 0
        seen.add(number)
    return twice


class Total:
    def __init__(self, parts, paths, always=()):
        paths, always = sorted(paths), sorted(set(always) - set(paths))
        self.kinds = {}
        seen = {n for p in always for (_, _, _, _, n, _) in parts.cpu[p]}
        for kind in (*KINDS, "rest"):
            files = [f for p in paths for f in parts.cpu[p] if f[0] == kind]
            row = [len(files), *(sum(f[i] for f in files) for i in (1, 2, 3)), again([(f[1], f[4]) for f in files], seen)]
            if files:
                self.kinds[kind] = row
        self.cpu = [sum(row[i] for row in self.kinds.values()) for i in range(5)]
        self.gpu = sum(up(size, 128) for p in paths for size, _ in parts.gpu["gpu"][p])
        self.shared = {}
        for what in SHARED:
            items = [i for p in paths for i in parts.gpu[what][p]]
            before = {n for p in always for _, n in parts.gpu[what][p]}
            self.shared[what] = (len(items), sum(size for size, _ in items), again(items, ()), again(items, before))
        self.kcl = [sum(k[i] for p in paths for k in parts.kcl[p]) for i in range(7)]
        # Archives with joint animations: bytes, packed, the largest one, how many
        self.moving = []
        for p in paths:
            files = [f for f in parts.cpu[p] if f[0] == "joint animations"]
            if files:
                self.moving.append((sum(f[1] for f in files), sum(f[2] for f in files), sum(f[3] for f in files), max(f[1] for f in files), len(files), p))
        self.moving.sort(key=lambda m: (-m[0], m[5]))

    def show(self, name, out):
        print(f"\n== {name}: {self.cpu[1]} for the CPU, {self.gpu} for the GPU", file=out)
        print(f"{'':20}{'files':>6}{'bytes':>10}{'lz4':>10}{'zlib':>10}{'again':>9}", file=out)
        for kind, row in [*self.kinds.items(), ("all", self.cpu)]:
            print(f"{kind:20}{row[0]:>6}{row[1]:>10}{row[2]:>10}{row[3]:>10}{row[4]:>9}", file=out)
        print(f"{'':20}{'number':>6}{'bytes':>10}{'again':>10}{'or always':>10}", file=out)
        for what, row in self.shared.items():
            print(f"{what + 's':20}{row[0]:>6}{row[1]:>10}{row[2]:>10}{row[3]:>10}", file=out)
        if any(self.kcl):
            print("collision: corners {} (different {}), normals {} (different {}, exact in 16 bits {}), triangles {}, tree {}".format(*self.kcl), file=out)
        if self.moving:
            print("joint animations: bytes, lz4, zlib, the largest, how many", file=out)
        for m in self.moving[:12]:
            print(f"{m[0]:>10}{m[1]:>10}{m[2]:>10}{m[3]:>8}{m[4]:>5} {m[5]}", file=out)


def main(arguments=None, out=sys.stdout):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("report", type=Path)
    which = parser.add_mutually_exclusive_group()
    which.add_argument("--stage")
    which.add_argument("--all", action="store_true")
    parser.add_argument("--luigi", action="store_true")
    parser.add_argument("--game", type=Path, default=stage_files.GAME, help=argparse.SUPPRESS)
    options = parser.parse_args(arguments)

    def read(what):
        return options.report.with_suffix(f".{what}.txt").read_text(encoding="utf-8")

    game, disc, parts = stage_files.Game(options.game), stage_files.Disc(read("loaded")), Parts(read("parts"))
    stages, zones = stage_files.scenarios(read("placed"))
    always = stage_files.resident(options.game) & set(disc.size)
    rows = []
    for galaxy, number, layers in stages:
        paths = stage_files.load(game, disc, zones, layers, options.luigi)[0] - always
        rows.append((sum(disc.size[p] for p in paths), galaxy, number, paths))
    rows.sort(key=lambda r: (-r[0], r[1], r[2]))
    if options.all:
        names = [*KINDS, "rest"]
        print("stage\tscenario\tcpu\tgpu\t" + "\t".join(f"{k}\t{k} lz4" for k in names) + "\tfiles again\t" + "\t".join(f"{w}s again" for w in SHARED), file=out)
        for name, number, paths in [("always", 0, always), *(r[1:] for r in rows)]:
            t = Total(parts, paths, always)
            kinds = [str(n) for k in names for n in t.kinds.get(k, [0] * 4)[1:3]]
            print("\t".join([name, str(number), str(t.cpu[1]), str(t.gpu), *kinds, str(t.cpu[4]), *(str(t.shared[w][3]) for w in SHARED)]), file=out)
        return 0
    if options.stage:
        rows = [r for r in rows if r[1] == options.stage.lower()]
        if not rows:
            sys.exit(f"no stage {options.stage}")
    else:
        Total(parts, always).show("always loaded", out)
        fullest = {}
        for r in rows:
            fullest.setdefault(r[1], r)
        rows = list(fullest.values())[:5]
    for _, galaxy, number, paths in rows:
        Total(parts, paths, always).show(f"{galaxy} {number}", out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
