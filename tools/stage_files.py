#!/usr/bin/env python3
"""Which archives does each stage load, and do they fit? Adds them up from two lists of `gxprep census` and the game's own tables.

  stage_files.py REPORT              every stage and scenario, the largest first. REPORT is the census's report.md, with its
                                     .placed.txt and .loaded.txt beside it
  stage_files.py REPORT --stage S    one stage: every archive with its bytes

Two figures for each: "sure" is what the game asks for in any case, "most" also what depends on the player's progress or on numbers of an
object that the census doesn't write down, all of it at once even where the game picks one. The player is Mario, or Luigi with --luigi. Both leave out what no placed object asks for by name: archives that an object opens itself while
it is made. "resident" is the part of the sure figure that is always loaded today, so a stage doesn't pay for it. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import re
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GAME = ROOT / "third_party/petari/src/Game"
ROOM = 14680064   # scene.files in port/ledger.toml
DOMES = ["Observatory", "Well", "Kitchen", "BedRoom", "Machine", "Tower"]
SKIES = "ABCABC"
SUBMODELS = ["Low", "Middle", "Bloom", "Water", "Indirect"]   # PlanetMapCreator::addTableData


def functions(text):
    """`Class::makeArchiveList...` to its body."""
    found = {}
    for m in re.finditer(r"^ *void (?:(\w+)::)?(makeArchiveList\w*)\([^)]*\) \{", text, re.M):
        at, depth = m.end(), 1
        while depth and at < len(text):
            depth += {"{": 1, "}": -1}.get(text[at], 0)
            at += 1
        found[(m[1] or "MR") + "::" + m[2]] = text[m.end():at - 1]
    return found


def no(a):
    return None if a is None else not a


def both(a, b):
    return False if a is False or b is False else None if a is None or b is None else True


def either(a, b):
    return no(both(no(a), no(b)))


def holds(condition, name, luigi):
    """True, False, or None if this can't know it."""
    result = False
    for part in condition.split("||"):
        every = True
        for one in part.split("&&"):
            asked = re.fullmatch(r'\s*(!?)\(*(?:MR::isEqualObjectName|MR::isObjectName)\(rIter, "(\w+)"\)\)*\s*', one)
            value = asked[2] == name if asked else luigi if "isPlayerLuigi()" in one else None
            every = both(every, no(value) if one.strip().startswith("!") else value)
        result = either(result, every)
    return result


class Game:
    """What `NameObjFactory::getMountObjectArchiveList` knows."""

    def __init__(self, root):
        factory = (root / "NameObj/NameObjFactory.cpp").read_text(encoding="utf-8", errors="replace")
        planets = (root / "Map/PlanetMapCreator.cpp").read_text(encoding="utf-8", errors="replace")
        self.objects, self.more, self.calls, self.bodies = {}, defaultdict(list), {}, {}
        for name, archive in re.findall(r'\{\s*"(\w+)",\s*[\w:<> ]+,\s*(nullptr|"\w+"),?\s*\}', factory):
            self.objects[name.lower()] = None if archive == "nullptr" else archive.strip('"')
        for table in (factory, planets):
            for m in re.finditer(r'\{\s*"(\w+)"((?:,\s*"\w+")+),?\s*\}', table):
                self.more[m[1]] += re.findall(r'"(\w+)"', m[2])
        for name, function in re.findall(r'\{\s*"(\w+)",\s*(\w+::makeArchiveList\w*),?\s*\}', factory):
            self.calls[name] = function
        for path in root.rglob("*.cpp"):
            text = path.read_text(encoding="utf-8", errors="replace")
            if "makeArchiveList" in text:
                self.bodies.update(functions(text))
        display = (root / "MapObj/DummyDisplayModel.cpp").read_text(encoding="utf-8", errors="replace")
        display = display.partition("cDummyDisplayModelInfoTable")[2].partition("};")[0]
        self.display = re.findall(r'\{"(\w+)"', display)
        if len(self.objects) < 100 or len(self.calls) < 20 or not self.display:
            sys.exit("the game's tables were not found where this expects them")

    def called(self, function, name, luigi, sure, most, seen=()):
        """The names in a function. What it asks about the object's name and the player is known here; what hangs on anything else is `most`."""
        if function in seen:
            return
        body = self.bodies.get(function)
        if body is None:
            sys.exit(f"{function}() was not found")
        blocks = [(True, None)]  # does this one run: True, False or None for unknown; and was a branch of its `if` taken
        for line in body.splitlines():
            line = line.strip()
            taken = None
            if line.startswith("}"):
                taken = blocks.pop()[1] if len(blocks) > 1 else None
            runs = blocks[-1][0]
            if line.endswith("{"):
                condition = re.search(r"if \((.*)\) \{$", line)
                own = holds(condition[1], name, luigi) if condition else None if line.startswith("switch") else True
                if line.startswith("} else"):
                    own, taken = both(own, no(taken)), either(own, taken)
                else:
                    taken = own
                blocks.append((both(runs, own), taken))
                continue
            if runs is False:
                continue
            into = sure if runs else most
            into.update(re.findall(r'addArchive\("(\w+)"\)', line))
            if "CocoNut::getModelName()" in line or function.startswith("CocoNut") and "getModelName()" in line:
                into.add("CocoNut")
            if "addArchive(objectName)" in line:
                into.add(name)
            most.update(f"{p}*" for p in re.findall(r'"(\w+)%d"', line))
            if "getNPCItemData" in line or "NPCActorItem" in line:
                most.add(f"{name}Goods*")
                most.update(f"{item}Goods*" for item in re.findall(r'item\("(\w+)"\)', line))
            for inner in re.findall(r"(\w+::makeArchiveList\w*)\(", line):
                self.called(inner, name, luigi, into, most, (*seen, function))
            if line == "return;":
                # Nothing after this runs, or perhaps nothing.
                blocks = [(False if runs else both(block, None), was) for block, was in blocks]

    def archives(self, name, shape, dome, exists, luigi=False):
        sure, most = set(), set()
        if shape is not None:
            return {f"{name}{shape:02d}"}, most
        if name.lower() not in self.objects:
            # A planet. Which of the others it has is in a table of the disc, and the game drops those that don't exist. This takes all
            # that exist. A few planets have only their "Low" in some scenarios, which is less.
            if not exists(name):
                return sure, most
            sure.add(name)
            sure.update(f"{name}{part}" for part in SUBMODELS)
        elif self.objects[name.lower()]:
            sure.add(self.objects[name.lower()])
        sure.update(self.more.get(name, []))
        function = self.calls.get(name)
        if function == "AstroMapObjFunction::makeArchiveListFromArg0":
            if dome is not None and 1 <= dome <= 6:
                sure.add(name + (SKIES if name == "AstroDomeSky" else DOMES)[dome - 1])
        elif function == "MR::makeArchiveListDummyDisplayModel":
            most.update(self.display)
        elif function:
            self.called(function, name, luigi, sure, most)
        return sure, most - sure


class Disc:
    """The archives with their bytes here."""

    def __init__(self, text):
        self.size = {}
        for line in text.splitlines():
            if not line.startswith("#"):
                _, cpu, gpu, path = line.split(" ", 3)
                self.size[path.lower()] = int(cpu) + int(gpu)

    def find(self, name):
        """As `MR::mountAsyncArchiveByObjectOrLayoutName`. `*` at the end: all that start so."""
        name = name.lower()
        if name.endswith("*"):
            return [p for p in self.size if p.startswith("objectdata/" + name[:-1])]
        for path in (f"objectdata/{name}.arc", f"mappartsdata/{name}.arc", f"usenglish/layoutdata/{name}.arc", f"layoutdata/{name}4x3.arc",
                     f"layoutdata/{name}replace.arc", f"layoutdata/{name}.arc"):
            if path in self.size:
                return [path]
        return []


def resident(root, port=ROOT / "src/sdk/dvd/scene_files.cpp"):
    """What the port loads of the files in StationedFileInfo.cpp, as paths. The others are in a list of ours: the scenes load them."""
    text = (root / "System/StationedFileInfo.cpp").read_text(encoding="utf-8", errors="replace")
    ours = port.read_text(encoding="utf-8").split("kOfTheScene[] = {")[1].split("};")[0]
    ours = [re.escape(p).replace(r"\*", ".*") for p in re.findall(r'"/([^"]+)"', ours)]
    return {p.lower() for p in re.findall(r'"/([^"]+\.arc)"', text) if not any(re.fullmatch(pattern, p) for pattern in ours)}


def scenarios(placed):
    """(galaxy, number, {zone: layers}) and {zone: [(layer, object, shape, dome)]}."""
    stages, zones = [], defaultdict(list)
    for line in placed.splitlines():
        kind, *rest = line.split(" ")
        if kind == "scenario":
            layers = {z.lower(): int(bits, 16) for z, bits in (part.rsplit("=", 1) for part in rest[2:])}
            stages.append((rest[0], int(rest[1]), layers))
        elif kind == "placed":
            zone, layer, name, shape, dome, _ = rest
            number = [None if n == "-" else int(n) for n in (shape, dome)]
            zones[zone].append((int(layer), name, *number))
    return stages, zones


def load(game, disc, zones, layers, luigi=False):
    """Two sets of paths: sure and most. The most has the sure ones too."""
    sure, most = set(), set()
    for zone, bits in layers.items():
        sure.update(p for p in (f"stagedata/{zone}.arc",) if p in disc.size)
        for layer, name, shape, dome in zones.get(zone, []):
            if bits >> layer & 1:
                a, b = game.archives(name, shape, dome, disc.find, luigi)
                sure.update(p for n in a for p in disc.find(n))
                most.update(p for n in b for p in disc.find(n))
    return sure, most | sure


def main(arguments=None, out=sys.stdout):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("report", type=Path)
    parser.add_argument("--stage")
    parser.add_argument("--luigi", action="store_true")
    parser.add_argument("--game", type=Path, default=GAME, help=argparse.SUPPRESS)
    options = parser.parse_args(arguments)
    game = Game(options.game)
    disc = Disc(options.report.with_suffix(".loaded.txt").read_text(encoding="utf-8"))
    stages, zones = scenarios(options.report.with_suffix(".placed.txt").read_text(encoding="utf-8"))
    always = resident(options.game)
    total = lambda paths: sum(disc.size[p] for p in paths)
    rows = []
    for galaxy, number, layers in stages:
        sure, most = load(game, disc, zones, layers, options.luigi)
        rows.append((total(most), galaxy, number, sure, most))
    rows.sort(key=lambda r: (-r[0], r[1], r[2]))
    if options.stage:
        rows = [r for r in rows if r[1] == options.stage.lower()]
        if not rows:
            sys.exit(f"no stage {options.stage}")
        for _, galaxy, number, sure, most in rows:
            print(f"\n{galaxy} {number}", file=out)
            for path in sorted(most, key=lambda p: (-disc.size[p], p)):
                print(f"{disc.size[path]:>9} {'sure' if path in sure else 'most'} {'resident' if path in always else '-':8} {path}", file=out)
    print(f"\n{'sure':>10} {'most':>10} {'resident':>9} {'files':>5}  stage, scenario      (room {ROOM})", file=out)
    for most_bytes, galaxy, number, sure, most in rows:
        over = "  TOO MUCH" if total(sure) > ROOM else "  most: TOO MUCH" if most_bytes > ROOM else ""
        print(f"{total(sure):>10} {most_bytes:>10} {total(sure & always):>9} {len(most):>5}  {galaxy} {number}{over}", file=out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
