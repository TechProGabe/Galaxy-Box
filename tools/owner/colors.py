#!/usr/bin/env python3
"""Looks for materials whose colors aren't what a Wii shows: plays stages of your own pack on a made-up console on this computer, and works out
each pixel of a few pictures a second time, as the Wii's graphics chip would.

  colors.py --pack FOLDER --out DIR EggStarGalaxy HeavensDoorGalaxy:2    some stages, scenario 1 where there's no number
  colors.py ... --pictures 8 --every 60 --after 3                        8 pictures, a second apart, from 3 seconds into the stage on
  colors.py ... --beside                                                 plays each stage a second time, for pictures as the Wii has them

DIR/<stage>/colors.txt has a line for each material with a difference that one can see, the worst first. nameless.txt is the same without the
names from your disc. materials.csv has all materials with all numbers, and their states as tests/tev/run.py reads them. The pictures are ours;
with --beside, <number>-wii.png is the Wii's for the same moment.

Only the last steps are worked out twice, from the texels and lit vertex colors that we have: whether those are right isn't seen here.

The pictures and names are of your game: DIR can't be inside this repository. The pack is only read.

It needs clang++ and a developer build: GXB_DEVELOPER=1 python3 tools/build.py. docs/testing.md, "Colors beside the Wii's", says how to read
the lists. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import csv
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import play  # noqa: E402

PIXELS = 640 * 480
SEEN = 0.0002  # of a picture's pixels: fewer than about 60 that are more than 3 of 255 off aren't worth a line
SMALL = 3  # of 255 on average: a material that is off by more has a line in any case
CUTS = (("register", "a register read as a, b or c"), ("stage", "a stage's result read as a, b or c"), ("result", "the last result"), ("big", "d past 255"))
WHYS = ("precision", "range", "wrap", "compare", "alpha-test", "split-clamp", "fog-split", "indirect")
NUMBERS = ("draws", "pixels", "sum", "most", "seen", "clear", "brighter", "test", "register", "stage", "result", "big", "why", "error", "gray")
HEAD = "average largest  share  off>3 off>15  ours           cut by GX               compiler          state     material"


def registers(state):
    """(register, channel) of each that a state reads: its args are bytes 0 to 3 of a stage, tests/tev/run.py has the format."""
    read = set()
    for at in range(16, 16 + state[0] * 16, 16):
        color, alpha = state[at:at + 2], state[at + 2:at + 4]
        for arg in (*(b & 15 for b in color), *(b >> 4 for b in color)):
            if arg < 8:
                read.update((arg >> 1, c) for c in ((3,) if arg & 1 else (0, 1, 2)))
        read.update((arg, 3) for b in alpha for arg in (b & 7, b >> 4) if arg < 4)
    return read


class Material:
    def __init__(self, line, pictures):
        self.name, self.judged, self.state, self.bytes = line["name"].removeprefix(" in ").strip(), line["judged"], line["state"], line["bytes"]
        for key in NUMBERS:
            setattr(self, key, int(line[key]))
        self.reg = [int(v) for v in line["reg"].split(",")]
        self.konst, self.channels = line["konst"], line["channels"]
        self.average = self.sum / self.pixels
        self.share = self.pixels / (pictures * PIXELS)
        self.off = self.seen / (pictures * PIXELS)
        # As much of the picture as it makes different, times how much
        self.weight = self.sum / (pictures * PIXELS)

    @property
    def worth(self):
        return self.judged and (self.off > SEEN or self.test / self.pixels > 0.01)

    def line(self, name):
        # All of a pixel's three colors count in `brighter`
        side = self.brighter / 3 / self.pixels
        cut = ",".join(f"{key} {getattr(self, key) * 100 // max(self.seen, 1)}%" for key, _ in CUTS if getattr(self, key)) or "-"
        why = ",".join(word for bit, word in enumerate(WHYS) if self.why >> bit & 1) or "-"
        read = registers(bytes.fromhex(self.bytes))
        odd = [f"{'PREV C0 C1 C2'.split()[i // 4]}.{'rgba'[i % 4]}={v}" for i, v in enumerate(self.reg) if not 0 <= v <= 255 and divmod(i, 4) in read]
        text = (f"{self.average:7.1f} {self.most:7} {self.share:6.1%} {self.seen / self.pixels:6.1%} {self.clear / self.pixels:6.1%}  "
                f"{'brighter' if side > 0 else 'darker':8} {side:+6.1f}  {cut:22}  {why:16}  {self.state}  {name}")
        notes = ([" ".join(odd)] if odd else []) + ([f"alpha test other way {self.test / self.pixels:.1%}"] if self.test else [])
        notes += ["a texture that ours doesn't read counts as gray"] if self.gray else []
        return text + ("\n" + " " * 39 + "; ".join(notes) if notes else "")


def report(target, result, count, names):
    everything = [Material(line, count) for line in result.materials]
    worth = sorted((m for m in everything if m.worth), key=lambda m: -m.weight)
    left = sorted((m for m in everything if not m.judged), key=lambda m: -m.share)
    # Few pixels here, but they fill the screen when the camera is near
    small = sorted((m for m in everything if m.judged and not m.worth and m.average > SMALL), key=lambda m: -m.average)
    fine = [m for m in everything if m.judged and not m.worth and m not in small]
    lines = [f"{target}: {count} pictures, {len(everything) - len(left)} materials compared, {len(worth)} with a difference that one can see", "", HEAD]
    lines += [m.line(m.name or "(nobody said)") if names else m.line(f"m{i}") for i, m in enumerate(worth, 1)]
    if not worth:
        lines.append("  none")
    if small:
        lines += ["", f"Also off, but on fewer than {SEEN * PIXELS:.0f} pixels of a picture. From nearer it would be more:"]
        lines += [m.line(m.name or "(nobody said)") if names else m.line(f"s{i}") for i, m in enumerate(small, 1)]
    lines += ["", f"{len(fine)} more are the same, or nearly: {max((m.average for m in fine), default=0):.2f} off on average at most"]
    if left:
        lines += ["", "Not compared, because they need more than one pass:"]
        lines += [f"{m.share:6.1%}  {m.state}  {m.name if names else f'p{i}'}" for i, m in enumerate(left, 1)]
    return "\n".join(lines) + "\n", len(worth)


def table(path, result):
    with path.open("w", encoding="utf-8", newline="") as file:
        out = csv.writer(file, lineterminator="\n")
        keys = ("name", "judged", "state", *NUMBERS, "reg", "konst", "channels", "bytes")
        out.writerow(keys)
        out.writerows([line[key] for key in keys] for line in result.materials)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("stages", nargs="+", metavar="stage", help="a stage's name, with or without :scenario")
    parser.add_argument("--pack", type=Path, required=True, help="GALAXY.GXP, or the folder with it")
    parser.add_argument("--out", type=Path, required=True, help="a folder outside of the repository; made if it isn't there")
    parser.add_argument("--build", type=Path, default=play.ROOT / "build-xbox", help="where default.xbe and default.map are")
    parser.add_argument("--pictures", type=int, default=8, metavar="N")
    parser.add_argument("--every", type=int, default=60, metavar="N", help="one picture in so many")
    parser.add_argument("--after", type=float, default=3, metavar="SECONDS", help="from the stage's start")
    parser.add_argument("--beside", action="store_true", help="also pictures with the Wii's colors, from a second run")
    parser.add_argument("--minutes", type=int, default=30, help="of this computer's time, the most for one run")
    options = parser.parse_args()
    if options.pictures < 1 or options.every < 1 or options.after < 0:
        parser.error("--pictures and --every are 1 or more, --after isn't negative")
    out = play.outside(options.out)
    pack = options.pack / "GALAXY.GXP" if options.pack.is_dir() else options.pack
    if not pack.is_file():
        sys.exit(f"there's no {pack}")
    if not play.check_build(options.build):
        sys.exit("it needs a developer build: GXB_DEVELOPER=1 python3 tools/build.py")
    scripts = [(stage, play.SKIP_CHECK + play.stage_line(stage)) for stage in options.stages]  # refuses a bad name before anything runs
    failed = 0
    with tempfile.TemporaryDirectory(prefix="gxb-colors-") as folder:
        exe = play.program(folder)
        for stage, script in scripts:
            to = out / stage.replace(":", "-")
            to.mkdir(parents=True, exist_ok=True)
            for old in (*to.glob("*.png"), *to.glob("*.txt"), *to.glob("*.csv")):
                old.unlink()
            for wii in (False, True)[:1 + options.beside]:
                numbers = []

                def image(number, width, height, data, wii=wii, numbers=numbers, to=to):
                    numbers.append(number)
                    (to / f"{len(numbers)}-{'wii' if wii else 'ours'}.png").write_bytes(play.png(width, height, data))

                started = time.monotonic()
                # heaps=2: with more memory than a console, so that a stage that doesn't fit yet can be looked at
                result = play.play(exe, options.build, pack, f"stage+{options.after:g}", 0, script, image,
                                   [f"judge={options.pictures},{options.every},{int(wii)}", "heaps=2", "patience=90", f"wall={options.minutes * 60}"])
                took = time.monotonic() - started
                if result.failed or not numbers:
                    (to / "log.txt").write_text("\n".join([*result.log, result.failed]) + "\n", encoding="utf-8", newline="\n")
                    print(f"{stage}: {(result.failed or 'no picture').splitlines()[0]}, see {to / 'log.txt'}", flush=True)
                    failed = 1
                if wii or not numbers:
                    continue
                text, count = report(stage, result, len(numbers), True)
                (to / "colors.txt").write_text(text, encoding="utf-8", newline="\n")
                (to / "nameless.txt").write_text(report(stage, result, len(numbers), False)[0], encoding="utf-8", newline="\n")
                table(to / "materials.csv", result)
                print(f"{stage}: {count} materials with a difference, {len(numbers)} pictures, {took:.0f} s: {to / 'colors.txt'}", flush=True)
    return failed


if __name__ == "__main__":
    sys.exit(main())
