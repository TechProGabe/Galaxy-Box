#!/usr/bin/env python3
"""Runs the game on this computer, without a console, and saves its pictures.

  play.py --out DIR                       boots on a made-up pack to the file select, and saves every 30th picture
  play.py --out DIR --pack GALAXY.GXP     your own pack, with its other parts beside it. It is only read
  play.py --out DIR --until title+3       a number of seconds since the start, or a place in the game, or seconds after one
  play.py --out DIR --press pad.txt       what the controller does
  play.py --out DIR --stage EggStarGalaxy:2   starts in a stage, 2 is the scenario. For ten seconds, or --until stage+30
  play.py --out DIR --every 1             every picture; 0 for none
  play.py --out DIR --quiet               a made-up pack without sound files
  play.py --out DIR --language french     as chosen in the options: english, french or spanish. Without it it's English
  play.py --out DIR --costs 5             costs.txt: what each function did with the processor in the last 5 seconds, for tools/costs.py

Writes DIR/00030.png and so on, DIR/sound.wav if there was sound, DIR/boot.log (what the console's log would have) and
DIR/pictures.txt (a line for each picture). A developer build also gives state.bin, for tools/statehash.py,
and with --prof prof.bin, for tools/prof.py. A training build gives pgo.bin, for tools/pgo.py.
DIR can't be inside this repository: with your own pack, these are pictures of the game, and they don't belong here.

It needs clang++ and a program that starts the game: GXB_START_GAME=1 python3 tools/build.py. For --stage it has to be a
developer build: GXB_DEVELOPER=1 python3 tools/build.py. The places, the format of pad
scripts and what this doesn't show are in docs/testing.md, "Pictures without a console". SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import hashlib
import os
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import wave
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import costs
import sym

ROOT = Path(__file__).resolve().parents[1]
CONSOLE = ROOT / "tests" / "console"
TO_FILE_SELECT = "title press A B\ntitle-end release A B\n"  # the title wants both at once
SKIP_CHECK = "0 press B\n1 release B\n"  # of a whole pack, which would take long here
LANGUAGES = ["english", "french", "spanish"]
COLUMNS = "number  seconds  steps  bytes pushed  draws  pixels drawn  copies of the screen  notes"


def program(folder, sanitize=False):
    """Builds tests/console/play.cpp into `folder`, and returns where it is."""
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    sources = [*sorted((CONSOLE / "xbox").glob("*.cpp")), CONSOLE / "painter.cpp", CONSOLE / "judge.cpp", CONSOLE / "play.cpp", CONSOLE / "census.cpp", ROOT / "tests" / "nv2a" / "vp_run.cpp",
               CONSOLE / "second.cpp", ROOT / "tests" / "audio" / "chip.cpp",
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


def made_up_pack(folder, size="stage"):
    subprocess.run(["cargo", "run", "--quiet", "--release", "--locked", "-p", "gxfixture", "--", "--size", size, folder],
                   cwd=ROOT / "prep", check=True)
    return Path(folder) / "GALAXY.GXP"


def check_build(build):
    """Is it a developer build? Ends if it doesn't start the game."""
    path = build / "default.map"
    names = path.read_text(encoding="utf-8", errors="replace") if path.exists() else ""
    if "gxb::nv2a::device_start(" not in names:
        sys.exit("there's no program that starts the game. Build it with: GXB_START_GAME=1 python3 tools/build.py")
    return "_gxb_autopad_start" in names


def stage_line(text):
    """The script's line for --stage NAME or NAME:SCENARIO."""
    name, _, scenario = text.partition(":")
    if not name.isalnum() or len(name) > 31 or scenario not in ("", *"123456789"):
        sys.exit(f"--stage {text}: it's a stage's name, such as EggStarGalaxy, and a scenario from 1 to 9, such as EggStarGalaxy:2")
    return f"title stage {name} {scenario or 1}\n"


BASE = 0x10000  # where every XBE is in memory


class Played:
    def __init__(self):
        self.log, self.points, self.pictures, self.notes, self.lines = [], {}, [], {}, []
        self.states, self.details, self.profile = b"", b"", b""  # of a developer build: tools/statehash.py, tools/prof.py
        self.counters = 0, 0, b""  # of a training build: from, to and the bytes, for tools/pgo.py
        self.methods, self.end, self.failed, self.compare = 0, 0.0, "", ""
        self.broken = 0  # the player itself ended, or somebody ended it: its exit code
        self.tables, self.wrote = 0, []  # tables of numbers in memory at most, and those that the game wrote to, with the option heaps=
        self.near = []  # files that a failed run was busy with, with the option heaps=
        self.callers = []  # (scene, heap, asked, running or made, bytes, blocks, function), with the option heaps=
        self.late = []  # (heap, bytes, times, functions): asked of a heap that outlives the scenes, after the start; with heaps=
        self.stages = {}  # name: number of stars, with the option heaps=
        self.judged, self.materials = {}, []  # what tests/console/judge.h counted, with the option judge=
        self.heaps, self.pools = [], []  # (scene, id, {name: number}), with the option heaps=
        self.stacks = []  # of each thread: its name, the most it used, its size
        self.costs, self.under, self.counted = [], {}, None  # with the option costs=: tools/costs.py
        self.stills, self.voices, self.sound = [], None, None  # (name, seconds); started, refused, stuck; rate and samples
        self.loud = None  # samples over full scale, the loudest in dB beside it, the seconds


def how_it_ended(code):
    """The player's exit code in words."""
    if code >= 0:
        return f"the player ended with {code}"
    try:
        name = signal.Signals(-code).name
    except ValueError:
        name = "of an unknown name"
    return f"signal {-code} ({name}) ended the player" + (" (so somebody or this computer did, perhaps for want of memory)" if name == "SIGKILL" else "")


def play(exe, build, pack, until, every, script, image=None, options=()):
    """Runs the game. image(number, width, height, bytes) gets each picture asked for, R8G8B8. A still's number is a text, "231-1": the
    first change of the screen after picture 231 that isn't a new picture."""
    result = Played()
    cut = False  # its output stops in the middle of something

    def take(size):
        nonlocal cut
        data = process.stdout.read(size)
        cut |= len(data) < size
        return data

    with tempfile.TemporaryDirectory(prefix="gxb-pad-") as folder:
        pad = Path(folder) / "pad.txt"
        pad.write_text(script, encoding="utf-8", newline="\n")
        # freed: whatever uses memory after the game gave it back finds rubbish, in every run and not only on a bad day
        with subprocess.Popen([exe, build, pack, until, str(every), pad, "freed=221", *options], stdout=subprocess.PIPE) as process:
            for line in process.stdout:
                if cut or not line.endswith(b"\n"):
                    cut = True
                    break
                kind, _, rest = line.decode("utf-8", "replace").rstrip("\n").partition(" ")
                if kind == "log":
                    result.log.append(rest)
                elif kind == "picture":
                    number, seconds, steps, words, draws, pixels, copies, drawn = rest.split()
                    result.pictures.append((int(number), float(seconds), int(steps), int(words) * 4, int(draws), int(pixels), copies == "1", drawn == "1"))
                    last = int(number)
                elif kind == "image":
                    width, height = map(int, rest.split())
                    data = take(width * height * 3)
                    if image and not cut:
                        image(last, width, height, data)
                elif kind == "still":
                    number, seconds = rest.split()
                    count = sum(name.startswith(number + "-") for name, _ in result.stills) + 1
                    last = f"{number}-{count}"
                    result.stills.append((last, float(seconds)))
                elif kind == "sound":
                    rate, frames = map(int, rest.split())
                    result.sound = rate, take(frames * 4)
                elif kind == "loud":
                    over, most, *when = rest.split()
                    result.loud = int(over), float(most), when
                elif kind == "states":
                    result.states = take(int(rest))
                elif kind == "details":
                    result.details = take(int(rest))
                elif kind == "profile":
                    result.profile = take(int(rest))
                elif kind == "counters":
                    start, end = map(int, rest.split())
                    result.counters = start, end, take(end - start)
                elif kind == "stack":
                    used, size, name = rest.split(" ", 2)
                    result.stacks.append((name, int(used), int(size)))
                elif kind == "voices":
                    result.voices = tuple(map(int, rest.split()))
                elif kind == "note":
                    times, _, words = rest.partition(" ")
                    result.notes[words] = int(times)
                elif kind == "point":
                    seconds, name = rest.split()
                    result.points[name] = float(seconds)
                elif kind == "heap":
                    scene, name, *numbers = rest.split()
                    result.heaps.append((scene, name, {key: int(value) for key, value in (n.split("=") for n in numbers)}))
                elif kind == "by":
                    scene, heap, how, size, blocks, name = rest.split(" ", 5)
                    result.callers.append((scene, heap, how, int(size), int(blocks), name))
                elif kind == "tables":
                    result.tables = max(result.tables, int(rest))
                elif kind == "wrote":
                    result.wrote.append(rest)
                elif kind == "judged":
                    result.judged = {key: int(value) for key, value in (n.split("=") for n in rest.split())}
                elif kind in ("material", "left"):
                    numbers, _, name = rest.partition(" name=")
                    result.materials.append({**dict(n.split("=") for n in numbers.split()), "name": name, "judged": kind == "material"})
                elif kind == "near":
                    result.near.append(rest)
                elif kind == "late":
                    size, times, heap, functions = rest.split(" ", 3)
                    result.late.append((heap, int(size), int(times), functions))
                elif kind == "stage":
                    stars, name = rest.split()
                    result.stages[name] = int(stars)
                elif kind == "pool":
                    numbers, _, name = rest.partition(" name=")
                    scene, *numbers = numbers.split()
                    result.pools.append((scene, name, {key: int(value) for key, value in (n.split("=") for n in numbers)}))
                elif kind == "cost":
                    at, *numbers = rest.split()
                    result.costs.append((int(at, 16), *map(int, numbers)))
                elif kind == "under":
                    at, share = rest.split()
                    result.under[int(at, 16)] = float(share)
                elif kind == "counted":
                    result.counted = tuple(map(int, rest.split()))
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
    if (process.returncode or cut) and not result.failed:
        result.broken = process.returncode
        at = f" after {len(result.pictures)} pictures, {result.pictures[-1][1]:.1f} s" if result.pictures else " before the first picture"
        result.failed = "\n".join([how_it_ended(process.returncode) + at + (", in the middle of a line" if cut else ""), *result.lines[-5:],
                                   *(["the last lines of the game's log:"] if result.log else []), *result.log[-5:]])
    return result


def png(width, height, data):
    def chunk(name, body):
        return struct.pack(">I", len(body)) + name + body + struct.pack(">I", zlib.crc32(name + body))

    rows = b"".join(b"\0" + data[y * width * 3:(y + 1) * width * 3] for y in range(height))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


def file_name(number):
    """00231.png, and 00231-1.png for a still."""
    first, _, still = str(number).partition("-")
    return f"{int(first):05}{'-' + still if still else ''}.png"


def wav(path, rate, samples):
    with wave.open(str(path), "wb") as file:
        file.setnchannels(2)
        file.setsampwidth(2)
        file.setframerate(rate)
        file.writeframes(samples)


def counters(result, build):
    """The file of counters as tools/pgo.py wants it, or nothing. The made-up console doesn't write main's line about the build, so its map says it."""
    start, end, data = result.counters
    if not data:
        return b""
    symbols = sym.Map((build / "default.map").read_text(encoding="utf-8", errors="replace"))
    marks = " ".join(f"{symbols.places[name] + BASE:08x}" for name in sym.MARKS)
    head = f"GXBPGO1 build {symbols.build}, image {BASE:08x}-{end:08x}, marks {marks}, counters {start:08x}-{end:08x}".encode()
    return head.ljust(256, b"\0") + data


def outside(path):
    path = path.resolve()
    if path == ROOT or ROOT in path.parents:
        sys.exit("--out can't be inside the repository: pictures of the game don't belong there")
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", type=Path, required=True, help="the folder for the pictures; made if it isn't there")
    parser.add_argument("--pack", type=Path, help="GALAXY.GXP, or the folder with it. Without: a made-up one")
    parser.add_argument("--quiet", action="store_true", help="the made-up pack without sound files")
    parser.add_argument("--stage", metavar="NAME[:N]", help="starts there, in scenario N (1), right from the title. Needs a developer build")
    parser.add_argument("--until", help="without: file-select+2, and with --stage stage+10")
    parser.add_argument("--press", type=Path, metavar="SCRIPT", help="without: A and B at the title, or nothing with --stage; and with --pack also B at the start")
    parser.add_argument("--prof", metavar="SECONDS", help="also prof.bin, for tools/prof.py. \"20 10\": 10 s of it, from second 20 on. A developer build")
    parser.add_argument("--costs", metavar="SECONDS", type=float, help="also costs.txt, of the last SECONDS")
    parser.add_argument("--language", choices=LANGUAGES, help="the options' row \"Language\"")
    parser.add_argument("--every", type=int, default=30, metavar="N")
    parser.add_argument("--build", type=Path, default=ROOT / "build-xbox", help="where default.xbe and default.map are")
    options = parser.parse_args()
    out = outside(options.out)
    if not check_build(options.build) and options.stage:
        sys.exit("only a developer build can start in a stage. Build it with: GXB_DEVELOPER=1 python3 tools/build.py")
    if options.press:
        script = options.press.read_text(encoding="utf-8")
    else:
        script = (SKIP_CHECK if options.pack else "") + ("" if options.stage else TO_FILE_SELECT)
    script = (stage_line(options.stage) if options.stage else "") + script
    until = options.until or ("stage+10" if options.stage else "file-select+2")
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="gxb-play-") as folder, ThreadPoolExecutor() as pool:
        exe = program(folder)
        pack = options.pack or made_up_pack(Path(folder) / "pack", "stage" if options.quiet else "loud")
        if pack.is_dir():
            pack = pack / "GALAXY.GXP"
        hashes, jobs = {}, []

        def image(number, width, height, data):
            hashes[number] = hashlib.sha256(data).hexdigest()[:16]
            jobs.append(pool.submit(lambda: (out / file_name(number)).write_bytes(png(width, height, data))))

        started = time.monotonic()
        result = play(exe, options.build, pack, until, options.every, script, image, [*([f"prof={options.prof}"] if options.prof else []), *([f"costs={options.costs}"] if options.costs else []),
                                                                                                  *([f"language={1 + LANGUAGES.index(options.language)}"] if options.language else [])])
        for job in jobs:
            job.result()
        took = time.monotonic() - started
        if result.voices and result.voices[0]:
            wav(out / "sound.wav", *result.sound)
    for name, data in (("state.bin", result.states), ("state.txt", result.details), ("prof.bin", result.profile),
                       ("pgo.bin", counters(result, options.build))):
        (out / name).unlink(missing_ok=True)
        if data:
            (out / name).write_bytes(data)
    if result.counted:
        (out / "costs.txt").write_text(costs.by_function(result, sym.Map((options.build / "default.map").read_text(encoding="utf-8", errors="replace"))), encoding="utf-8", newline="\n")
    lines = ["# " + COLUMNS]
    for number, seconds, steps, size, draws, pixels, copies, drawn in result.pictures:
        notes = " ".join(([] if drawn else ["not-drawn"]) + ([f"sha256:{hashes[number]}"] if number in hashes else []))
        lines.append(f"{number:6} {seconds:9.3f} {steps:3} {size:8} {draws:5} {pixels:9} {'copies' if copies else '-':6} {notes}".rstrip())
    lines += [f"{name:>8} {seconds:7.3f} the processor drew on the screen  sha256:{hashes.get(name, '-')}" for name, seconds in result.stills]
    lines += [f"# {seconds:.3f} {name}" for name, seconds in result.points.items()]
    lines += [f"# note, {times} times: {words}" for words, times in result.notes.items()]
    (out / "pictures.txt").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    (out / "boot.log").write_text("\n".join(result.log + ([result.failed] if result.failed else [])) + "\n", encoding="utf-8", newline="\n")
    count = len(result.pictures)
    print(f"{count} pictures, {len(jobs)} saved in {out}; {took:.1f} s, {count / max(took, 0.01) * 60:.0f} pictures a minute")
    for words, times in result.notes.items():
        print(f"note, {times} times: {words}")
    if result.loud:
        over, most, when = result.loud
        print(f"sound: the loudest {most:+.1f} dB from full scale" + (f", {over} samples cut off, in the seconds {' '.join(when)}" if over else ""))
    if result.failed:
        print("the game stopped: " + "\n".join(result.failed.splitlines()[:12]) + f"\nmore in {out / 'boot.log'}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
