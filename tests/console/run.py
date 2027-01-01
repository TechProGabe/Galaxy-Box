#!/usr/bin/env python3
"""Boots the game on the made-up console with a made-up pack, from its entry point to the file select, and looks at the pictures.

  run.py                 everything below, about four minutes
  run.py --only STEP...  only these steps. --help has their names
  run.py --jobs N        N steps at once and not two, with one player and the same packs for all
  run.py --out DIR       also saves the pictures it looked at
  run.py --update        writes tests/console/pictures/ anew. Look at the pictures first
  run.py --sanitize      the player with the address and undefined-behavior sanitizers. Slow, not in CI

Direct3D's library and the driver of src/nv2a run as on a console, and what they push is drawn by painter.cpp. A step that
fails, or stops with an error, doesn't keep the others from running. Checked:
  - the game gets there, and nothing was asked of the chip model that it doesn't know: methods, values, formats, blends
  - the title and the file select look like the small pictures in tests/console/pictures/, loading screen, logo and fade as they should
  - two runs give the same pictures to the byte, whatever is saved, and with one thread or many
  - a picture of the file select is the same when tests/nv2a/picture.h draws it
  - the sound chip (tests/audio) got voices, refused none, and the title is heard. The same from run to run, and all of it without sound data
  - the options screen, opened with Back over the file select: it looks as it should, inside the safe borders, and what was changed is
    saved. Afterwards the game's pictures go on to the byte as if nobody had opened it
  - the game in French as chosen in the options and in Spanish as the dashboard has it, the options in both, in the game's look and the plain one, and
    the choice read from settings.ini
  - the FPS counter: it reads 30, and beside it no pixel of any picture changes
  - the loading screen's music, made here with tools/loading_music.py: only while the files are checked, over the end of the song and on
    from its start, each side where it belongs, silent before the game begins; and nothing without the file, with a broken one, or at volume 0
  - in the file select, the left stick moves the pointer as the right one does: the same pictures to the byte
  - made-up movies through the game's own classes: movie.py, movie.cpp
  - the game's divisions by 0 go on as on the Wii, in every form of the instruction, and nobody else's do (test_divide.cpp)
  - in a developer build: a stage of the made-up pack, started by the game's own scene change. Mario walks and jumps there, looks as
    he should with his shadow, and does the same in a second run. He has effects (src/sdk/particle/pool.cpp)
  - the state hash of that stage (src/port/statehash.cpp) is the same when the processor is so slow that four steps go into a picture,
    and when memory began with other contents; and tools/statehash.py finds a single bit changed in Mario's place, by step and part
  - ten times from the made-up observatory to the stage and back: what stays in memory is the same after every round, nothing is loaded
    while a scene runs, and there is room in the list of files that a scene asks for
  - the way a player goes: the game plays by itself (src/port/roam.cpp) in a dome of the observatory, takes its pull star, chooses a galaxy,
    then a star in the list, and is in the galaxy. No heap that is full after the start is asked for more on the way
  - tools/owner/roam.py finds a crash, a hang, a leak and a far too large velocity that src/port/roam.cpp makes on purpose, and repeats one
  - the list of stages (src/port/stage_list.h): ten visits one after another, by misses and by the end of the lives, and the same memory is
    free at the start of each; with a controller through the pause menu, and nothing that was on E: has changed. The music goes on
  - the right stick as the camera, chosen in the options: it goes into Mario's eyes and out, turns to a pull star behind the camera, and there it
    is the pointer that takes hold of it; star bits near Mario come to him, far ones don't. With "pointer", the default, the same thumb does none of that,
    but the near star bits come all the same, until auto-grab is off
  - with the right trigger for A: it takes hold of the pull star. Hanging on it, the left stick moves the pointer away from it, and the trigger finds
    nothing; back on it, it does
  - while the observatory loads the screen stays black, though its map is drawn then to be copied. Through one of its doors, asked for in either
    step of a picture, the wipe closes over the still picture and not over black
  - Back + White writes the picture on the screen to a file, pixel for pixel, and the game goes on as without it (src/hw/shot.cpp)
  - the profiler (src/hw/prof.cpp) and tools/prof.py say of two threads what they do, as test_prof.cpp made them, and name the functions of the
    stage without changing its state hash. A developer build too
  - from there a scene change to a stage with a crowd of enemies and things: the flare of the last stage's bright object doesn't shine in
    the new one before that one's own is seen. With work left out in undrawn steps (src/port/frame_skip.cpp) and without: the same
    state hash and the same pictures, with two and with up to four steps in a picture, and more pictures when the processor is slow
  - the chip reads no texture, vertex or word that is still in the processor's cache (written.h), and with wbinvd switched off that is noticed
  - every function returns to where it was called from: a callback with the wrong calling convention stops the run (xbox/cpu.h)

It needs a program that starts the game: GXB_DEVELOPER=1 python3 tools/build.py. With GXB_START_GAME=1 only the stage is left out. What this can't show is in docs/testing.md,
"Pictures without a console". CXX picks the compiler. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import functools
import array
import hashlib
import math
import os
import re
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools" / "owner")]
import colors  # noqa: E402
import loading_music  # noqa: E402
import menus  # noqa: E402
import movie  # noqa: E402
import play  # noqa: E402
import prof  # noqa: E402
import scenes  # noqa: E402
import statehash  # noqa: E402
import sym  # noqa: E402

SCRIPT = "title+0.6 press A B\ntitle-end release A B\n"  # the title stays long enough to be seen
# Opened, down, "Widescreen" on, closed. In the logo scene the game's files aren't there yet
SIMPLE = "logo+0.2 tap BACK\nlogo+0.5 tap DOWN\nlogo+0.8 tap RIGHT\nlogo+1.1 tap B\n" + SCRIPT
OPTIONS = SCRIPT + "file-select+0.4 tap BACK\nfile-select+1.4 tap DOWN\nfile-select+1.8 tap RIGHT\nfile-select+2.6 tap B\n"
STAGE = play.stage_line("EggStarGalaxy") + "stage+1 stick left 0 1\nstage+2 tap A\n"
FLARE = 20, 80  # steps of the stage: its bright object has been seen, and is seen all the time in between
STAGE += "".join(f"EggStarGalaxy+{step}f state\n" for step in FLARE)
ROUNDS = 10  # from the observatory to the galaxy and back
BACK_AND_FORTH = (play.stage_line("AstroGalaxy") + play.stage_line("EggStarGalaxy")) * ROUNDS
# The seed is one that finds a galaxy soon. After a change of src/port/roam.cpp it may have to be another one
WAY = play.stage_line("AstroDome:1") + "stage+1 roam 1\n"
# Files that may be loaded while a scene runs, and why the picture may wait for them. Everything else has to be asked for before, or it
# is a hitch: in the lists of NameObjFactory.cpp, or in kExtra of src/sdk/dvd/scene_files.cpp
LATE = {}
# Begins with a camera that flies around, and then Mario flies in, 9 s together. HELD holds Start in both of them
WATCH = play.stage_line("EggStarGalaxy:4") + "stage+13 state\n"
HELD = WATCH.replace("stage+13", "stage+1 press START\nstage+2.2 release START\nstage+3.1 press START\nstage+4.4 release START\nstage+13")
# The right stick as the camera (I05), chosen in the options, before any star bit is in reach. Then into Mario's eyes, where the left stick doesn't walk, out again, and
# round to a pull star that was behind the camera. There the stick is the pointer, and A holds on
def right_stick_is(*rows):
    return play.stage_line("OceanFloaterLandGalaxy") + "".join(f"stage+{line}\n" for line in (
        "0.6 tap BACK", "0.8 tap R", *rows, "2.2 tap B", "2.6 stick left 0 1", "4 stick left 0 0", "4.7 stick right 0 1", "5.1 stick right 0 0",
        "5.8 stick left 0 1", "6.4 stick left 0 0", "6.6 tap RSTICK", "7.6 stick right 1 0", "8.6 stick right 0 0", "9.3 stick right 0.35 0.7",
        "9.55 stick right 0 0", "9.9 press A", "12 state"))


CAMERA = right_stick_is("1 tap RIGHT")
# As the pointer, the default. And then with the row "Auto-grab bits", three below, off
# The right trigger is A on a pull star. Let go of, Mario hangs there for three seconds, and the left stick aims. Scripts are behind the stage's time: the options were open
AWAY, AND_BACK = (CAMERA.replace("press A", "press R").replace("stage+12 state", f"stage+10.8 release R\nstage+11 stick left 1 0\nstage+11.4 stick left {x} 0\n"
                                 "stage+11.8 stick left 0 0\nstage+11.9 press R\nstage+15.5 state") for x in (0, -1))
GRAB, POINTER = right_stick_is(), right_stick_is("1.2 tap DOWN", "1.4 tap DOWN", "1.6 tap DOWN", "1.9 tap LEFT")
CROWD = STAGE[:STAGE.index("\n") + 1] + play.stage_line("HeavensDoorGalaxy").replace("title", "stage+1", 1) + "".join(
    f"HeavensDoorGalaxy+{line}\n" for line in ("0.5 stick left 0 1", "1.5 tap A", "2 stick left 1 0", "2.5 tap X", "2f state", *(f"{n}f state" for n in FLARE)))
SAFE = 52, 39, 588, 441  # as src/port/options/draw.cpp has it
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


def flares(details, step):
    """The three parts of the lens flare at that step: name, is it dead, nerve, for how many steps."""
    return sorted((name, flags[1] == "1", nerve, int(steps)) for key, (name, flags, nerve, _, steps, *_) in statehash.actors(details).items()
                  if key[1] == step and name in ("レンズフレアリング", "グレア（円形）", "グレア（ライン）"))


def flare_blinks(details):
    """The lens flare (src/fx/query.cpp) says how long it has been as it is. Empty: since before the first of the two steps, and on."""
    seen = [[(name, nerve, steps) for name, _, nerve, steps in flares(details, step)] for step in FLARE]
    if len(seen) != 2 or len(seen[0]) != 3 or len(seen[1]) != 3:
        return f"it isn't there: {seen}"
    if [(name, nerve, steps + FLARE[1] - FLARE[0]) for name, nerve, steps in seen[0]] != seen[1]:
        return f"it changed: {seen}"
    return ""


def flare_stays_behind(details):
    """After a scene change. Empty: the flare is off at the new stage's second step, and comes on once after it."""
    early, late = flares(details, 2), flares(details, FLARE[0])
    if len(early) != 3 or not all(dead for _, dead, _, _ in early):
        return f"it is on before its bright object can have been seen: {early}"
    if any(dead or steps >= FLARE[0] - 2 for _, dead, _, steps in late):
        return f"it didn't come on after that: {late}"
    return flare_blinks(details)


def loudest(sound, start, end):
    """The highest sample between two times."""
    rate, data = sound
    samples = array.array("h", data[int(start * rate) * 4:int(end * rate) * 4])
    return max(map(abs, samples), default=0)


def outside_of_safe(width, height, data):
    """Are there pixels outside of the safe borders that aren't like the corner's?"""
    left, top, right, bottom = SAFE
    corner = data[:3]
    if data[:width * 3 * top] != corner * (width * top) or data[width * 3 * bottom:] != corner * (width * (height - bottom)):
        return True
    lines = [data[y * width * 3:(y + 1) * width * 3] for y in range(top, bottom)]
    return any(line[:left * 3] != corner * left or line[right * 3:] != corner * (width - right) for line in lines)


def beside_safe(one, other):
    """The pixels outside of the safe borders that differ between two pictures."""
    width, height, data = one
    left, top, right, bottom = SAFE
    found = []
    for y in range(height):
        for start, end in ((0, left), (right, width)) if top <= y < bottom else ((0, width),):
            a, b = ((y * width + x) * 3 for x in (start, end))
            if data[a:b] != other[2][a:b]:
                found += [(x, y) for x in range(start, end) if any(data[(y * width + x) * 3 + c] != other[2][(y * width + x) * 3 + c] for c in range(3))]
    return found


def profiled(exe, build, folder, say):
    """What is wrong with the samples of test_prof.cpp: a list of sentences."""
    result = subprocess.run([exe, build, folder / "prof.bin"], capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode:
        return ["test_prof: " + (result.stdout + result.stderr)[-2000:]]
    symbols = sym.Map((build / "default.map").read_text(encoding="utf-8", errors="replace"))
    profile = prof.Profile((folder / "prof.bin").read_bytes())
    problems = sym.check_build(profile.build, symbols)
    done, locked = {}, 0
    for line in result.stdout.splitlines():
        kind, _, rest = line.partition(" ")
        if kind == "time":
            thread, address, kernel, ns = rest.split()
            done[thread, prof.function_of(symbols, (0, thread, kernel == "1", int(address, 16)))[0]] = int(ns)
        elif kind == "locked":
            locked = int(rest)
    seen = {}
    for sample in profile.samples:
        key = sample[1], prof.function_of(symbols, sample)[0]
        seen[key] = seen.get(key, 0) + 1
    # Work between the end of a sleep, which is a tick, and the next tick. The profiler can't see it well (docs/performance.md), so it is
    # apart: the others' shares are of the rest. If this ever gets its full share, the document is wrong
    early, early_ns = next((name, ns) for (thread, name), ns in done.items() if thread == "early")
    early_seen = seen.pop(("main", early), 0)
    main_ns, main_seen = (sum(n for (thread, _), n in of.items() if thread == "main") for of in (done, seen))
    true, found = early_ns / (early_ns + main_ns), early_seen / max(early_seen + main_seen, 1)
    say(f"  {early}, right after a sleep: {100 * true:.1f}% of its thread's time, only {100 * found:.1f}% of its samples")
    if found > true / 2:
        problems.append("the profiler sees work right after a sleep: docs/performance.md says that it doesn't")
    for (thread, name), ns in done.items():
        if thread != "main":
            continue
        true, found = ns / main_ns, seen.get((thread, name), 0) / max(main_seen, 1)
        say(f"  {name}: {100 * true:.1f}% of the rest, {100 * found:.1f}% of its samples")
        if abs(true - found) > 4 * (true * (1 - true) / max(main_seen, 1)) ** 0.5:
            problems.append(f"the profiler is wrong about {name}")
    # It starts with a tick and takes 2.7 ms, so two ticks hit it. That is what the profiler can't see: docs/performance.md
    others = sum(n for (thread, _), n in seen.items() if thread == "audio")
    if not 0.7 < others / profile.seconds / (sum(ns for (thread, _), ns in done.items() if thread == "audio") / 2.7e6 * 2 / 9) < 1.05:
        problems.append(f"{others} samples of the other thread")
    late = sum(n for _, n in profile.late)
    if not 2 * locked <= late <= 4 * locked or not profile.end or profile.end["lost"]:
        problems.append(f"{late} ms weren't seen, with interrupts off {locked} times for 3.4 ms; the end: {profile.end}")
    return problems


# Pointing at the pause menu's second button, then at the window's "yes", in the made-up layouts. The game asks whether to save first
LEAVE = """visit1+2.5 press START
visit1+3 release START
visit1+4 stick right -0.95 -0.31
visit1+260f stick right 0 0
visit1+5 tap A
visit1+6.5 stick right 0.56 1
visit1+415f stick right 0 0
visit1+8 tap A
visit1+14 tap A
visit1+17 tap A
"""
VISITS = 10
EGG_STAR, ASTRO = "R", "L"  # ten rows on or back in the list of the made-up pack, from one end to the other
# Five misses are the end of the lives, and then the game asks whether to save. Where the pointer has to be: as above, from the middle
FROM_THE_LIST = "title+0.5 press X Y\nlist1+0.2 release X Y\n" + "".join(
    f"list{n}+0.4 tap {EGG_STAR if n % 2 else ASTRO}\nlist{n}+0.6 tap A\nvisit{n}+0.5 miss\n" for n in range(1, VISITS + 1)) + (
    "visit5+8 stick right -0.38 1\nvisit5+498f stick right 0 0\n" + "".join(f"visit5+{s} tap A\n" for s in (11, 13, 15, 17, 19)))


# The list, a stage, out of it, the list, the title, the file select, and back to the dashboard
THE_WHOLE_WAY = ("title+0.5 press X Y\nlist1+0.2 release X Y\nlist1+0.4 tap R\nlist1+0.7 tap A\n" + LEAVE +
                 "list2+1 tap B\nlist2+9 press A B\nlist2+10 release A B\nfile-select+1 tap X Y\nlist2+16 press L R BACK BLACK\n")


STEPS = {}  # name: (function, does it need a developer build), in the order they run


def step(name, developer=False):
    def add(function):
        STEPS[name] = function, developer
        return function
    return add


class Step:
    """What a step gets: it says things, notes what is wrong, and runs the game. Its words come out together at its end."""

    def __init__(self, suite):
        self.suite, self.words, self.problems = suite, [], []

    def say(self, words):
        self.words.append(words)

    def fail(self, problem):
        if problem:
            self.problems.append(problem)

    def run(self, every, *more, pack="loud", until="file-select+2", script=SCRIPT):
        images = {}
        started = time.monotonic()
        result = play.play(self.suite.exe, self.suite.options.build, self.suite.pack(pack), until, every, script,
                           lambda number, width, height, data: images.__setitem__(number, (width, height, data)), more)
        if result.failed:
            raise RuntimeError("the game stopped: " + "\n".join(result.failed.splitlines()[:30]))
        for words, times in result.notes.items():
            self.fail(f"{words} ({times} times)")
        for line in result.log:
            if "is lent out" in line:  # src/port/words.cpp took its room, because nothing should ever show it. Said in a developer build
                self.fail(line)
        return result, images, time.monotonic() - started

    def start(self):
        """Every picture up to the file select. Several steps look at it, and it runs once."""
        return self.suite.once("start", lambda: self.run(1))

    def stage(self):
        """The same for the stage."""
        def go():
            stage, images, took = self.run(1, until="stage+3", script=STAGE)
            in_air = next((p[0] for p in stage.pictures if p[1] >= stage.points["stage"] + 2.4), None)
            if in_air is None:  # as with the octree of its CollisionArea the wrong way round: lines then look for it for seconds
                raise RuntimeError(f"the stage's pictures stop {stage.pictures[-1][1] - stage.points['stage']:.1f} s after its start")
            return stage, images, took, in_air
        return self.suite.once("stage", go)

    def state(self, *more):
        """The stage once more in another way, and what its state hash says of the difference."""
        other, _, _ = self.run(0, *more, until="stage+3", script=STAGE)
        return other, statehash.compare(statehash.read(self.stage()[0].states, "the first run"), statehash.read(other.states, "the second"))

    def save(self, name, image):
        out = self.suite.out
        if out:
            out.mkdir(parents=True, exist_ok=True)
            (out / f"{name}.png").write_bytes(play.png(*image))

    def compare(self, name, image):
        self.fail(compare(name, small(*image), self.suite.options.update))


class Suite:
    def __init__(self, options, temp):
        self.options, self.temp = options, temp
        self.out = play.outside(options.out) if options.out else None
        self.exe = None  # the player
        self.lock, self.locks, self.kept = threading.Lock(), {}, {}

    def once(self, name, make):
        """What make() returns or raises, from the first step that asks. The others wait for it."""
        with self.lock:
            mine = self.locks.setdefault(name, threading.Lock())
        with mine:
            if name not in self.kept:
                try:
                    self.kept[name] = make(), None
                except Exception as error:
                    self.kept[name] = None, error
            value, error = self.kept[name]
        if error:
            raise error
        return value

    def pack(self, size):
        def make():
            with self.once("cargo", threading.Lock):  # one after the other
                return play.made_up_pack(self.temp / size, size)
        return self.once(size + ".gxp", make)


def go(suite, names, jobs):
    """Runs these steps, and whatever one of them does, the others too. Returns how many failed."""
    def one(name):
        its, started = Step(suite), time.monotonic()
        try:
            STEPS[name][0](its)
        except (Exception, SystemExit) as error:  # play.py and others leave with sys.exit()
            where = [at for at in traceback.extract_tb(error.__traceback__) if at.filename.startswith(str(ROOT))][-1]
            its.fail(f"{type(error).__name__}: {error} ({Path(where.filename).name}:{where.lineno})")
        return name, its, time.monotonic() - started

    failed = []
    with ThreadPoolExecutor(jobs) as pool:
        for done in as_completed([pool.submit(one, name) for name in names]):
            name, its, took = done.result()
            print(f"--- {name}, {took:.1f} s")
            for line in [*its.words, *(f"FAILED: {name}: {problem}" for problem in its.problems)]:
                print(line)
            sys.stdout.flush()
            if its.problems:
                failed.append(name)
    print(f"FAILED: {len(failed)} of {len(names)} steps: {' '.join(failed)}" if failed else f"all ok, {len(names)} steps")
    return len(failed)


def program(s, name, sources, *flags):
    """Builds one of the tests in C++."""
    out = s.suite.temp / name
    subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++20", "-g", "-Wall", "-Wextra", "-Werror", "-pthread", *flags, HERE / f"{name}.cpp", *sources,
                    "-o", out], check=True)
    return out


def spoken(s, command):
    """Runs a program, and what it prints are the step's words."""
    done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=dict(os.environ, ASAN_OPTIONS="symbolize=0"))
    s.say(done.stdout.decode("utf-8", "replace").rstrip("\n"))
    if done.returncode:
        s.fail(f"{Path(command[0]).name} ended with {done.returncode}")


CHECKED = "-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"


@step("painter")
def painter(s):
    spoken(s, [program(s, "test_painter", [HERE / "painter.cpp", HERE / "second.cpp", ROOT / "tests" / "nv2a" / "vp_run.cpp",
                                           *sorted((ROOT / "src" / "gx" / "vp").glob("*.cpp"))],
                       *CHECKED, "-ffp-contract=off", "-I", ROOT / "include", "-I", ROOT / "src")])


@step("cpu")
def cpu(s):
    spoken(s, [program(s, "test_cpu", [HERE / "xbox" / "cpu.cpp"], *CHECKED)])


@step("cache")
def cache(s):
    """Every run looks whether the chip reads what is still in the processor's cache (written.h). Without any write-back it must find some."""
    blind = play.play(s.suite.exe, s.suite.options.build, s.suite.pack("loud"), "title+0.5", 1, SCRIPT, None, ("wbinvd=0",))
    for what in ("a texture", "vertices"):
        if not any(f"reads {what} still in the processor's cache" in words for words in blind.notes):
            s.fail(f"nobody notices {what} that the processor never wrote back: {blind.failed or blind.notes}")


@step("divide")
def divide(s):
    spoken(s, [program(s, "test_divide", [HERE / "xbox" / "cpu.cpp", HERE / "xbox" / "machine.cpp"], "-O2"), s.suite.options.build])


@step("prof", developer=True)
def known_load(s):
    exe = program(s, "test_prof", [HERE / "xbox" / "cpu.cpp", HERE / "xbox" / "machine.cpp"], "-O2")
    s.say("the profiler, with a load that is known:")
    s.problems += profiled(exe, s.suite.options.build, s.suite.temp, s.say)


@step("movies")
def movies(s):
    text, wrong = movie.run(s.suite.temp, s.suite.options.build, s.suite.pack("loud"))
    s.say(text.rstrip("\n"))
    s.problems += wrong


def late(log):
    """Files loaded while a scene ran: a list of sentences."""
    files = [line.split("[late] ")[1].split(" ", 1) for line in log if "[late] " in line]
    return [f"{file} is loaded while {stage} runs, and the picture waits for it" for stage, file in files if file not in LATE]


@step("start")
def the_start(s):
    """From the entry point to the file select: pictures, a second run, the sound."""
    result, images, took = s.start()
    count = len(result.pictures)
    s.say(f"the file select after {result.points['file-select']:.1f} s of the made-up console's time; {count} pictures in {took:.1f} s, "
          f"{result.methods} methods")
    # The first picture at or after a place
    def at(place, seconds):
        since = result.points[place] + seconds
        return next(p[0] for p in result.pictures if p[1] >= since)

    def brightness(number):
        return sum(images[number][2]) / len(images[number][2])

    looked = {"loading": 1, "logo": at("logo", 1.0), "title": at("title", 0.4), "file-select": count}
    if not 1 < brightness(1) < 80:
        s.fail("the loading screen can't be seen")
    if any(brightness(n) for n in range(at("logo", 0.1), at("file-select-loads", -0.1))):
        s.fail("the logo scene isn't black, though the port has no picture there")
    first = next((n for n in images if n > looked["logo"] and brightness(n)), count)
    fade = [brightness(n) for n in range(first, at("title", 0.4))]
    if len(fade) < 4 or fade[0] > fade[-1] / 2 or any(b < a - 0.5 for a, b in zip(fade, fade[1:])):
        s.fail(f"the title doesn't fade in: {[round(b) for b in fade[:12]]}")
    for name in ("title", "file-select"):
        s.compare(name, images[looked[name]])
    # Xbox controls in the game's prompts (U07): the font has 10 of them, the title's archive two pictures with names made up for this
    ours = [line for line in result.log if "prompts: " in line]
    for words, times in (("10 characters of the picture font are ours", 1), ("1 pictures in the messages became others", 1), ("a layout's picture is ours", 2)):
        if s.suite.developer or "layout" not in words:
            if sum(words in line for line in ours) != times:
                s.fail(f"not {times} x \"{words}\" in the log: {ours}")
    # And our own lines in its messages (U08)
    ours = [line for line in result.log if "words: " in line]
    if len(ours) != 1 or "3 messages speak of the pad" not in ours[0]:
        s.fail(f"not one line with 3 changed messages: {ours}")
    width, height, data = images[count]
    if any(data[:width * 3 * 12]) or any(data[width * 3 * (height - 12):]):
        s.fail("the strips above and below the picture aren't black")
    for name, number in looked.items():
        s.save(name, images[number])

    again, others, took = s.run(20, "threads=1", f"compare={count - 5}")
    both = [(images[n], others[n]) for n in others]
    if len(both) < 5 or [p[:5] for p in again.pictures] != [p[:5] for p in result.pictures] or again.log != result.log or again.sound != result.sound:
        s.fail("the second run went another way")
    elif any(a != b for a, b in both):
        s.fail("the second run has other pictures")
    else:
        total = hashlib.sha256(b"".join(images[n][2] for n in images)).hexdigest()[:16]
        s.say(f"the same again, saving {len(both)} of {count} with one thread, in {took:.1f} s; all pictures: {total}")
    s.say(f"picture {count - 5} drawn with tests/nv2a/picture.h: {again.compare}")
    if not again.compare or int(again.compare.split()[0]) > 100:
        s.fail("painter.cpp and picture.h don't agree")

    started, refused, stuck = result.voices or (0, 0, 0)
    title = loudest(result.sound, result.points["title"], result.points["file-select"]) if result.sound else 0
    s.say(f"{started} voices; the loudest sample from the title to the file select is {title}")
    if not started or refused or stuck or title < 1000:
        s.fail(f"sound: {started} voices, {refused} refused, {stuck} stuck")


def tone(sound, side, start, end, hz):
    """How strong one frequency is in one side of the sound, 0 to 32768."""
    rate, data = sound
    samples = array.array("h", data[int(start * rate) * 4:int(end * rate) * 4])[side::2]
    turn = [2 * math.pi * hz * i / rate for i in range(len(samples))]
    return 2 * math.hypot(sum(s * math.cos(t) for s, t in zip(samples, turn)), sum(s * math.sin(t) for s, t in zip(samples, turn))) / max(1, len(samples))


@step("loading-music")
def the_loading_music(s):
    """The loading screen's music, with a disk so slow that the check takes as long as a song."""
    rate, seconds = 48000, 11.0  # three pieces of 4.8 s, the last one with silence
    left, right = (array.array("h", (round(12000 * math.sin(2 * math.pi * hz * i / rate)) for i in range(int(seconds * rate)))) for hz in (440, 1000))
    made = loading_music.convert(rate, left, right)
    song, broken = s.suite.temp / "tone.gxm", s.suite.temp / "broken.gxm"
    song.write_bytes(made)
    broken.write_bytes(made[:-1])

    def boot(*more):
        result, _, _ = s.run(0, "disk=650", "patience=60", *more, until="logo", pack="stage")
        return result, [line for line in result.log if line.startswith("loading music")]

    played, said = boot(f"music={song}")
    checked = next((int(m[1]) / 1000 for line in played.log if (m := re.search(r"checked \d+ MiB in (\d+) ms", line))), 0)
    logo = played.points["logo"]
    level = 12000 * 0.32 * 10 ** (-4 / 20)  # kRoom of gxb/audio_core.h
    s.say(f"the loading screen's music: {said}, a check of {checked:.1f} s, the logo after {logo:.1f} s")
    if said != ["loading music: 3 pieces"] or checked < 18.5:
        s.fail("the music didn't play, or not long enough to begin anew")
    heard = []
    for at in (2.5, 6.5, 10.5, 17.5):  # in each piece, and in the second round after 3 s of silence
        heard.append([round(tone(played.sound, side, at, at + 0.2, hz)) for side in range(2) for hz in (440, 1000)])
    s.say(f"left at 440 and 1000 Hz, right at 440 and 1000 Hz: {heard}")
    if any(not 0.8 * level < v < 1.2 * level for row in heard for v in (row[0], row[3])) or any(v > level / 50 for row in heard for v in (row[1], row[2])):
        s.fail(f"it should be {level:.0f}, 0, 0, {level:.0f}")
    if loudest(played.sound, 0, 0.3) or loudest(played.sound, logo - 0.2, logo):
        s.fail("there is sound before the check, or when the game begins")
    if not played.voices or played.voices[1] or played.voices[2]:
        s.fail(f"voices: {played.voices}")

    def heard_any(result):  # no voice, no sound at all
        return bool(result.sound and loudest(result.sound, 0, result.points["logo"]))

    without, said = boot()
    if len(said) != 1 or "no LOADING.GXM" not in said[0] or heard_any(without):
        s.fail(f"without the file: {said}")
    plain = next(int(m[1]) / 1000 for line in without.log if (m := re.search(r"checked \d+ MiB in (\d+) ms", line)))
    s.say(f"the check without music: {plain:.1f} s")
    refused, said = boot(f"music={broken}")
    if len(said) != 1 or "can't be used" not in said[0] or heard_any(refused):
        s.fail(f"with a broken file: {said}")
    silent, said = boot("volume=0")
    if said or heard_any(silent):  # it would say that there is no file
        s.fail(f"at volume 0 it still looks for the file: {said}")


@step("options-simple")
def options_simple(s):
    """The options screen before the game's files are loaded: the port draws it itself."""
    opened, more, took = s.run(1, until="file-select+0.2", script=SIMPLE)
    s.say(f"the simple options screen, in the logo scene: {len(opened.stills)} pictures of it, in {took:.1f} s")
    if len(opened.stills) != 4:
        s.fail(f"the options screen changed {len(opened.stills)} times, not 4")
    else:
        screens = [more[name] for name, _ in opened.stills]  # opened, down, "Widescreen" on, saving
        s.compare("options-simple", screens[2])
        if any(outside_of_safe(*screen) for screen in screens):
            s.fail("the options screen draws outside of the safe borders")
        s.save("options-simple", screens[2])
    s.fail(options_log(opened, []))


@step("languages")
def languages(s):
    """French as chosen in the options, Spanish as the dashboard's: the game reads that language's files, and the port's own screen speaks it."""
    def spoken_in(run):
        return [line for line in run.log if line.startswith("[language]")]

    system = SCRIPT + "file-select+0.4 tap BACK\nfile-select+1 tap L\n"  # to the row "Language"
    for name, option, says in (("french", "language=2", "French, from the options"), ("spanish", "dashboard=5", "Spanish, as the dashboard")):
        opened, images, took = s.run(1, option, script=system)
        if spoken_in(opened) != ["[language] " + says]:
            s.fail(f"{name}: the log says {spoken_in(opened)}")
        if not any("messages speak of the pad" in line for line in opened.log):
            s.fail(f"{name}: none of our lines are in the game's messages")
        if not any(line.startswith("[options] drawn") for line in opened.log):
            s.fail(f"{name}: the options aren't drawn by the game")
        screen = images[max(n for n in images if isinstance(n, int))]
        s.compare(f"options-{name}", screen)
        s.save(f"options-{name}", screen)
        plain, more, again = s.run(1, option, until="logo+1.4", script="logo+0.2 tap BACK\nlogo+0.5 tap L\n")
        screens = [more[number] for number, _ in plain.stills]
        if len(screens) != 2:
            s.fail(f"{name}: the plain options screen changed {len(screens)} times, not 2")
        else:
            s.compare(f"options-simple-{name}", screens[1])
            s.save(f"options-simple-{name}", screens[1])
            if any(outside_of_safe(*each) for each in screens):
                s.fail(f"{name}: the plain options screen draws outside of the safe borders")
        s.say(f"the game and the options in {name.capitalize()}, in {took + again:.1f} s")

    # From the file, as on a console. A word that is no language is the dashboard's, and the file is put right
    for words, says, kept in (("french", "French, from the options", "french"), ("klingon", "Spanish, as the dashboard", "xbox")):
        with tempfile.TemporaryDirectory(prefix="gxb-drive-") as folder:
            path = Path(folder) / "filesE:%UDATA%47580001%settings.ini"
            path.write_bytes(f"language = {words}\r\n".encode())
            read, _, _ = s.run(0, "hand=1", f"drive={folder}", "dashboard=5", until="title+0.2", script="")
            if spoken_in(read) != ["[language] " + says] or not re.match(rf"language = {kept}\s", path.read_bytes().decode()):
                s.fail(f"with \"{words}\" in settings.ini: {spoken_in(read)}, and the file says {path.read_bytes()[:60]}")
            if any("bad value for language" in line for line in read.log) != (words != kept):
                s.fail(f"with \"{words}\" in settings.ini, the log doesn't say what it should")
    s.say("the language from settings.ini, a good one and a bad one")


def options_log(run, before):
    said = [line for line in run.log if line in ("[options] open", "[settings] saved", "[options] closed") or line.startswith("[options] drawn")]
    wanted = [*before, "[options] open", "[settings] saved", "[options] closed"]
    if len(said) != len(wanted) or not all(line.startswith(start) for line, start in zip(said, wanted)):
        return f"the options screen didn't open, save and close: {said}"
    return ""


@step("options")
def options_screen(s):
    """The options over the file select, drawn by the game while no step of it runs."""
    plain, images, _ = s.start()
    opened, more, took = s.run(1, until="file-select+5", script=OPTIONS)
    s.fail(options_log(opened, ["[options] drawn"]))
    if opened.stills:
        s.fail("the port has drawn on the screen itself")
    # From where the logo scene has loaded its files. How many pictures come before that depends on when exactly that is: the loading
    # screen's, and black ones, which the_start() looks at
    ours, theirs = (next(p[0] for p in run.pictures if p[1] >= run.points["file-select-loads"]) for run in (plain, opened))
    count = len(images)
    other = next((n for n in range(ours, count + 1) if images[n] != more.get(n - ours + theirs)), None)
    if not other:
        return s.fail("the options screen isn't seen")
    first, last = other - ours + theirs, max(p[0] for p in opened.pictures)
    # The game goes on where it was, so the pictures after it are the plain run's, only later
    back = next((n for n in range(first, last) if all(images[other + i] == more.get(n + i) for i in range(4))), None)
    if back is None:
        return s.fail("after the options screen, the game's pictures aren't what they are without")
    wrong = next((i for i in range(count + 1 - other) if images[other + i] != more.get(back + i, images[other + i])), None)
    if wrong is not None:
        s.fail(f"after the options screen, picture {other + wrong} isn't what it is without")
    # Behind them stands the picture that the game would have drawn next, but for its star pointer
    pointer = beside_safe(images[other], more[first])
    if pointer and max(y for _, y in pointer) - min(y for _, y in pointer) >= 64:  # its made-up layout is a row across the picture
        s.fail("the options draw outside of the safe borders, or the game behind them isn't where it was")
    moved = next((n for n in range(first + 1, back) if beside_safe(more[first], more[n])), None)
    if moved:
        s.fail(f"picture {moved}: the options draw outside of the safe borders, or the game behind them moves")
    screen = more[first + round(1.9 * 30)]  # "Widescreen" on
    s.compare("options", screen)
    s.save("options", screen)
    s.say(f"the options, drawn by the game: {back - first} pictures of them, and {count + 1 - other} of the game after it, in {took:.1f} s")


@step("options-saved")
def options_saved(s):
    """The settings really written, with a controller in the hand: a script's run in a developer build writes nothing, and so takes no time there.
    The game once stood still for good after that (MainLoopFramework::exchangeXfb_triple())."""
    result, _, took = s.run(0, "hand=1", until="file-select+5", script=OPTIONS)
    s.fail(options_log(result, ["[options] drawn"]))
    after = result.points["file-select"] + 5 - result.pictures[-1][1]
    if after > 0.5:
        s.fail(f"no picture in the last {after:.1f} s")
    s.say(f"the options closed and saved, and the game goes on: {len(result.pictures)} pictures, in {took:.1f} s")


@step("options-pause", developer=True)
def options_pause(s):
    """The row in the pause menu, and that the game's questions look as always after the options have used their window."""
    pause = LEAVE.splitlines()[:2]
    lines = [line.partition(" ")[::2] for line in LEAVE.splitlines()[2:]]
    start = "title+0.5 press X Y\nlist1+0.2 release X Y\nlist1+0.4 tap R\nlist1+0.7 tap A\n" + "\n".join(pause) + "\n"

    def last(script, until):
        result, images, _ = s.run(1, until=until, script=script, pack="stage")
        return result, images[max(n for n in images if isinstance(n, int))]

    # The pointer goes down from the middle to the row
    down = "visit1+4 stick right 0 -1\nvisit1+254f stick right 0 0\n"
    pressed, there = last(start + down + "visit1+5 tap A\nvisit1+7 tap DOWN\nvisit1+8 tap B\n", "visit1+13")
    _, plain = last(start + down, "visit1+8")
    if [line for line in pressed.log if line in ("[options] open", "[options] closed")] != ["[options] open", "[options] closed"]:
        s.fail("the row in the pause menu doesn't open the options")
    if there != plain:
        s.fail("after the options, the pause menu isn't what it was")
    # And with the D-pad: down to the row, which is the lowest, and up from it again
    jumps = "visit1+4 tap UP\nvisit1+4.5 tap UP\nvisit1+5 tap DOWN\n"
    for more, opens in (("", 1), ("visit1+5.5 tap UP\n", 0)):
        jumped, _ = last(start + jumps + more + "visit1+6 tap A\n", "visit1+7.5")
        if jumped.log.count("[options] open") != opens:
            s.fail(f"the D-pad: {'the row in the pause menu is not reached' if opens else 'it does not leave the row'}")
    s.save("options-pause", there)
    if any("crash" in line for line in pressed.log):
        s.fail("a crash")

    # Later by three seconds, for Back and B before it; then the game asks about saving, and whether to leave
    def later(when):
        return f"visit1+{int(when[7:-1]) + 180}f" if when.endswith("f") else f"visit1+{float(when[7:]) + 3:g}"
    questions = "".join(f"{later(when)} {what}\n" for when, what in lines)
    used = "visit1+4 tap BACK\nvisit1+5 tap DOWN\nvisit1+6 tap B\n"
    for name, until in (("whether to save", 7.8), ("whether to leave", 16.8)):
        _, without = last(start + questions, f"visit1+{until + 3:g}")
        _, after = last(start + used + questions, f"visit1+{until + 3.4:g}")  # the time in which they went away isn't the script's
        if without == plain:
            s.fail(f"the game doesn't ask {name}")
        if after != without:
            s.fail(f"after the options, the game's question {name} looks different")
        s.save("options-pause-" + name.replace(" ", "-"), after)
    s.say("the options from the pause menu and back, and the game's two questions after them")


@step("options-question", developer=True)
def options_question(s):
    """Back while the game's question whether to leave is there, or on its way out: nothing of it is in the picture behind the options."""
    start = "title+0.5 press X Y\nlist1+0.2 release X Y\nlist1+0.4 tap R\nlist1+0.7 tap A\n"
    asked = start + "\n".join(LEAVE.splitlines()[:-1]) + "\n"  # up at 16.8, and not answered

    def opened(script, at):
        result, images, _ = s.run(1, until=f"visit1+{at + 1.7:g}", script=script + f"visit1+{at:g} tap BACK\n", pack="stage")
        if sum(line.startswith("[options] drawn") for line in result.log) != 1:
            s.fail(f"at {at:g} s the options don't open, or not in the game's look")
        return images[max(n for n in images if isinstance(n, int))]

    plain = opened(start + "\n".join(LEAVE.splitlines()[:2]) + "\n", 4)  # over the pause menu alone
    for at in (16.8, 17.02, 17.1, 17.2, 17.3):  # Back counts when it is let go, a tenth of a second later. B at 17
        image = opened(asked + ("visit1+17 tap B\n" if at > 17 else ""), at)
        if image != plain:
            s.fail(f"Back at {at:g} s: something of the question is behind the options")
            s.save(f"options-question-{at:g}", image)
    s.say("the options over the game's question, and at four moments of its fading")


@step("menu-stick")
def menu_stick(s):
    """In the file select the left stick moves the pointer exactly as the right one does."""
    moved = {side: s.run(1, script=SCRIPT + f"file-select+0.6 stick {side} -0.5 0.4\nfile-select+0.9 stick {side} 0 0\n")[1]
             for side in ("left", "right")}
    still = s.start()[1]
    other = sum(image != still.get(number) for number, image in moved["left"].items())
    s.say(f"either stick moves the pointer in the file select: {len(moved['left'])} pictures, {other} not as without")
    s.save("menu-stick", moved["left"][max(moved["left"])])
    if moved["left"] != moved["right"]:
        s.fail("the left stick doesn't do in the file select what the right one does")
    if not other:
        s.fail("the left stick does nothing in the file select")


@step("fps")
def fps_counter(s):
    """The FPS counter: 30 in its corner, nothing else of any picture changes, and the game goes on as without it."""
    plain, before, _ = s.start()
    counted, after, _ = s.run(1, "fps=1")
    left, top, right, bottom = 52, 40, 89, 70  # src/port/fps.cpp: 29 x 22 pixels of digits and 4 around them

    def corner(image):
        width, _, data = image
        return [["#" if sum(data[(y * width + x) * 3:(y * width + x) * 3 + 3]) > 700 else "." for x in range(left, right)] for y in range(top, bottom)]

    if len(plain.pictures) != len(counted.pictures) or any(a[0] != b[0] or abs(a[1] - b[1]) > 0.002 for a, b in zip(plain.pictures, counted.pictures)):
        s.fail("the game's pictures come at other times")
    outside = 0
    for number in before.keys() & after.keys():
        width, height, one = before[number]
        two = after[number][2]
        for y in range(0, height, 1):
            a, b = y * width * 3, (y + 1) * width * 3
            if top <= y < bottom:
                outside += one[a:a + left * 3] != two[a:a + left * 3] or one[a + right * 3:b] != two[a + right * 3:b]
            else:
                outside += one[a:b] != two[a:b]
    last = corner(after[max(after)])
    s.say("the counter in the last picture:\n" + "\n".join("".join(row) for row in last[4:26:3]))
    if outside:
        s.fail(f"{outside} rows of pixels beside the counter differ")
    three, zero = ([row[4 + place * 17:16 + place * 17] for row in last[4:26]] for place in range(2))
    lit = [[rows[y][x] == "#" for y, x in ((1, 6), (5, 1), (5, 10), (10, 6), (16, 1), (16, 10), (20, 6))] for rows in (three, zero)]
    if lit != [[True, False, True, True, False, True, True], [True, True, True, False, True, True, True]]:
        s.fail("it isn't 30")


@step("silent")
def silent(s):
    """Without sound data."""
    first, some, _ = s.run(20, pack="stage")
    second, same, _ = s.run(20, "threads=1", pack="stage")
    s.say(f"without sound data: {len(first.pictures)} pictures, {first.voices[0] if first.voices else 'no'} voices")
    if (some, first.log, first.pictures, first.sound) != (same, second.log, second.pictures, second.sound):
        s.fail("two runs without sound data aren't the same")
    if first.voices and first.voices[0]:
        s.fail("there are voices without sound data")


@step("stage", developer=True)
def the_stage(s):
    """A stage: how it looks, and a second run."""
    stage, images, took, in_air = s.stage()
    count = len(stage.pictures)
    s.say(f"a stage {stage.points['EggStarGalaxy'] - stage.points['title']:.1f} s after the title; {count} pictures in {took:.1f} s")
    s.compare("stage", images[in_air])
    s.problems += late(stage.log)
    effects = [line for line in stage.log if "effects: scene loaded:" in line]
    s.say(effects[-1] if effects else "no effects")
    if not effects or " 0 unpacked" in effects[-1] or any("in the pool have emitters" in line for line in stage.log):
        s.fail("the stage has no effects, or their pool is too small for them")
    if any("GXPeek" in line for line in stage.log):
        s.fail("something still wants to read the picture with GXPeekZ or GXPeekARGB")
    again, others, _ = s.run(20, "threads=1", f"compare={in_air}", until="stage+3", script=STAGE)
    both = [[r.log, r.sound, r.points, [p[:5] for p in r.pictures]] for r in (stage, again)]
    if both[0] != both[1] or len(others) < 5 or any(images[n] != others[n] for n in others):
        s.fail("the second run in the stage went another way")
    s.say(f"picture {in_air} drawn with tests/nv2a/picture.h: {again.compare}")
    if not again.compare or int(again.compare.split()[0]) > 100 or " 0 of 5 pixel counts" not in again.compare:
        s.fail("painter.cpp and picture.h don't agree about the stage")
    s.save("stage", images[in_air])


@step("state", developer=True)
def state_hash(s):
    """The state hash of the stage, however the run goes, and tools/owner/measure.py's numbers."""
    stage = s.stage()[0]
    steps = len(statehash.read(stage.states, "the first run")[-1][1])
    slow, difference = s.state("cpu=24")
    most = max(p[2] for p in slow.pictures)
    s.say(f"the state hash: {steps} steps in the stage; with a slow processor up to {most} steps in a picture; {difference or 'the same'}")
    if difference or steps < 100 or most < 4:
        s.fail("the state hash of a slow run isn't the same, or the run wasn't slow")
    flare = flare_blinks(stage.details.decode("ascii")) or flare_blinks(slow.details.decode("ascii"))
    s.say(f"the flare of the stage's bright object: {flare or 'on, and never off, with two and with four steps in a picture'}")
    if flare:
        s.fail("the flare: " + flare)
    _, difference = s.state("dirt=0")
    if difference:
        s.fail(f"the state hash has something in it that nothing wrote: {difference}")
    _, difference = s.state("poke=MarioActor::movement(),100,12,1")  # the last bit of mPosition.x
    s.say(f"one bit changed in Mario's place: scene, step, parts {difference}")
    if not isinstance(difference, tuple) or difference[0] != 2 or {p for p, n in difference[2].items() if n == difference[1]} != {"player", "places"}:
        s.fail("a changed bit wasn't found where it was made")
    thrown, _ = s.state("poke=LiveActor::movement(),3000,48,1241513984")  # somebody's mVelocity.x, to millions
    if not any(line.startswith("[bind]") and "velocity 2097152.0" in line for line in thrown.log):
        s.fail("nobody said who has a velocity of millions: is checkVelocity in this build?")
    for heaps, room in (("heaps=1", "a console's"), ("heaps=2", "more")):
        measured, difference = s.state(heaps)
        told = {}  # by the program itself, at the end of the file select
        for line in measured.log:
            words = dict(word.split("=", 1) for word in line.split() if "=" in word)
            if line.startswith("[mem] id=scene.") and words.get("scene") == "FileSelect":
                told[words["id"]] = int(words["used"])
        seen = {name: n["used"] for scene, name, n in measured.heaps if scene == "FileSelect" and name in told}
        s.say(f"tools/owner/measure.py's numbers with {room} memory: {seen}; {len(measured.stages)} stages in the tables")
        asked = sum(size for scene, name, how, size, _, _ in measured.callers if (scene, name, how) == ("FileSelect", "scene.napa", "asked"))
        s.say(f"  {asked} of them with the function that asked for it; {measured.tables} tables in memory at most, written to: {measured.wrote or 'none'}")
        if measured.wrote or measured.tables < 20:
            s.fail("columns of a table can share their bytes, so nobody may write to one")
        if not 0.9 * told.get("scene.napa", 0) < asked <= told.get("scene.napa", 0):
            s.fail("who asked for the memory in scene.napa isn't known for enough of it")
        if difference or len(told) != 3 or seen != told or measured.stages.get("EggStarGalaxy") != 4:
            s.fail(f"they should be {told}, with the same game: {difference or 'it is'}")
        most = {name: max(n["peak"] for _, other, n in measured.heaps if other == name) for name in {name for _, name, _ in measured.heaps}}
        if heaps == "heaps=1":
            # The player's two heaps get 5 MB each at the start, and other threads ask for memory while they are made
            making, _ = s.state(heaps, "making=1")
            asked = {word: sum(scene == word for scene, _, _ in making.heaps) for word in ("making", "changing")}
            wrong = {name: (n["peak"], most.get(name)) for _, name, n in making.heaps if n["peak"] > most.get(name, 0)}
            broken = [line for line in making.log if line.startswith("[census]")]
            s.say(f"  asked more often while a heap was being made or changed, {asked}: {wrong or 'no heap was fuller'}")
            if wrong or broken or min(asked.values()) < 50:
                s.fail(f"a heap that isn't finished, or is being changed, is read as if it weren't: {wrong}, {broken}")
        else:
            # tools/owner/check_heap.py's runs: play.cpp and the census look at the same functions of the heaps
            filled, _ = s.state(heaps, "fresh=42c80000")
            if filled.heaps != measured.heaps:
                other = next((pair for pair in zip(measured.heaps, filled.heaps) if pair[0] != pair[1]), "their number")
                s.fail(f"with a word in all new memory the heaps have other numbers: {other}")


@step("colors", developer=True)
def beside_gx(s):
    """tools/owner/colors.py, with a planet that has a material for each way in which GX's numbers don't fit in 0 to 255 (tests/fixtures/gen, `Tev`)."""
    count = 2
    result, _, _ = s.run(0, f"judge={count},20", pack="colors", until="stage+1", script=play.stage_line("EggStarGalaxy"))
    found = {m.name.removeprefix("TestPlanet, material "): m for m in (colors.Material(line, count) for line in result.materials)}
    worth = {name: ("brighter" if m.brighter > 0 else "darker", *(key for key, _ in colors.CUTS if getattr(m, key))) for name, m in found.items() if m.worth}
    s.say(f"{result.judged['draws']} draws beside GX's result, {len(found)} materials; with a difference: {worth}")
    s.say(f"  the others are {max(m.most for m in found.values() if m.judged and not m.worth)} of 255 off at most")
    # What stays different, and why: docs/renderer.md, "What isn't exact"
    if worth != {"Beyond_v": ("darker", "big"), "Stage_v": ("brighter", "stage")}:
        s.fail("these aren't the planted ones")
    if not {"Plain_v", "Added_v", "Above_v", "Below_v"} <= set(found) or result.judged["draws"] < 40:
        s.fail("not everything that was drawn was compared")
    if {"Between_v", "Past_v"} & set(found):
        s.fail("what the Wii's alpha test leaves out was drawn")


@step("beside", developer=True)
def scene_heaps(s):
    """scene.napa and scene.gddr, each much too small in turn: the other takes the rest, the game is the same, and nothing stays behind."""
    whole, _ = s.state("heaps=1")
    for name, other in (("scene.napa", "scene.gddr"), ("scene.gddr", "scene.napa")):
        needs = next(n["peak"] for scene, heap, n in whole.heaps if (scene, heap) == ("now", name))  # the stage, which runs until the end
        less = f"less={name}:{needs // 2}"
        small, difference = s.state("heaps=1", less)
        said = [line for line in small.log if line.startswith(f"[mem] {name} is full")]
        peaks = [next(n["peak"] for scene, heap, n in run.heaps if (scene, heap) == ("now", other)) for run in (whole, small)]
        s.say(f"with {needs // 2} bytes of the {needs} that the stage puts into {name}, {other} takes {peaks[1] - peaks[0]} more; {difference or 'the same game'}")
        if difference or not said or peaks[1] - peaks[0] < needs // 3:
            s.fail(f"{other} should have taken the rest, with the same game: {difference}, {said}")
        result, _, _ = s.run(0, "heaps=1", less, until="visit5+0.2", script=FROM_THE_LIST, pack="stage")
        free = dict(match.groups() for line in result.log if (match := re.match(r"\[stages\] (\d+) free: (.*)", line)))
        if len(free) != 5 or free["3"] != free["5"] or free["2"] != free["4"]:
            s.fail(f"with a small {name}, a stage doesn't find the same memory every time: {free}")


@step("sampled", developer=True)
def sampled_stage(s):
    """The profiler in the stage, and the counts of play.py --costs."""
    sampled, difference = s.state("prof=0 60", "cpu=24", "costs=0.5")
    profile = prof.Profile(sampled.profile)
    symbols = sym.Map((s.suite.options.build / "default.map").read_text(encoding="utf-8", errors="replace"))
    names = {prof.function_of(symbols, sample)[0] for sample in profile.samples if sample[1] == prof.GAME}
    s.say(f"the profiler in the stage: {len(profile.samples)} samples, {len(names)} functions in the game's own thread")
    if difference:
        s.fail(f"the profiler changed the game: {difference}")
    if len(names) < 50:
        s.fail(f"the profiler found only {len(names)} functions")
    s.problems += sym.check_build(profile.build, symbols)
    nowhere = sorted({hex(s[3]) for s in profile.samples if "not in the map" in prof.function_of(symbols, s)[0]})
    if nowhere:
        s.fail(f"the profiler has samples from where the map has nothing: {', '.join(nowhere[:8])}")
    jumps = sum(prof.function_of(symbols, sample)[0] == prof.JUMP for sample in profile.samples)
    s.say(f"  {jumps} samples in the linker's jumps to the kernel, {(symbols.jumps[1] - symbols.jumps[0]) // 6} of them, which the map doesn't name")
    if jumps > len(profile.samples) / 100 or (symbols.jumps[1] - symbols.jumps[0]) % 6:
        s.fail("that is more than such jumps can take, or something else is behind the last function")
    pictures, steps = sampled.counted or (0, 0)
    counted = {symbols.find(at)[1] for at, *_ in sampled.costs if symbols.find(at)}
    s.say(f"  in the last {pictures} pictures {sum(cost[1] for cost in sampled.costs):,} instructions of {len(counted)} functions")
    if not 10 <= pictures <= steps or len(counted) < 500 or "PSMTXConcat" not in counted or max(sampled.under.values(), default=0) < 0.5:
        s.fail("--costs counts too little")


@step("visits", developer=True)
def visits(s):
    """The list of stages: ten visits from one to the next."""
    result, _, took = s.run(0, until=f"visit{VISITS}+0.2", script=FROM_THE_LIST, pack="stage")
    lines = [line for line in result.log if line.startswith("[stages] ")]
    free, ends = {}, []
    for line in lines:
        if match := re.match(r"\[stages\] (\d+) free: (.*)", line):
            free.setdefault(int(match[1]), []).append(match[2])
        elif match := re.match(r"\[stages\] (\d+) (\w+:\d) over: (\w+), ", line):
            ends.append((match[2], match[3]))
    wanted = [("AstroGalaxy:1" if n % 2 == 0 else "EggStarGalaxy:1", "title" if n == 5 else "miss") for n in range(1, VISITS)]
    if ends != wanted:
        s.fail(f"the visits from the list of stages ended otherwise: {ends}")
    # The first comes from the title. After that each of the two stages finds what it found before
    for first in (3, 2):
        found = {str(free.get(n)) for n in range(first, VISITS + 1, 2)}
        if len(found) != 1 or found == {"None"}:
            s.fail(f"a stage from the list doesn't find the same memory every time: {found}")
    s.say(f"{VISITS} visits from the list of stages, one with the end of the lives, in {took:.1f} s")


@step("debug")
def debug_mode(s):
    """debugmode.txt beside the program, from the prep page: the list of stages opens in every build, and starts one. Without the file X and Y do nothing."""
    script = "title+0.5 press X Y\ntitle+1 release X Y\n"
    plain, _, took = s.run(0, "hand=1", until="title+4", script=script, pack="stage")
    if "title-end" in plain.points or any(line.startswith("[stages]") for line in plain.log):
        s.fail("without Debug mode the title answers to X and Y")
    result, images, more = s.run(2, "hand=1", "debug=file", until="visit1+1", script=script + "title+2 tap A\n", pack="stage")
    if not any("debugmode.txt is there" in line for line in result.log) or "list1" not in result.points:
        s.fail(f"with debugmode.txt there is no list of stages: {result.points}")
    shown = [n for n, at, *_ in result.pictures if n in images and result.points["title"] < at < result.points["list1"]]
    s.save("debug", images[shown[-1]])
    s.say(f"debugmode.txt turns Debug mode on, the list opens and starts a stage, and without the file there is none, in {took + more:.1f} s")


@step("music", developer=True)
def list_with_a_controller(s):
    """The list of stages without a script, and what is heard while it is open."""
    result, _, took = s.run(0, "hand=1", "debug=1", until="list3+0.5",
                          script="title+0.5 press X Y\nlist1+0.2 release X Y\nlist1+3 tap R\nlist1+3.3 tap A\n" + LEAVE +
                          "list2+1 tap B\nlist2+9 press X Y\n")
    log = "\n".join(result.log)
    for words in ("EggStarGalaxy:1 over: title", "[save] left out", "[stages] the list is closed"):
        if words not in log:
            s.fail(f"with a controller, the log doesn't say \"{words}\"")
    # The title's music goes on while the list holds the game
    start = result.points["list1"] + 0.3
    parts = [loudest(result.sound, start + i / 4, start + (i + 1) / 4) for i in range(10)]
    if min(parts) < 500:
        s.fail(f"the music stops while the list is open: {parts}")
    s.say(f"with a controller: through the pause menu back to the list, no save written, in {took:.1f} s; the music meanwhile {min(parts)} to {max(parts)}")


def actors(details):
    """state.txt: of every actor its name, its flags, and where it is."""
    lines = [line.split() for line in details.decode().splitlines()]
    return [(bytes.fromhex(line[3].rstrip("-")).decode("cp932"), line[4], struct.unpack(">3f", bytes.fromhex("".join(line[8:11])))) for line in lines]


@step("skip", developer=True)
def skip(s):
    """A galaxy's first camera and flight aren't skipped: with Start held in both, everything is as without, and there is no hint."""
    watched, _, took = s.run(0, "heaps=1", until="stage+13.2", script=WATCH)
    held, images, more = s.run(6, "heaps=1", until="stage+13.2", script=HELD)
    told = [line for run in (watched, held) for line in run.log if line.startswith("[skip] ")]
    if told:
        s.fail(f"something was skipped: {told}")
    if hints := [n for n, image in images.items() if glyph_at(image)]:
        s.fail(f"the hint is in pictures {hints}")
    a, b = actors(watched.details), actors(held.details)
    if not a or a != b:
        s.fail(f"with Start held, other actors are there, or elsewhere: {set(a) ^ set(b)}")
    s.say(f"a galaxy's first camera and flight, watched and with Start held: {len(a)} actors are the same, and there is no hint, in {took + more:.1f} s")


# Scenes that the game plays itself: the stage, how long to look at it, what the script does besides, and what the button does in each scene. The
# stages are in tests/fixtures/gen/lists/scenes.txt, the prologue in planet.txt and the way back with a star in observatory.txt
SCENES = {
    # A long scene with a table; one that an actor starts; "that was all of them"; a star that comes out. Only the first is skipped
    "scenes": ("a long scene, and short ones after it", "HoneyBeeKingdomGalaxy:1", 24, "", ["fast, with a table", "not skipped", "not skipped", "not skipped"]),
    # A long scene with a table that waits until somebody has said three pages
    "scenes-talk": ("a scene with a talk in it", "HoneyBeeKingdomGalaxy:2", 20, "", ["fast, with a table"]),
    # The book, with two pages, and the letter are one scene, and Mario's arrival is the next, a short one
    "scenes-prologue": ("the prologue", "PeachCastleGardenGalaxy:1", 28, "", ["fast", "not skipped"]),
    # The flight to the observatory, and the window with the numbers, which holds the scene's time until A. Then the game saves,
    # and the button does nothing
    "scenes-return": ("the way back with a star", "HeavensDoorGalaxy:2", 28, "stage+2 star\n", ["fast, with a table", "not skipped"]),
}


def skipped_scenes(s, name, stage, seconds, script, ways):
    """Long scenes that the game plays itself, skipped: they run fast to their end, and each step is the same as at their usual speed."""
    images, started = {}, time.monotonic()
    usual, fast = scenes.both(s.suite.exe, s.suite.options.build, s.suite.pack("stage"), stage, seconds,
                              script + scenes.held(range(1, len(ways) + 1)),
                              lambda number, *image: images.__setitem__(number, image), 2)
    if usual.failed or fast.failed:
        raise RuntimeError(f"{name}: the game stopped: " + "\n".join((usual.failed or fast.failed).splitlines()[:30]))
    wrong, steps = scenes.differences(usual, fast)
    s.problems += [f"{name}: skipped, it is otherwise than at the usual speed: {line}" for line in wrong]
    found = scenes.scenes_of(fast)
    if [one.how for one in found] != ways or any(one.end.startswith("is over, after ") == (one.how == "not skipped") for one in found) or steps < seconds * 59:
        s.fail(f"{name}: {steps} steps, and these scenes: {[(one.how, one.end) for one in found]}")
    # "Hold Start to skip", at the bottom right, comes with that press. While Start is held its words turn gold from the left. They are too
    # faint in the first fifth of a second
    start = fast.points["demo1"] + scenes.HOLD
    fills = []
    for number, at, *_ in fast.pictures:
        if number in images and start + 0.25 < at < start + 0.95:
            rows = [images[number][2][y * 640 * 3:(y + 1) * 640 * 3] for y in range(390, 425)]
            gold = [x for line in rows for x in range(220, 600) if line[x * 3] > 230 and 190 < line[x * 3 + 1] < 225 and line[x * 3 + 2] < 90]
            fills.append(max(gold, default=0))
    if len(fills) < 3 or not fills[-1] or fills[0] >= fills[-1] or fills != sorted(fills):
        s.fail(f"{name}: the hint isn't there or doesn't fill: gold up to {fills}")
    # Nothing of a scene is seen while it runs fast: black, and the words in their gold
    black = [n for n, (_, _, data) in images.items() if n > 300 and not any(data[:640 * 3 * 370]) and max(data[640 * 3 * 370:]) > 200]
    if not black:
        s.fail(f"{name}: no black picture with the hint")
    else:
        s.save("scenes-" + stage.replace(":", "-"), images[black[0]])
    # And in the short ones there is no hint, though Start is held
    for number, one in enumerate(found, 1):
        held = fast.points[f"demo{number}"] + scenes.HOLD if f"demo{number}" in fast.points else 0
        if one.how == "not skipped" and any(n in images and held + 0.25 < at < held + 0.95 and glyph_at(images[n]) for n, at, *_ in fast.pictures):
            s.fail(f"{name}: the hint is in scene {number}, which isn't skipped")
    s.say(f"{name}, skipped: {', '.join(one.end.removeprefix('is over, after ') or one.how for one in found)}; all {steps} steps are the same as at the usual speed; "
          f"{len(black)} black pictures; {time.monotonic() - started:.1f} s")


for key, scene in SCENES.items():
    step(key, developer=True)(functools.partial(skipped_scenes, name=scene[0], stage=scene[1], seconds=scene[2], script=scene[3], ways=scene[4]))


@step("talks", developer=True)
def talks(s):
    """Somebody talks to Mario: the button does nothing there, and nothing tells of it."""
    script = play.stage_line("HoneyBeeKingdomGalaxy:3") + "stage+2 press A\nstage+2.3 release A\n" + scenes.held((1,))
    result, images, took = s.run(3, until="stage+7", script=script, pack="stage")
    if [line for line in result.log if line.startswith("[skip] ")] or "demo1" not in result.points or "demo-end1" in result.points:
        s.fail(f"a talk ends on the button, or never began: {result.points}")
    if told := [n for n, image in images.items() if glyph_at(image)]:
        s.fail(f"a talk has the hint in pictures {told}")
    s.say(f"a talk stays open with Start held, and has no hint, in {took:.1f} s")


def glyph_at(image):
    """Is the hint there, no longer faint? The light edge of its Start button is always in the same place (src/port/options/skin.cpp)."""
    edge = image[2][(394 * 640 + 338) * 3:(394 * 640 + 358) * 3]
    return min(edge) > 230 and max(edge) - min(edge) < 4


@step("save", developer=True)
def owners_save(s):
    """Somebody who has a save uses the list: nothing on E: may change."""
    with tempfile.TemporaryDirectory(prefix="gxb-drive-") as folder:
        def drive():
            return {path.name: path.read_bytes() for path in Path(folder).iterdir()}
        # The save comes from the game itself, on its way out of the stage, because this run's list doesn't switch the saves off. So it is
        # also the proof that a save written there gets noticed. It closes the list and stays in the title until the list of shaders is saved too,
        # 300 pictures after the last change of scene (src/port/shaders.cpp): the second run would do that otherwise
        stay = THE_WHOLE_WAY[:THE_WHOLE_WAY.index("list2+9 ")]
        first, _, took = s.run(0, "hand=1", "debug=1", f"drive={folder}", "unguarded=1", until="list2+14", script=stay, pack="stage")
        before = drive()
        if not any(name.startswith("saves") and any(data) for name, data in before.items()) or any("[save] left out" in line for line in first.log):
            s.fail("without the guard the game writes no save, so the test of the guard says nothing")
        second, _, more = s.run(0, "hand=1", "debug=1", f"drive={folder}", until="quit", script=THE_WHOLE_WAY, pack="stage")
        after = drive()
        log = "\n".join(second.log)
        if "[save] found: no save" in log or "[save] found: " not in log:
            s.fail("the save of the run before isn't found")
        for words in ("EggStarGalaxy:1 over: title", "[save] left out"):
            if words not in log:
                s.fail(f"with a save on E:, the log doesn't say \"{words}\"")
        for place in ("list1", "visit1", "list2", "quit"):
            if place not in second.points:
                s.fail(f"with a save on E:, the run doesn't get to {place}")
        if "list3" in second.points:
            s.fail("X and Y open the list of stages in the file select, not only at the title")
        changed = sorted(name for name in before.keys() | after.keys() if before.get(name) != after.get(name))
        if changed:
            s.fail(f"after stages from the list, these files on E: are others than before: {changed}")
        s.say(f"a save on E:, a stage from the list, the title and the way out: {len(after)} files on E:, {len(changed)} changed, in {took + more:.1f} s")


@step("held", developer=True)
def list_held(s):
    """Somebody opens the list and goes away. It still takes buttons after that."""
    result, _, took = s.run(0, "hand=1", "debug=1", "watch=1", until="visit1+0.2", pack="stage",
                          script="title+0.5 press X Y\nlist1+0.2 release X Y\nlist1+300 tap R\nlist1+301 tap A\n")
    if "visit1" not in result.points or result.points["visit1"] < 300:
        s.fail("after five minutes with the list open, no stage starts")
    s.say(f"the list open for five minutes, and the watchdog content, in {took:.1f} s")


@step("rounds", developer=True)
def rounds(s):
    """Going back and forth between two stages."""
    result, _, took = s.run(0, until="stage+40", script=BACK_AND_FORTH, pack="stage")
    changes = [dict(part.split("=", 1) for part in line.split() if "=" in part) for line in result.log if line.startswith("[mem] change=")]
    kept = {place: [int(c["kept"]) for c in changes if c["scene"] == place] for place in ("AstroGalaxy", "EggStarGalaxy")}
    files = [[int(n) for n in re.findall(r"\d+", line)] for line in result.log if line.startswith("[files] ")]
    asked = [n[0] for n in files]
    loaded = [tuple(n[2:]) for n in files[-2 * ROUNDS + 1:]]  # after each scene has started; the first ones are the title's
    s.say(f"back and forth: {len(kept['AstroGalaxy'])} times out of the observatory, {len(kept['EggStarGalaxy'])} out of the galaxy, in {took:.1f} s; "
          f"{sorted(set(sum(kept.values(), [])))} bytes stay; at most {max(asked, default=0)} files asked for in a scene")
    s.problems += sorted(set(late(result.log)))
    if len(kept["AstroGalaxy"]) < ROUNDS or len(kept["EggStarGalaxy"]) < ROUNDS - 1:
        s.fail(f"only {len(changes)} changes of the scene")
    # Between the two it can be a few bytes: one of them has layers, and what is read of those for a moment leaves another gap in a heap that stays
    if any(len(set(bytes_kept)) != 1 for bytes_kept in kept.values()) or abs(kept["AstroGalaxy"][0] - kept["EggStarGalaxy"][0]) > 32:
        s.fail(f"a round leaves something behind, or takes something: {kept}")
    if len(set(loaded)) != 2 or loaded[2:] != loaded[:-2]:
        s.fail(f"the files and archives that are loaded aren't the same in every round: {loaded}")


@step("way", developer=True)
def to_a_galaxy(s):
    """From a dome through its galaxies and the list of stars to one of them, by the port's own player."""
    result, _, took = s.run(0, "heaps=1", "held=0", "patience=40", until="EggStarGalaxy+4", script=WAY, pack="dome")
    menus = [int(m[1]) for line in result.log for m in [re.match(r"\[roam\] step \d+: menu (\d+)", line)] if m]
    # The heaps that outlive the scenes have been made as small as what is in them (HeapMemoryWatcher::adjustStationedHeaps)
    late_ones = [f"{heap} has nothing left after the start, and was asked for {size} bytes in {times} times by {functions}"
                 for heap, size, times, functions in result.late if heap in ("stationed.napa", "stationed.gddr")]
    s.say(f"from a dome to a galaxy: {result.points['EggStarGalaxy'] - result.points['AstroDome']:.1f} s, by the menus {' '.join(map(str, menus))}, "
          f"in {took:.1f} s; {len(late_ones) or 'nobody'} asked a full heap for more")
    s.problems += late_ones
    if not {6, 16} <= set(menus):  # StarPointerMode_ScenarioSelectScene and _SphereSelectorOnReaction
        s.fail("the way to the galaxy was another one, not through the galaxies and the list of stars")
    if not any(heap.endswith("/inner") for heap, *_ in result.late):  # each scene change asks one
        s.fail("nothing was noted of what is asked for after the start, so this finds nothing either")
    # His files go where Mario's were, while the scene is made. The thread that makes it once waited for them in an empty loop, for good here
    other, _, took = s.run(0, "heaps=1", "held=0", "patience=20", until="EggStarGalaxy+2", script="title luigi\n" + play.stage_line("EggStarGalaxy:1"), pack="stage")
    his = [line for line in other.log if "/ObjectData/Luigi.arc" in line]
    s.say(f"the same galaxy with Luigi, in {took:.1f} s: {his[0] if his else 'his files were not loaded'}")
    if not his:
        s.fail("Luigi's files were not loaded")


@step("roam", developer=True)
def finds_faults(s):
    """tools/owner/roam.py finds what went wrong on purpose (src/port/roam.cpp, a script's line `fault`), and can repeat it."""
    faults = {"crash": (["fault crash"], 1, "crash: a null pointer, 12 bytes behind it, in gxb_roam_fault"), "hang": (["fault hang"], 1, "stands still: nothing new for too long"),
              "leak": (["fault leak", "fault speed"], 3, "scene.napa gets fuller and fuller")}
    started = time.monotonic()
    for name, (lines, at, words) in faults.items():
        out = s.suite.temp / f"roam-{name}"
        command = [sys.executable, ROOT / "tools" / "owner" / "roam.py", "--pack", s.suite.pack("stage"), "--build", s.suite.options.build, "--out", out, "EggStarGalaxy:1", "--seconds", "41",
                   "--still", "14", *(f"--line=stage+{at if fault == 'fault speed' else 2} {fault}" for fault in lines)]
        for more in ([], ["--repeat", "EggStarGalaxy-1-1", "--last", "0.5"]) if name == "crash" else ([],):
            ran = subprocess.run([*command, *more], capture_output=True, encoding="utf-8")
            if ran.returncode != (0 if more else 1):
                s.fail(f"{name}: roam.py {' '.join(more)} returned {ran.returncode}: {ran.stdout[-500:]}{ran.stderr[-1000:]}")
        text = (out / "overview.txt").read_text(encoding="utf-8")
        if words not in text or name == "leak" and "[bind]" not in text:
            s.fail(f"a {name} on purpose isn't in the overview:\n{text}")
        if name != "leak" and "1 ended early" not in text or name == "leak" and "0 ended early" not in text:
            s.fail(f"a {name} on purpose ended the run, or didn't:\n{text}")
        if "EggStarGalaxy" in (out / "for-others.txt").read_text(encoding="utf-8"):
            s.fail(f"{name}: a stage's name is in the overview for others")
        if name == "crash" and not list((out / "EggStarGalaxy-1-1" / "pictures").glob("*.png")):
            s.fail("the repeated run left no pictures")
    s.say(f"a crash, a hang, a leak and a speed on purpose: each found by roam.py, the crash repeated, in {time.monotonic() - started:.1f} s")


@step("crowd", developer=True)
def a_crowd(s):
    """From the stage on to one with a crowd, with the work of undrawn steps left out and without."""
    crowd = {}
    for work, first in (("left out", ""), ("done", "0 whole\n")):  # the work that no picture shows
        for name, every, seconds, more in (("quick", 3, 3, ()), ("slow", 0, 6, ("cpu=24",))):
            crowd[work, name] = s.run(every, *more, until=f"HeavensDoorGalaxy+{seconds}", script=first + CROWD)
    for name in ("quick", "slow"):
        (lean, seen, _), (whole, others, _) = crowd["left out", name], crowd["done", name]
        a, b = (statehash.read(r.states, "") for r in (lean, whole))
        steps, difference = min(len(a[-1][1]), len(b[-1][1])), statehash.compare(a, b)
        s.say(f"a stage with a crowd, {name}, {steps} steps with undrawn work left out and with all of it: {len(lean.pictures)} and "
              f"{len(whole.pictures)} pictures; {difference or 'the same state'}")
        if difference or steps < 100 or seen != others:
            s.fail("work that a step leaves out is missed" if difference or seen != others else "too few steps with a crowd")
        flare = flare_stays_behind(lean.details.decode("ascii"))
        if flare:
            s.fail("the flare after a scene change: " + flare)
    if len(crowd["left out", "slow"][0].pictures) <= len(crowd["done", "slow"][0].pictures):
        s.fail("undrawn steps leave nothing out")


@step("menus", developer=True)
def menu_ways(s):
    """From the title to the first stage by D-pad, by left stick and by right stick alone (I04)."""
    text, wrong = menus.run(s.suite.exe, s.suite.options.build, s.suite.pack("stage"))
    s.say(text.rstrip("\n"))
    s.problems += wrong


@step("camera", developer=True)
def right_stick(s):
    """The same thumb with the right stick as the camera and as the pointer (I05)."""
    def ends(script):
        run, _, took = s.run(0, until="stage+13.5", script=script, pack="stage")
        found = actors(run.details)
        mario, target = (next((at for name, _, at in found if name == who), None) for who in ("マリオアクター", "GCaptureTarget"))
        if not mario or not target:
            raise RuntimeError(f"Mario or the pull star isn't there: {found}")
        bits = [at[2] for name, _, at in found if name == "グループスターピース"]
        return math.dist(mario, target), sum(z < 0 for z in bits), sum(z > 0 for z in bits), took
    far, near_bits, far_bits, took = ends(CAMERA)
    if far > 300 or (near_bits, far_bits) != (0, 3):
        s.fail(f"with the stick as the camera, Mario is {far:.0f} from the pull star, and {near_bits} near and {far_bits} far star bits are left, not 0 and 3")
    was, near_left, far_left, more = ends(POINTER)
    if was < 1000 or (near_left, far_left) != (3, 3):
        s.fail(f"with the stick as the pointer, Mario is {was:.0f} from the pull star, and {near_left} near and {far_left} far star bits are left, not 3 and 3")
    alone, near_kept, far_kept, last = ends(GRAB)
    if alone < 1000 or (near_kept, far_kept) != (0, 3):
        s.fail(f"with the stick as the pointer and star bits grabbed by themselves, Mario is {alone:.0f} from the pull star, and {near_kept} near and "
               f"{far_kept} far star bits are left, not 0 and 3")
    s.say(f"the right stick as the camera: round to a pull star and held by it, {far:.0f} away, near star bits collected; as the pointer {was:.0f} away "
          f"and none, or the near ones with auto-grab; in {took + more + last:.1f} s")


@step("pull", developer=True)
def pull_star(s):
    """A pull star with the right trigger and the left stick (issues 1 and 3)."""
    far = []
    for script in (AWAY, AND_BACK):
        run, _, took = s.run(0, until="stage+18", script=script, pack="stage")
        found = actors(run.details)
        mario, target = (next(at for name, _, at in found if name == who) for who in ("マリオアクター", "GCaptureTarget"))
        far.append(math.dist(mario, target))
    if far[0] < 300 or far[1] > 100:
        s.fail(f"Mario is {far[0]:.0f} from the pull star that the left stick aimed away from, and {far[1]:.0f} from the one that it came back to")
    s.say(f"a pull star by the right trigger: {far[1]:.0f} away with the pointer on it, and {far[0]:.0f} after the left stick moved it off")


@step("door", developer=True)
def through_a_door(s):
    """From the observatory to a dome by the doors' wipe, and nothing but black while either of them loads (issue 4)."""
    took = 0
    for frames in (200, 201):  # one of the two asks in the first step after a picture and the other in the second
        script = play.stage_line("AstroGalaxy") + f"stage+1 door\nstage+{frames}f stage AstroDome 1\n"
        run, images, seconds = s.run(1, until="AstroDome+0.5", script=script, pack="dome")
        took += seconds
        light = {number: sum(data[::97]) / len(data[::97]) for number, (_, _, data) in images.items()}
        stage, there = run.points["stage"], run.points["AstroDome"]
        seen = [(p[1], light[p[0]]) for p in run.pictures if p[0] in light]
        load = [at for time, at in seen if stage - 1.3 < time < stage]
        if not any("MapGalaxyB" in line for line in run.log) or len(load) < 30 or max(load) > 1:
            s.fail(f"while the observatory loads, {sum(at > 1 for at in load)} of {len(load)} pictures aren't black: its map is drawn then, and not to be seen")
        still = [at for time, at in seen if stage + frames / 60 + 0.1 < time < stage + frames / 60 + 1]
        if len(still) < 20 or min(still) < 40:
            s.fail(f"door at step {frames}: {sum(at < 40 for at in still)} of {len(still)} pictures are black where the wipe closes over a still one")
    s.say(f"the observatory loads in black, and the wipe at a door closes over the still picture, asked for in either step of one, in {took:.1f} s")


@step("shot", developer=True)
def shots(s):
    """Pictures of the screen, as files on E:. The ninth takes the first one's place, and a later run goes on counting."""
    def files(folder):
        found = {}
        for path in Path(folder).glob("files*shot_*.bmp"):
            data = path.read_bytes()
            kind, size, number, at, _, width, height, _, bits = struct.unpack_from("<2s4I2i2H", data)
            if (kind, size, at, width, height, bits) != (b"BM", len(data), 54, 640, -480, 32):
                s.fail(f"{path.name} isn't the .bmp it should be")
            found[path.name[-10:]] = number, bytes(b for i in range(54, len(data), 4) for b in (data[i + 2], data[i + 1], data[i]))
        return found
    normal = s.stage()[0]
    with tempfile.TemporaryDirectory(prefix="gxb-drive-") as folder:
        script = STAGE + "".join(f"stage+{0.5 + i * 0.25} tap BACK WHITE\n" for i in range(9))
        first, images, took = s.run(1, f"drive={folder}", until="stage+3", script=script)
        nine = files(folder)
        second, more, again = s.run(1, f"drive={folder}", script=SCRIPT + "file-select+1 tap BACK WHITE\n")
        ten = files(folder)
    if {name: number for name, (number, _) in nine.items()} != {f"shot_{i}.bmp": i if i > 1 else 9 for i in range(1, 9)}:
        s.fail(f"nine shots left {sorted((name, number) for name, (number, _) in nine.items())}")
    if ten.get("shot_2.bmp", (0,))[0] != 10 or any(ten.get(name) != shot for name, shot in nine.items() if name != "shot_2.bmp"):
        s.fail("the next run's shot isn't number 10 in the place of the oldest")
    seen = {bytes(image[2]) for image in images.values()}
    strange = [name for name, (_, pixels) in nine.items() if pixels not in seen]
    if "shot_2.bmp" in ten and ten["shot_2.bmp"][1] not in {bytes(image[2]) for image in more.values()}:
        strange.append("the next run's")
    if strange:
        s.fail(f"shots that are no picture of the game: {strange}")
    difference = statehash.compare(statehash.read(normal.states, "without shots"), statehash.read(first.states, "with shots"))
    if isinstance(difference, tuple) and set(difference[2]) == {"pad"}:
        difference = None  # only what the pad says: the two buttons themselves
    if difference or "[options] open" in first.log:
        s.fail(f"a shot does something in the game: {difference or 'it opens the options'}")
    words = [line for line in first.log + second.log if "color table" in line]
    for part in ("video: color table NOT straight", "[shot] color table straight"):
        if not any(part in line for line in words):
            s.fail(f"the log doesn't say \"{part}\"")
    s.say(f"Back + White: ten shots, the same as the pictures seen but for {len(strange)}; {difference or 'the same state'}, in {took + again:.1f} s")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=ROOT / "build-xbox", help="where default.xbe and default.map are")
    parser.add_argument("--only", metavar="STEP", nargs="+", choices=STEPS, help="only these: " + " ".join(STEPS))
    parser.add_argument("--part", metavar="K/N", default="1/1", help="only every Nth step from the Kth on. The parts 1/N to N/N together run each step once")
    parser.add_argument("--jobs", metavar="N", type=int, default=2, help="so many steps at once, 2 without it. Each of them already uses several threads")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--update", action="store_true")
    parser.add_argument("--sanitize", action="store_true")
    options = parser.parse_args()
    developer = play.check_build(options.build)
    names = [name for name in STEPS if not options.only or name in options.only]
    part, parts = map(int, options.part.split("/"))
    if not 1 <= part <= parts:
        parser.error("--part takes 1/3, 2/3 or 3/3, for example")
    names = names[part - 1::parts]
    without = [] if developer else [name for name in names if STEPS[name][1]]
    if without and options.only:
        sys.exit(f"only a developer build has {' '.join(without)}: GXB_DEVELOPER=1 python3 tools/build.py")
    with tempfile.TemporaryDirectory(prefix="gxb-console-") as folder:
        suite = Suite(options, Path(folder))
        suite.exe = play.program(folder, options.sanitize)
        suite.developer = developer
        failed = go(suite, [name for name in names if name not in without], max(options.jobs, 1))
    if without:
        print(f"NOT RUN: {' '.join(without)}. Only a developer build can start a stage: GXB_DEVELOPER=1 python3 tools/build.py")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
