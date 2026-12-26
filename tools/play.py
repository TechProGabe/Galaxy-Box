#!/usr/bin/env python3
"""Runs the game on this computer, without a console, and saves its pictures.

  play.py --out DIR                       boots on a made-up pack to the file select, and saves every 30th picture
  play.py --out DIR --pack GALAXY.GXP     your own pack, with its other parts beside it. It is only read
  play.py --out DIR --until title+3       a number of seconds since the start, or a place in the game, or seconds after one
  play.py --out DIR --press pad.txt       what the controller does
  play.py --out DIR --every 1             every picture; 0 for none

Writes DIR/00030.png and so on, DIR/boot.log (what the console's log would have) and DIR/pictures.txt (a line for each picture).
DIR can't be inside this repository: with your own pack, these are pictures of the game, and they don't belong here.

It needs clang++ and a program that starts the game: GXB_START_GAME=1 python3 tools/build.py. The places, the format of pad
scripts and what this doesn't show are in docs/testing.md, "Pictures without a console". SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CONSOLE = ROOT / "tests" / "console"
TO_FILE_SELECT = "title press A B\ntitle-end release A B\n"  # the title wants both at once
SKIP_CHECK = "0 press B\n1 release B\n"  # of a whole pack, which would take long here
COLUMNS = "number  seconds  steps  bytes pushed  draws  pixels drawn  copies of the screen  notes"


def program(folder, sanitize=False):
    """Builds tests/console/play.cpp into `folder`, and returns where it is."""
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    sources = [*sorted((CONSOLE / "xbox").glob("*.cpp")), CONSOLE / "painter.cpp", CONSOLE / "play.cpp", ROOT / "tests" / "nv2a" / "vp_run.cpp",
               *sorted((ROOT / "src" / "gx" / "vp").glob("*.cpp"))]
    flags = [cxx, "-std=c++20", "-O2", "-ffp-contract=off", "-Wall", "-Wextra", "-Werror", "-pthread", "-I", ROOT / "include", "-I", ROOT / "src"]
    if sanitize:
        flags += ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    objects = [Path(folder) / f"{i}.o" for i in range(len(sources))]
    with ThreadPoolExecutor() as pool:
        built = list(pool.map(lambda job: subprocess.run([*flags, "-c", job[0], "-o", job[1]]).returncode, zip(sources, objects)))
    out = Path(folder) / "play"
    if any(built) or subprocess.run([cxx, "-pthread", *(["-fsanitize=address,undefined"] if sanitize else []), *objects, "-o", out]).returncode:
        sys.exit("the player doesn't build")
    return out


def made_up_pack(folder):
    subprocess.run(["cargo", "run", "--quiet", "--release", "--locked", "-p", "gxfixture", "--", "--size", "stage", folder],
                   cwd=ROOT / "prep", check=True)
    return Path(folder) / "GALAXY.GXP"


def check_build(build):
    names = build / "default.map"
    if not names.exists() or "gxb::nv2a::device_start(" not in names.read_text(encoding="utf-8", errors="replace"):
        sys.exit("there's no program that starts the game. Build it with: GXB_START_GAME=1 python3 tools/build.py")


class Played:
    def __init__(self):
        self.log, self.points, self.pictures, self.notes, self.lines = [], {}, [], {}, []
        self.methods, self.end, self.failed, self.compare = 0, 0.0, "", ""


def play(exe, build, pack, until, every, script, image=None, options=()):
    """Runs the game. image(number, width, height, bytes) gets each picture asked for, R8G8B8."""
    result = Played()
    with tempfile.TemporaryDirectory(prefix="gxb-pad-") as folder:
        pad = Path(folder) / "pad.txt"
        pad.write_text(script, encoding="utf-8", newline="\n")
        with subprocess.Popen([exe, build, pack, until, str(every), pad, *options], stdout=subprocess.PIPE) as process:
            for line in process.stdout:
                kind, _, rest = line.decode("utf-8", "replace").rstrip("\n").partition(" ")
                if kind == "log":
                    result.log.append(rest)
                elif kind == "picture":
                    number, seconds, steps, words, draws, pixels, copies, drawn = rest.split()
                    result.pictures.append((int(number), float(seconds), int(steps), int(words) * 4, int(draws), int(pixels), copies == "1", drawn == "1"))
                elif kind == "image":
                    width, height = map(int, rest.split())
                    data = process.stdout.read(width * height * 3)
                    if image:
                        image(result.pictures[-1][0], width, height, data)
                elif kind == "note":
                    times, _, words = rest.partition(" ")
                    result.notes[words] = int(times)
                elif kind == "point":
                    seconds, name = rest.split()
                    result.points[name] = float(seconds)
                elif kind == "methods":
                    result.methods = int(rest)
                elif kind == "end":
                    result.end = float(rest.split()[0])
                elif kind == "failed":
                    result.failed = rest.replace("|", "\n")
                elif kind == "compare":
                    result.compare = rest
                else:
                    result.lines.append(line.decode("utf-8", "replace").rstrip())
    if process.returncode and not result.failed:
        result.failed = "\n".join(result.lines[-5:]) or f"the player ended with {process.returncode}"
    return result


def png(width, height, data):
    def chunk(name, body):
        return struct.pack(">I", len(body)) + name + body + struct.pack(">I", zlib.crc32(name + body))

    rows = b"".join(b"\0" + data[y * width * 3:(y + 1) * width * 3] for y in range(height))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


def outside(path):
    path = path.resolve()
    if path == ROOT or ROOT in path.parents:
        sys.exit("--out can't be inside the repository: pictures of the game don't belong there")
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", type=Path, required=True, help="the folder for the pictures; made if it isn't there")
    parser.add_argument("--pack", type=Path, help="GALAXY.GXP, or the folder with it. Without: a made-up one")
    parser.add_argument("--until", default="file-select+2")
    parser.add_argument("--press", type=Path, metavar="SCRIPT", help="without: A and B at the title, and with --pack also B at the start")
    parser.add_argument("--every", type=int, default=30, metavar="N")
    parser.add_argument("--build", type=Path, default=ROOT / "build-xbox", help="where default.xbe and default.map are")
    options = parser.parse_args()
    out = outside(options.out)
    check_build(options.build)
    script = options.press.read_text(encoding="utf-8") if options.press else (SKIP_CHECK if options.pack else "") + TO_FILE_SELECT
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="gxb-play-") as folder, ThreadPoolExecutor() as pool:
        exe = program(folder)
        pack = options.pack or made_up_pack(Path(folder) / "pack")
        if pack.is_dir():
            pack = pack / "GALAXY.GXP"
        hashes, jobs = {}, []

        def image(number, width, height, data):
            hashes[number] = hashlib.sha256(data).hexdigest()[:16]
            jobs.append(pool.submit(lambda: (out / f"{number:05}.png").write_bytes(png(width, height, data))))

        started = time.monotonic()
        result = play(exe, options.build, pack, options.until, options.every, script, image)
        for job in jobs:
            job.result()
        took = time.monotonic() - started
    lines = ["# " + COLUMNS]
    for number, seconds, steps, size, draws, pixels, copies, drawn in result.pictures:
        notes = " ".join(([] if drawn else ["not-drawn"]) + ([f"sha256:{hashes[number]}"] if number in hashes else []))
        lines.append(f"{number:6} {seconds:9.3f} {steps:3} {size:8} {draws:5} {pixels:9} {'copies' if copies else '-':6} {notes}".rstrip())
    lines += [f"# {seconds:.3f} {name}" for name, seconds in result.points.items()]
    lines += [f"# note, {times} times: {words}" for words, times in result.notes.items()]
    (out / "pictures.txt").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    (out / "boot.log").write_text("\n".join(result.log + ([result.failed] if result.failed else [])) + "\n", encoding="utf-8", newline="\n")
    count = len(result.pictures)
    print(f"{count} pictures, {len(jobs)} saved in {out}; {took:.1f} s, {count / max(took, 0.01) * 60:.0f} pictures a minute")
    for words, times in result.notes.items():
        print(f"note, {times} times: {words}")
    if result.failed:
        print("the game stopped: " + "\n".join(result.failed.splitlines()[:12]) + f"\nmore in {out / 'boot.log'}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
