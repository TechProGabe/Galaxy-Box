#!/usr/bin/env python3
"""Runs the game with your own pack on a made-up console on this computer, and writes down how much memory each heap needs and how it ended.

  measure.py --pack FOLDER --out DIR title            from power-on to the title
  measure.py --pack FOLDER --out DIR fileselect       to the file select
  measure.py --pack FOLDER --out DIR EggStarGalaxy:2  into a stage, scenario 2 (without a number 1), and ten seconds of it
  measure.py ... title fileselect AstroGalaxy         several, each in a run of its own. --jobs N at the same time
  measure.py ... stages                               scenario 1 of every stage that the disc's tables have
  measure.py ... EggStarGalaxy:all                    every scenario of a stage. all: every one of every stage
  measure.py ... --no-more-room                       never the second run with more room, see below
  measure.py ... --build DIR                          the program of another branch: the folder with its default.xbe and default.map

DIR/overview.txt has a line for each, the runs that ended in the same way put together, and the fullest heaps and pools of all; numbers.csv
has every number. DIR/<target>/ has report.txt, boot.log (what the console's log would have) and last.png, the last
picture that the game drew. If the game's memory was too small, there is a second run with much more room than a console has, so that one
sees what it would need: its files are in DIR/<target>/more-room/, and the report says which numbers are from there.

After a stop (Ctrl-C), the same command goes on where it was: a target that DIR has a result of, by the same program, pack and limits, isn't
run again. --again runs it all the same.

callers.txt says who the objects in each heap belong to, by the functions that asked for them.

report.txt and callers.txt have names, sizes, counts and the program's own messages. The pictures and boot.log are of your game: DIR can't be
inside this repository. The pack is only read.

It needs clang++ and a developer build: GXB_DEVELOPER=1 python3 tools/build.py. docs/testing.md, "The game's memory with the real files",
says what the numbers mean, and what they can't show. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import csv
import functools
import hashlib
import json
import os
import re
import signal
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import play  # noqa: E402

HEAPS = ("stationed.napa", "stationed.gddr", "scene.napa", "scene.files", "scene.gddr", "audio.heap", "system.game_heap")
PLACES = {"logo": "the logo", "file-select-loads": "the loading of the file select", "title": "the title", "title-end": "the title's end",
          "file-select": "the file select", "FileSelect": "the file select's scene"}
OUT_OF_MEMORY = re.compile(r"OUT OF MEMORY, (?P<what>.+?), FOR (?P<whom>.*?), ASKED (?P<asked>\d+) BYTES, (?P<room>.*), SCENE (?P<scene>\S+)")
# What stands in the stack between somebody who wants memory and the message. The first other name is who asked
PLUMBING = re.compile(r"gxb_fatal|gxb_mem_|out_of_memory|gxbHeap|snprintf|JUTWarning|HeapMemoryWatcher::memoryError|^JKR\w*Heap::|operator new|OSPanic")
FORMAT = 1  # of result.json. Higher when a result means something else than before, so that old ones aren't used
HANGS = ("nothing new for too long", "every thread waits", "this computer's time is up", "it takes too long")


class Target:
    def __init__(self, text):
        self.text = text
        self.folder = text.replace(":", "-")
        if text == "title":
            self.until, self.script = "title+2", ""
        elif text == "fileselect":
            self.until, self.script = "file-select+2", play.TO_FILE_SELECT
        else:
            self.until, self.script = "stage+10", play.stage_line(text)
        self.script += play.SKIP_CHECK


def functions(stack):
    """The names in a stack, without places in them."""
    rows = [re.sub(r"^[0-9a-f]{8} ", "", row.strip()) for row in stack]
    return [re.sub(r"\+[0-9a-f]+$", "", row).lstrip("_") for row in rows if row]


class Ending:
    """How a run ended. kind: plays, memory, hang, no stage, crash."""
    def __init__(self, result):
        self.words, self.near = "", ""
        if not result.failed:
            self.kind = "plays"
            return
        first, *stack = re.sub(r"^[\d.]+ s: ", "", result.failed).splitlines()
        self.words = first
        full = OUT_OF_MEMORY.match(first)
        if full:
            self.kind = "memory"
            who = next((name for name in functions(stack) if not PLUMBING.search(name)), "?")
            asking = [m[1] for m in (re.match(r"\[load\] (\S+) needs \d+ bytes, its heap has", line) for line in result.log[-3:]) if m]
            who = f"for {asking[-1]}" if asking else f"by {who}"
            self.words = f"out of memory: {full['what']}, asked {int(full['asked']):,} bytes, {full['room']}, {who}"
        elif first.startswith(HANGS):
            self.kind = "hang"
            self.words = f"stands still: {first}"
        elif first.startswith("there is no stage"):
            self.kind = "no stage"
        elif first.startswith("boot: "):
            self.kind = "not started"  # the words on the screen before the game
            self.words = "the start stopped: " + " ".join([first[6:], *stack])
        else:
            self.kind = "crash"
            self.near = f" (at {result.near[0]})" if result.near else ""
            # The running thread is the first one
            end = next((i for i, row in enumerate(stack[1:], 1) if row.startswith("  thread ")), len(stack))
            names = [name for name in functions(row for row in stack[:end] if not row.startswith("  thread ")) if not PLUMBING.search(name)]
            place = ", in " + ", called by ".join(names[:3]) if names else ""
            null = re.match(r"no memory at 0000([0-9a-f]{4}),", first)
            itself = stack and "gxb_fatal" in stack[0]
            self.words = (f"the program stopped itself: {first}" if itself else f"crash: a null pointer, {int(null[1], 16)} bytes behind it" if null
                          else f"crash: {first}") + place


def got_to(result):
    """The last place, and if the run ended early, the last thing that was loaded: between two places there are hundreds."""
    name = max(result.points, key=lambda n: (result.points[n], n != "stage"), default="")
    where = f"{PLACES.get(name, name)} at {result.points[name]:.1f} s" if name else "no place yet"
    loaded = [line.split()[1].rstrip(":") for line in result.log if re.match(r"\[load\] \S+: ", line)]
    return where + (f" (last loaded: {loaded[-1]})" if result.failed and loaded else "")


def scenes(result):
    """[(scene, {heap: numbers})]. The heaps are told of twice when a stage ends; the first time has all of them."""
    found = []
    for scene, heap, numbers in result.heaps:
        if not found or found[-1][0] != scene or heap in found[-1][1]:
            found.append((scene, {}))
        found[-1][1][heap] = numbers
    seen = []
    for scene, heaps in found:
        if seen and seen[-1][0] == scene and scene != "now":
            continue
        seen.append((scene, heaps))
    return seen


def heap_table(result, more):
    lines = []
    names = {"-": "from power-on to the end of the logo", "now": "from then to the end of the run"}
    for scene, heaps in scenes(result):
        lines += ["", f"{names.get(scene, scene)}:",
                  f"  {'heap':<17}{'has':>12}{'peak':>12}{'left':>12}  {'files':>12}{'objects':>12}  {'in use now':>12}{'biggest free':>14}  blocks taken"]
        for heap in sorted(heaps, key=lambda h: HEAPS.index(h) if h in HEAPS else 99):
            n = heaps[heap]
            left = n["has"] - n["peak"]
            piece = "-" if more else f"{n['piece']:,}"
            lines.append(f"  {heap:<17}{n['has']:>12,}{n['peak']:>12,}{left:>12,}  {n['peak_files']:>12,}{n['peak'] - n['peak_files']:>12,}  "
                         f"{n['used']:>12,}{piece:>14}  {n['blocks']:,}" + ("  TOO SMALL" if left < 0 else ""))
        sound = heaps.get("audio.heap")
        if sound and sound["free"] < 4096 < sound["size"] - sound["used"]:
            lines.append("  audio.heap: the sound system put all that was left of it into a heap of its own when it started, so the program's own [mem] lines say that "
                         f"it is full. The numbers here look inside: {sound['size'] - sound['used']:,} bytes are free.")
        pools = [(name, n) for where, name, n in result.pools if where == scene]
        if pools:
            lines += ["", f"  {'places for':<17}{'has':>12}{'peak':>12}  the fullest one, if there are several"]
        for name, n in pools:
            lines.append(f"  {name:<17}{n['size']:>12,}{n['peak']:>12,}" + (f"  {n['full_peak']:,} of {n['full_size']:,}, one of {n['count']:,}" if n["count"] > 1 else ""))
    return lines


def last_block(log):
    """The program's own last report of its memory: the heaps' lines."""
    rows = [i for i, line in enumerate(log) if "[mem] id=free" in line]
    if not rows:
        return []
    start = rows[-1]
    while start and "[mem] id=" in log[start - 1]:
        start -= 1
    return [line for line in log[start:rows[-1] + 1] if re.search(r"id=(stationed|scene|audio|free)", line)]


CALLERS = {"made": "by what the scene was making", "asked": "by the function that asked for the memory",
           "running": "by every function that was running then, so a block counts many times"}


def callers_table(result):
    """Who the objects belong to. The stationed heaps after the start, the others at the end of each scene and of the run."""
    tables = {}
    for scene, heap, how, size, blocks, name in result.callers:
        if heap.startswith("stationed.") == (scene == "-"):
            tables.setdefault((scene, heap, how), []).append((size, blocks, name))
    lines = ["What is in the heaps, without files, in bytes. The names are those of the program's functions. Where the linker found several with the same",
             "code it kept one, and what the compiler put into its caller has the caller's name."]
    order = sorted(tables, key=lambda t: (t[0] != "-", t[0] == "now", t[0], HEAPS.index(t[1]) if t[1] in HEAPS else 99, list(CALLERS).index(t[2])))
    for scene, heap, how in order:
        rows = tables[scene, heap, how]
        where = {"-": "after the start", "now": "at the end of the run"}.get(scene, f"at the end of {scene}")
        lines += ["", f"== {heap}, {where}, {CALLERS[how]} ==", f"{'bytes':>12}{'blocks':>9}  function"]
        lines += [f"{size:>12,}{blocks:>9,}  {name}" for size, blocks, name in rows]
    return lines


def details(result, ending, more):
    """The report of one run."""
    lines = [f"got to: {got_to(result)}", f"ended: {'it plays' if ending.kind == 'plays' else ending.words + ending.near}"]
    places = [line for line in result.log if line.startswith("[script] place ")]
    lines += [f"last place: {places[-1] if places else 'none'}",
              f"pictures: {len(result.pictures)}" + (f", the last one at {result.pictures[-1][1]:.1f} s" if result.pictures else "")]
    if result.voices:
        lines.append("voices: {} started, {} refused, {} stuck".format(*result.voices))
    lines += heap_table(result, more)
    if result.stacks:
        lines += ["", "stacks, the most that each thread used:",
                  *(f"  {used:9,} of {size:9,}  {name}" for name, used, size in sorted(result.stacks, key=lambda row: -row[1] / row[2]))]
    if ending.kind != "plays":
        lines += ["", "failed: " + result.failed]
        if ending.near:
            lines += ["", "files that the innermost functions have an address of, the nearest first:", *("  " + row for row in result.near)]
        for title, rows in (("the last [load] lines", [line for line in result.log if line.startswith("[load]")][-15:]),
                            ("the program's last [mem] report", last_block(result.log)), ("the last lines of the log", result.log[-10:])):
            lines += ["", title + ":", *("  " + row for row in rows or ["none"])]
    lines += ["", "notes of the painter: what the game asked of the graphics chip that this model can't do or doesn't know",
              *(f"  {times} times: {words}" for words, times in result.notes.items())]
    if not result.notes:
        lines.append("  none")
    return lines


class Runner:
    def __init__(self, options, exe):
        self.options, self.exe, self.stopped = options, exe, False
        with options.pack.open("rb") as file:
            root = file.read(0x38)[0x24:]  # a hash of all that is in the pack: docs/prep-tool.md
        self.key = {"format": FORMAT, "program": hashlib.sha256((options.build / "default.xbe").read_bytes()).hexdigest(), "pack": root.hex(),
                    "limits": [options.patience, options.minutes, *options.player]}

    def before(self, path):
        """What an earlier command left in a file of the same program, pack and limits, or None."""
        try:
            found = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return None
        return found["result"] if not self.options.again and isinstance(found, dict) and found.get("key") == self.key else None

    def keep(self, path, result):
        # Whole or not at all, wherever somebody stops this
        new = path.with_suffix(".new")
        new.write_text(json.dumps({"key": self.key, "result": result}), encoding="utf-8", newline="\n")
        os.replace(new, path)

    def stages(self):
        """The stages in the pack's tables. The game reads them right after the logo; with more room, so that a full heap can't get in the way."""
        path = self.options.out / "stages.json"
        there = self.before(path)
        if not there:
            result = self.once(Target("title"), self.options.out / "stages", True)[0]
            there = result.stages
            if not there:
                sys.exit(f"the list of stages can't be had: got to {got_to(result)}, {result.failed or 'and it has none'}")
            self.keep(path, there)
        return there

    def once(self, target, out, more):
        out.mkdir(parents=True, exist_ok=True)
        for folder in (out, out / "more-room"):  # of the time before
            for name in ("last.png", "last-not-plain.png", "boot.log", "callers.txt", "report.txt"):
                (folder / name).unlink(missing_ok=True)
        last, not_plain = None, None

        def image(number, width, height, data):
            nonlocal last, not_plain
            last = number, width, height, data
            if data != data[:3] * (width * height):
                not_plain = last

        # Ctrl-C ends the runs, often before the main thread knows. Then this thread must not begin the next one
        if self.stopped:
            raise KeyboardInterrupt
        started = time.monotonic()
        result = play.play(self.exe, self.options.build, self.options.pack, target.until, 1, target.script, image,
                           [f"heaps={2 if more else 1}", "held=0", f"patience={self.options.patience}", f"wall={self.options.minutes * 60}",
                            f"threads={max(1, 8 // self.options.jobs)}", *self.options.player])
        took = time.monotonic() - started
        if result.broken == -signal.SIGINT:
            self.stopped = True
            raise KeyboardInterrupt
        if last:
            (out / "last.png").write_bytes(play.png(*last[1:]))
        if not_plain and not_plain is not last:
            (out / "last-not-plain.png").write_bytes(play.png(*not_plain[1:]))
        (out / "callers.txt").write_text("\n".join(callers_table(result)) + "\n", encoding="utf-8", newline="\n")
        (out / "boot.log").write_text("\n".join(result.log + ([result.failed] if result.failed else [])) + "\n", encoding="utf-8", newline="\n")
        return result, Ending(result), took, not_plain[0] if not_plain and not_plain is not last else None

    def target(self, target):
        out = self.options.out / target.folder
        kept = self.before(out / "result.json")
        if kept:
            row = Row(**kept)
            # What ran out of memory before may still need its second run, and what had only that one its first
            if row.first == "more-room" if self.options.more_room else row.first != "more-room" and (row.first != "memory" or row.second or not self.options.second):
                row.kept = True
                return row
        (out / "result.json").unlink(missing_ok=True)
        lines, short, runs_done = [f"# {target.text}", ""], [], []
        runs = [True] if self.options.more_room else [False, True] if self.options.second else [False]
        for more in runs:
            result, ending, took, plain = self.once(target, out / "more-room" if more else out, more)
            title = "WITH MORE ROOM THAN A CONSOLE HAS. Only this computer can do that; it shows what would be needed" if more else "with the memory of a console"
            lines += [f"== {title} ==", f"({took:.0f} s on this computer)", *details(result, ending, more), ""]
            if plain:
                lines += [f"the last picture has a single color; last-not-plain.png is number {plain}", ""]
            runs_done.append((more, result, ending))
            short.append(("with more room: " if more else "") + f"got to {got_to(result)}, " + ("it plays" if ending.kind == "plays" else ending.words + ending.near)
                         + (f"; the game wrote to tables, whose columns can share bytes: {', '.join(result.wrote)}" if result.wrote else ""))
            missed = sorted({line for line in result.log if "ind_not_marked" in line})
            if missed:
                short.append("the converter missed textures that are read for offsets: " + "; ".join(missed))
            drawn = sorted({line for line in result.log if "ind_drawn" in line})
            if drawn:
                short.append("textures that the converter keeps for offsets only are drawn: " + "; ".join(drawn))
            if ending.kind != "memory":
                break
        (out / "report.txt").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
        row = Row.of(target.text, f"{target.text}: " + ". ".join(short), runs_done)
        if not any(result.broken for _, result, _ in runs_done):
            self.keep(out / "result.json", row.numbers())
        return row


class Row:
    """What the overview needs of a target. first: how the run with a console's memory ended, or "more-room" if there was none."""
    def __init__(self, target, line, first, second, same, heaps, pools):
        self.target, self.line, self.first, self.second, self.same, self.heaps, self.pools = target, line, first, second, same, heaps, pools
        self.plays = first == "plays"
        self.kept = False  # from an earlier command

    @classmethod
    def of(cls, target, line, runs):
        more, _, ending = runs[0]
        # Without the numbers: the same place asks for other sizes in another stage
        same = "it plays" if ending.kind == "plays" else re.sub(r"\b[\d,]+ bytes|\b[\d,]+ (free|in one piece)|\b[0-9a-f]{8}\b", "N", ending.words)
        heaps = [(more, scene, heap, n) for more, result, _ in runs for scene, heaps in scenes(result) for heap, n in heaps.items()]
        pools = [(more, *pool) for more, result, _ in runs for pool in result.pools]
        return cls(target, line, "more-room" if more else ending.kind, len(runs) > 1, same, heaps, pools)

    def numbers(self):
        return {name: getattr(self, name) for name in ("target", "line", "first", "second", "same", "heaps", "pools")}


def overview(rows):
    lines = [f"{sum(row.plays for row in rows)} of {len(rows)} play with the memory of a console", "", *(row.line for row in rows), "", "== how they ended =="]
    groups = {}
    for row in rows:
        groups.setdefault(row.same, []).append(row.target)
    for words, names in sorted(groups.items(), key=lambda g: -len(g[1])):
        lines.append(f"{len(names)} times: {words}\n  {' '.join(names)}")
    lines += ["", "== the fullest, of all runs ==", "(+ is a run with more room than a console has; has is still what a console has. A run that ended early may not have seen its peak)"]
    best = {}
    for row in rows:
        for more, scene, heap, n in row.heaps:
            best.setdefault((0, heap), []).append((n["peak"], n["has"], row.target, scene, more))
        for more, scene, name, n in row.pools:
            best.setdefault((1, name), []).append((n["peak"], n["size"], row.target, scene, more))
    for (_, name), found in sorted(best.items(), key=lambda b: (b[0][0], HEAPS.index(b[0][1]) if b[0][1] in HEAPS else 99, b[0][1])):
        # One line for a target: its worst
        worst = {}
        for one in found:
            worst[one[2]] = max(worst.get(one[2], one), one)
        lines.append(f"{name}:")
        for peak, has, target, scene, more in sorted(worst.values(), key=lambda one: (-one[0], one[2]))[:5]:
            where = "" if scene == "now" else ", before the end of the logo" if scene == "-" else f", in {scene}"
            lines.append(f"  {peak:>12,} of {has:>12,}{'+' if more else ' '} {target}{where}" + ("  TOO SMALL" if peak > has else ""))
    return lines


def numbers(rows, path):
    with path.open("w", encoding="utf-8", newline="") as file:
        out = csv.writer(file, lineterminator="\n")
        out.writerow(("target", "more_room", "scene", "kind", "name", "has", "peak", "peak_files", "used", "largest_free", "count"))
        for row in rows:
            for more, scene, heap, n in row.heaps:
                out.writerow((row.target, int(more), scene, "heap", heap, n["has"], n["peak"], n["peak_files"], n["used"], n["piece"], n["blocks"]))
            for more, scene, name, n in row.pools:
                out.writerow((row.target, int(more), scene, "pool", name, n["size"], n["peak"], "", "", "", n["count"]))


def spread(texts, stages):
    """stages, all and NAME:all as single targets. stages() asks the pack, which takes a run to the title."""
    out = []
    for text in texts:
        name, _, scenario = text.partition(":")
        if text not in ("stages", "all") and scenario != "all":
            out.append(text)
            continue
        there = {one: stars for one, stars in stages().items() if one != "FileSelect"}
        if scenario == "all" and name not in there:
            sys.exit(f"{text}: the pack's tables have no such stage. They have {' '.join(sorted(there))}")
        for one in [name] if scenario == "all" else sorted(there):
            out += [f"{one}:{n}" for n in range(1, 2 if text == "stages" else max(there[one], 1) + 1)]
    return list(dict.fromkeys(out))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("targets", nargs="+", metavar="target", help="title, fileselect, a stage's name with or without :scenario or :all, stages, all")
    parser.add_argument("--pack", type=Path, required=True, help="GALAXY.GXP, or the folder with it")
    parser.add_argument("--out", type=Path, required=True, help="a folder outside of the repository; made if it isn't there")
    parser.add_argument("--build", type=Path, default=play.ROOT / "build-xbox", help="where default.xbe and default.map are")
    parser.add_argument("--jobs", type=int, default=1, metavar="N", help="runs at the same time")
    rooms = parser.add_mutually_exclusive_group()
    rooms.add_argument("--more-room", action="store_true", help="only the run with more room")
    rooms.add_argument("--no-more-room", dest="second", action="store_false", help="only the run with a console's memory. Otherwise what runs out of memory runs again with more")
    parser.add_argument("--again", action="store_true", help="run what there is a result of, too")
    parser.add_argument("--patience", type=int, default=90, metavar="SECONDS", help="of the console's time without a new place, and then it counts as standing still")
    parser.add_argument("--minutes", type=int, default=30, help="of this computer's time, the most for one run")
    parser.add_argument("--player", action="append", default=[], help=argparse.SUPPRESS)  # an option of tests/console/play.cpp, for tests
    options = parser.parse_args()
    options.out = play.outside(options.out)
    if options.pack.is_dir():
        options.pack = options.pack / "GALAXY.GXP"
    if not options.pack.exists():
        sys.exit(f"there's no pack at {options.pack}")
    if not play.check_build(options.build):
        sys.exit("this needs a developer build: GXB_DEVELOPER=1 python3 tools/build.py")
    options.jobs = max(1, options.jobs)
    for text in options.targets:
        if text not in ("title", "fileselect", "stages", "all"):
            play.stage_line(text.removesuffix(":all"))  # ends if it can't be one
    options.out.mkdir(parents=True, exist_ok=True)
    rows = {}
    with tempfile.TemporaryDirectory(prefix="gxb-measure-") as folder, ThreadPoolExecutor(options.jobs) as pool:
        runner = Runner(options, play.program(folder))
        targets = [Target(text) for text in spread(options.targets, functools.cache(runner.stages))]
        if len(targets) > 1:
            print(f"{len(targets)} targets", flush=True)

        def add(name, row):
            rows[name] = row
            print(row.line + (" [from before]" if row.kept else ""), flush=True)
            # Again after each, so that a stop in the middle leaves what is known
            done = [rows[t.text] for t in targets if t.text in rows]
            (options.out / "overview.txt").write_text("\n".join(overview(done)) + "\n", encoding="utf-8", newline="\n")
            numbers(done, options.out / "numbers.csv")

        jobs = {pool.submit(runner.target, target): target.text for target in targets}
        try:
            for job in as_completed(jobs):
                add(jobs[job], job.result())
        except KeyboardInterrupt:
            runner.stopped = True
            pool.shutdown(wait=False, cancel_futures=True)
            sys.exit(f"stopped after {len(rows)} of {len(targets)}. The same command goes on from there")
    print(f"the reports are in {options.out}")
    return 0 if all(row.plays for row in rows.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
