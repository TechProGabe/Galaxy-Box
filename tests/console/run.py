#!/usr/bin/env python3
"""Boots the game on the made-up console with a made-up pack, from its entry point to the file select, and looks at the pictures.

  run.py                 everything below, about half a minute
  run.py --out DIR       also saves the pictures it looked at
  run.py --update        writes tests/console/pictures/ anew. Look at the pictures first
  run.py --sanitize      the player with the address and undefined-behavior sanitizers. Slow, not in CI

Direct3D's library and the driver of src/nv2a run as on a console, and what they push is drawn by painter.cpp. Checked:
  - the game gets there, and nothing was asked of the chip model that it doesn't know: methods, values, formats, blends
  - the title and the file select look like the small pictures in tests/console/pictures/, loading screen, logo and fade as they should
  - two runs give the same pictures to the byte, whatever is saved, and with one thread or many
  - a picture of the file select is the same when tests/nv2a/picture.h draws it

It needs a program that starts the game: GXB_START_GAME=1 python3 tools/build.py. What this can't show is in docs/testing.md,
"Pictures without a console". CXX picks the compiler. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import hashlib
import os
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import play  # noqa: E402

# Faults of the game's side that are known and reported. Take a line away with its fault.
KNOWN = {
    "on_wait() leaves its argument on the stack of": "src/nv2a/device.cpp: Direct3D's library calls the wait callback as stdcall",
}
SCRIPT = "title+0.6 press A B\ntitle-end release A B\n"  # the title stays long enough to be seen
COLUMNS, ROWS = 40, 30  # of a small picture: 16x16 pixels each
NEAR = 1.6              # sixteenths of the brightness that a part may differ
FEW = 12                # parts of 1200 that may differ more


def small(width, height, data):
    """The average color of each part, 0 to 15 for red, green and blue."""
    w, h = width // COLUMNS, height // ROWS
    parts = []
    for row in range(ROWS):
        lines = [data[(row * h + y) * width * 3:(row * h + y + 1) * width * 3] for y in range(h)]
        for column in range(COLUMNS):
            cells = [line[column * w * 3:(column + 1) * w * 3] for line in lines]
            parts += [sum(sum(cell[c::3]) for cell in cells) / (w * h * 17) for c in range(3)]
    return parts


def text_of(parts):
    digits = "".join(f"{min(round(p), 15):x}" for p in parts)
    return "".join(digits[i:i + COLUMNS * 3] + "\n" for i in range(0, len(digits), COLUMNS * 3))


def compare(name, parts, update):
    path = HERE / "pictures" / f"{name}.txt"
    if update:
        path.parent.mkdir(exist_ok=True)
        path.write_text(text_of(parts), encoding="utf-8", newline="\n")
        return ""
    if not path.exists():
        return f"{path} isn't there; run with --update"
    stored = [int(c, 16) for c in path.read_text(encoding="utf-8") if c != "\n"]
    if len(stored) != len(parts):
        return f"{path} isn't a small picture"
    wrong = [i // 3 for i in range(0, len(parts), 3) if any(abs(parts[i + c] - stored[i + c]) > NEAR for c in range(3))]
    if len(wrong) <= FEW:
        return ""
    rows, columns = [i // COLUMNS for i in wrong], [i % COLUMNS for i in wrong]
    return (f"the {name} doesn't look like tests/console/pictures/{name}.txt: {len(wrong)} of {COLUMNS * ROWS} parts differ, x {min(columns) * 16} to "
            f"{max(columns) * 16 + 16}, y {min(rows) * 16} to {max(rows) * 16 + 16}. See it with --out; if it's right, --update")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=ROOT / "build-xbox", help="where default.xbe and default.map are")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--update", action="store_true")
    parser.add_argument("--sanitize", action="store_true")
    options = parser.parse_args()
    out = play.outside(options.out) if options.out else None
    play.check_build(options.build)
    cxx = os.environ.get("CXX", "clang++")
    problems = []
    with tempfile.TemporaryDirectory(prefix="gxb-console-") as folder, ThreadPoolExecutor() as pool:
        temp = Path(folder)
        painter = [cxx, "-std=c++20", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-ffp-contract=off", "-Wall",
                   "-Wextra", "-Werror", "-pthread", "-I", ROOT / "include", "-I", ROOT / "src", HERE / "test_painter.cpp", HERE / "painter.cpp",
                   "-o", temp / "test_painter"]
        test = pool.submit(lambda: subprocess.run(painter, check=True))
        pack = pool.submit(play.made_up_pack, temp / "pack")
        exe = play.program(temp, options.sanitize)
        test.result()
        subprocess.run([temp / "test_painter"], check=True, env=dict(os.environ, ASAN_OPTIONS="symbolize=0"))
        pack = pack.result()

        def run(every, *more):
            images = {}
            started = time.monotonic()
            result = play.play(exe, options.build, pack, "file-select+2", every, SCRIPT,
                               lambda number, width, height, data: images.__setitem__(number, (width, height, data)), more)
            if result.failed:
                sys.exit("the game stopped: " + "\n".join(result.failed.splitlines()[:30]))
            return result, images, time.monotonic() - started

        result, images, took = run(1)
        count = len(result.pictures)
        print(f"the file select after {result.points['file-select']:.1f} s of the made-up console's time; {count} pictures in {took:.1f} s, "
              f"{result.methods} methods")
        for words, times in result.notes.items():
            reason = next((KNOWN[k] for k in KNOWN if words.startswith(k)), None)
            if reason:
                print(f"known: {words} ({reason})")
            else:
                problems.append(f"{words} ({times} times)")

        # The first picture at or after a place
        def at(place, seconds):
            since = result.points[place] + seconds
            return next(p[0] for p in result.pictures if p[1] >= since)

        def brightness(number):
            return sum(images[number][2]) / len(images[number][2])

        looked = {"loading": 1, "logo": at("logo", 1.0), "title": at("title", 0.4), "file-select": count}
        if not 1 < brightness(1) < 80:
            problems.append("the loading screen can't be seen")
        if any(brightness(n) for n in range(at("logo", 0.1), at("file-select-loads", -0.1))):
            problems.append("the logo scene isn't black, though the port has no picture there")
        first = next((n for n in images if n > looked["logo"] and brightness(n)), count)
        fade = [brightness(n) for n in range(first, at("title", 0.4))]
        if len(fade) < 4 or fade[0] > fade[-1] / 2 or any(b < a - 0.5 for a, b in zip(fade, fade[1:])):
            problems.append(f"the title doesn't fade in: {[round(b) for b in fade[:12]]}")
        for name in ("title", "file-select"):
            problems += filter(None, [compare(name, small(*images[looked[name]]), options.update)])
        width, height, data = images[count]
        if any(data[:width * 3 * 12]) or any(data[width * 3 * (height - 12):]):
            problems.append("the strips above and below the picture aren't black")
        if out:
            out.mkdir(parents=True, exist_ok=True)
            for name, number in looked.items():
                (out / f"{name}.png").write_bytes(play.png(*images[number]))

        again, others, took = run(20, "threads=1", f"compare={count - 5}")
        both = [(images[n], others[n]) for n in others]
        if len(both) < 5 or [p[:5] for p in again.pictures] != [p[:5] for p in result.pictures] or again.log != result.log:
            problems.append("the second run went another way")
        elif any(a != b for a, b in both):
            problems.append("the second run has other pictures")
        else:
            total = hashlib.sha256(b"".join(images[n][2] for n in images)).hexdigest()[:16]
            print(f"the same again, saving {len(both)} of {count} with one thread, in {took:.1f} s; all pictures: {total}")
        print(f"picture {count - 5} drawn with tests/nv2a/picture.h: {again.compare}")
        if not again.compare or int(again.compare.split()[0]) > 1500:
            problems.append("painter.cpp and picture.h don't agree")
    for problem in problems:
        print("FAILED: " + problem)
    if not problems:
        print("all ok")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
