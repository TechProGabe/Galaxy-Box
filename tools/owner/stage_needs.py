#!/usr/bin/env python3
"""Writes src/port/stage_needs.inc: which stages need more memory than a console has, for the list of stages in developer builds.

  stage_needs.py DIR/numbers.csv...    what tools/owner/measure.py wrote, of all stages, with --more-room or without

Only names of stages, scenarios and sizes get into the file. A stage is in it when its peaks are over what a scene gets by today's
port/ledger.toml, not by that of the build that was measured: scene.napa and scene.gddr, each with what the always loaded heap of its region
leaves free after the start, and scene.files. What scene.files has no room for goes to scene.gddr, and scene.napa and scene.gddr take what the
other has no room for (src/sdk/mem/beside.cpp), so these two count as one. The size is what is missing then.
A stage that wasn't measured isn't in it, and neither is one that stopped before its peak. A later file replaces what an earlier one says.
Files that were always loaded in the measured build and belong to the scenes now aren't in the measured peaks, so a stage may need more.
docs/testing.md, "The list of stages". SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import csv
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import ledger  # noqa: E402

OUT = ROOT / "src" / "port" / "stage_needs.inc"
HEAD = """// Made by tools/owner/stage_needs.py from the numbers.csv of tools/owner/measure.py. Don't edit.
// Stages that need more memory than a console has: name, scenario, KB beyond it.
"""


def over(peak, used, budget):
    """The bytes that a scene needs beyond what it gets. All three: {heap: bytes}, used: of the always loaded heaps in the scene."""
    room = budget["scene.napa"] + budget["scene.gddr"]
    for always in ("stationed.napa", "stationed.gddr"):
        room += max(0, budget[always] - used.get(always, budget[always]))
    files = max(0, peak.get("scene.files", 0) - budget["scene.files"])
    return max(0, peak.get("scene.napa", 0) + peak.get("scene.gddr", 0) + files - room)


def needs(paths, budget):
    """{(stage, scenario): bytes}, 0 for a stage that was measured and fits. budget: {heap: bytes}."""
    found = {}
    for path in paths:
        here = {}
        with path.open(encoding="utf-8", newline="") as file:
            for row in csv.DictReader(file):
                target = re.fullmatch(r"([A-Za-z0-9]{1,31}):([1-9])", row["target"])
                if not target:
                    continue  # the title
                peak, used = here.setdefault((target[1], int(target[2])), ({}, {}))
                # What came before the stage is the same for all, and isn't the stage's
                if row["kind"] == "heap" and row["scene"] in ("now", target[1]):
                    peak[row["name"]] = max(peak.get(row["name"], 0), int(row["peak"]))
                    used[row["name"]] = max(used.get(row["name"], 0), int(row["used"]))
        found.update({stage: over(*heaps, budget) for stage, heaps in here.items()})
    return found


def text(found):
    return HEAD + "".join(f'{{"{name}", {scenario}, {-(-more // 1024)}}},\n' for (name, scenario), more in sorted(found.items()) if more)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("numbers", type=Path, nargs="+")
    parser.add_argument("--out", type=Path, default=OUT)
    options = parser.parse_args()
    found = needs(options.numbers, {line["id"]: line.budget for line in ledger.load(ROOT / "port" / "ledger.toml")})
    if not found:
        sys.exit("there's no stage in it")
    options.out.write_text(text(found), encoding="utf-8", newline="\n")
    print(f"{len(found)} stages, {sum(more > 0 for more in found.values())} of them need more memory than a console has: {options.out}")


if __name__ == "__main__":
    main()
