#!/usr/bin/env python3
"""Goes through the menus on the made-up console, from the title until the first stage loads: with the D-pad alone, with the left stick alone,
and with the pointer alone (I04).

  menus.py              run.py does the same after its other runs
  menus.py --out DIR    also saves every tenth picture

It needs a developer build: GXB_DEVELOPER=1 GXB_START_GAME=1 python3 tools/build.py. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import play  # noqa: E402

TITLE = "title+0.6 press A B\ntitle-end release A B\n"
# After the file select's start: which way to go, and for how long the right stick has to be held to get there with the pointer.
# A follows each time: a file, its button, an icon, "yes", the start
WAYS = ((1, "RIGHT", (0.8, -0.6), 0.2), (6, "RIGHT", (-0.55, 0.83), 0.42), (14, "RIGHT", (0, -0.5), 0.35), (19, "RIGHT", (0, 0.5), 0.45),
        (30, "DOWN", (0, -0.5), 0.25))
STICK = {"RIGHT": "1 0", "DOWN": "0 -1"}
GOAL = "PeachCastleGardenGalaxy.arc"  # the first stage's file: loaded when all of them were right
END = "file-select+32.2"              # the made-up pack has no prologue


def script(way):
    lines = TITLE
    for at, button, (x, y), seconds in WAYS:
        if way == "D-pad":
            lines += f"file-select+{at} tap {button}\n"
        elif way == "left stick":
            lines += f"file-select+{at} stick left {STICK[button]}\nfile-select+{at + 0.1:.2f} stick left 0 0\n"
        elif way == "pointer":
            lines += f"file-select+{at} stick right {x} {y}\nfile-select+{at + seconds:.2f} stick right 0 0\n"
        lines += f"file-select+{at + 1} tap A\n"
    return lines


def run(exe, build, pack, out=None):
    """What to print, and what is wrong."""
    text, wrong = "", []
    for way in ("D-pad", "left stick", "pointer", "A alone"):
        folder = out / way.replace(" ", "-") if out else None
        if folder:
            folder.mkdir(parents=True, exist_ok=True)
        save = (lambda number, w, h, data: (folder / f"{number:04}.png").write_bytes(play.png(w, h, data))) if folder else (lambda *_: None)
        result = play.play(exe, build, pack, END, 10 if out else 0, script(way), save)
        if result.failed:
            wrong.append(f"menus, {way}: the game stopped: " + "\n".join(result.failed.splitlines()[:30]))
            continue
        there = any(GOAL in line for line in result.log)
        with_what = way if way == "A alone" else f"the {way} and A"
        text += f"through the menus with {with_what}: the first stage {'loads' if there else 'does not load'}\n"
        if there != (way != "A alone"):  # the last one shows that this can fail
            wrong.append(f"menus, {way}: the first stage {'loads without a way there' if there else 'was not reached'}")
    return text, wrong


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=ROOT / "build-xbox", help="where default.xbe and default.map are")
    parser.add_argument("--out", type=Path)
    options = parser.parse_args()
    if not play.check_build(options.build):
        sys.exit("only a developer build plays scripts to the end: GXB_DEVELOPER=1 GXB_START_GAME=1 python3 tools/build.py")
    out = play.outside(options.out) if options.out else None
    with tempfile.TemporaryDirectory(prefix="gxb-menus-") as folder:
        folder = Path(folder)
        text, wrong = run(play.program(folder), options.build, play.made_up_pack(folder / "stage", "stage"), out)
    print(text, end="")
    for line in wrong:
        print("FAILED: " + line)
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
