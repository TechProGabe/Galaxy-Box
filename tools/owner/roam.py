#!/usr/bin/env python3
"""Lets the game play by itself with your own pack, on a made-up console on this computer, and writes down what went wrong.

  roam.py --pack FOLDER --out DIR                     the way a player goes: observatory, dome, galaxies, the list of stars, a galaxy, back
  roam.py --pack FOLDER --out DIR way EggStarGalaxy:2 that, and star 2 of a galaxy
  roam.py ... stages                                  star 1 of every stage. NAME:all: every star of a stage. all: every star of every stage
  roam.py ... --pieces 20 --seed 1 --jobs 3           20 pieces of each target, with the seeds 1 to 20, three at the same time
  roam.py ... --seconds 60                            how long each piece plays, in the console's time
  roam.py ... --build DIR                             the program of another branch: the folder with its default.xbe and default.map
  roam.py ... --luigi                                 with Luigi
  roam.py --pack FOLDER --out DIR --repeat way-7      that piece again, with pictures of the last seconds before its end (--last 10)

A piece begins in the title, goes to its stage and plays: it runs, jumps, spins, talks, takes pull stars, launch stars and doors, opens the
pause menu and the options, loses a life, gets a star, and quits. In a stage's pieces it comes back to that stage. The same seed with the
same program, pack and length gives the same run, to the step. So a piece is told by its name: the target and the seed. --no-warps: Mario
isn't set down at places by hand, and only goes where he gets to.

A crash, a stop with OUT OF MEMORY, a console that hangs or a stage that isn't there end a piece. What doesn't stop the game is
collected: a loss of free memory from one report to the next, a velocity that is no number or far too large, Mario without ground for long, a
picture that stays black or the same, and notes in the log that aren't in KNOWN below.

DIR/overview.txt has all of it, the pieces that ended in the same way together. DIR/for-others.txt says the same without names of
the disc's files and stages; read it before you send it. DIR/<piece>/ has script.txt (what repeats it), report.txt, boot.log and last.png. After a
stop (Ctrl-C) the same command goes on where it was; --again runs everything again. boot.log and the pictures are of your game: DIR can't
be inside this repository.

It needs clang++ and a developer build: GXB_DEVELOPER=1 python3 tools/build.py. docs/testing.md, "Roaming".
SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import functools
import hashlib
import json
import re
import signal
import sys
import tempfile
import time
import zlib
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import measure  # noqa: E402
import play  # noqa: E402

FORMAT = 1  # of result.json, as in measure.py
# Where a player's way begins, by seed: the observatory and its domes, at each point of the story that the port can start: those in
# SequenceUtil.cpp, requestChangeStageInGameWithSyncGameData()
STARTS = ("AstroGalaxy:1", "AstroDome:1", "AstroGalaxy:2", "AstroDome:2", "AstroDome:3", "AstroGalaxy:3", "AstroDome:4", "AstroGalaxy:5", "AstroDome:5", "AstroDome:6")
EVERY = 60          # pictures of the console: one is looked at in each second or two
SAME, BLACK = 15, 8  # seconds of the console's time
LOSS = 48 * 1024    # bytes over at least four reports in the same scene, none of them higher than the one before

NOTES = re.compile(r"\bind_|^gx: |^words: |^audio: |^\[load\] .* isn't in the pack|^\[load\] .*(damaged|needs)|^\[bind\]|left out|^\[late\]|^\[roam\] step \d+: (12 seconds|Mario's place)|"
                   r"can't be read|cut off|too many|no room", re.I)
# In every run, or measured and fine. Numbers are N
KNOWN = [re.compile(p) for p in (
    r"^\[bind\] the most steps so far", r"^words: N messages speak of the pad", r"^words: \S+ was asked for and is lent out", r"^gx: copy_filter: the copy filter is ignored",
    r"^\[late\]", r"^\[bind\] (its velocity when|in \S+, step)",  # these two belong to the line before
)]


class Piece:
    def __init__(self, target, seed, options):
        self.target, self.seed = target, seed
        self.name = f"{target.replace(':', '-')}-{seed}"
        way = target == "way"
        stage = STARTS[seed % len(STARTS)] if way else target
        words = (" warps" if options.warps else "") + ("" if way else " home")
        self.script = play.SKIP_CHECK + ("title luigi\n" if options.luigi else "") + play.stage_line(stage) + f"stage+1 roam {seed}{words}\n" + "".join(line + "\n" for line in options.line)


def pattern(line):
    """A line of the log without its numbers."""
    return re.sub(r"\b0x[0-9a-f]+\b|\b[0-9a-f]{8}\b|-?\b\d[\d.,]*\b", "N", line)


def losses(log):
    """Free memory that gets less and less within a scene: [(step, words)]."""
    found, before = [], None
    names = ("stationed.napa", "stationed.gddr", "game.napa", "game.gddr", "scene.napa", "scene.gddr")
    for line in log:
        if re.match(r"\[roam\] step \d+: (now in|back from)|\[mem\] change=", line):
            before = None  # another scene, with other memory
        m = re.match(r"\[roam\] step (\d+) in (\S+): .* free ([\d ]+)$", line)
        if not m:
            continue
        step, free = int(m[1]), list(map(int, m[3].split()))
        if not before or before[0] != m[2]:
            before = m[2], [[value] for value in free]
            continue
        for i, value in enumerate(free):
            row = before[1][i]
            if value > row[-1]:
                row.clear()
            row.append(value)
            falls = sum(a > b for a, b in zip(row, row[1:]))
            if falls >= 3 and row[0] - value >= LOSS:
                found.append((step, f"{names[i]} gets fuller and fuller: {row[0] - value:,} bytes in {len(row) - 1} reports"))
                row[:] = [value]
    return found


class Watch:
    """Looks at the pictures for one that stays."""
    def __init__(self, result):
        self.last, self.since, self.found, self.seen, self.result = None, 0, [], None, result

    def image(self, number, width, height, data):
        self.seen = width, height, data
        self.look(zlib.crc32(data), data == data[:3] * (width * height) and max(data[:3]) < 16, number)

    def look(self, sum_, black, number):
        if self.last and self.last[0] == sum_:
            self.last[2] = number
        else:
            self.close()
            self.last = [sum_, number, number, black]

    def close(self):
        if self.last and self.last[1] != self.last[2]:
            self.found.append(tuple(self.last[1:]))
        self.last = None

    def stays(self, pictures):
        self.close()
        at = {number: seconds for number, seconds, *_ in pictures}
        for first, last, black in self.found:
            long = at.get(last, 0) - at.get(first, 0)
            if long >= (BLACK if black else SAME):
                yield at[first], f"the picture stays {'black' if black else 'the same'} for {long:.0f} s"


def findings(result, watch):
    """What didn't stop the game: [(place, words, kind)]. kind is what the overview counts by."""
    found = [(f"step {step}", words, re.sub(r"[\d,]+", "N", words)) for step, words in losses(result.log)]
    found += [(f"{seconds:.0f} s", words, re.sub(r"\d+", "N", words)) for seconds, words in watch.stays(result.pictures)]
    step, seen = "", {}
    for line in result.log:
        m = re.match(r"\[roam\] (step \d+)", line)
        step = m[1] if m else step
        if not NOTES.search(line):
            continue
        kind = pattern(line)
        if any(known.search(kind) for known in KNOWN):
            continue
        if kind in seen:
            seen[kind][3] += 1
        else:
            seen[kind] = [step or "before it played", line, kind, 1]
    found += [(place, line + (f" ({times} times)" if times > 1 else ""), kind) for place, line, kind, times in seen.values()]
    # Direct ones: what a heap inside it takes is that heap's own business
    late = {}
    for heap, size, times, functions in result.late:
        if heap in ("stationed.napa", "stationed.gddr"):
            late[heap, functions] = size, times
    found += [("-", f"{heap} was asked for {size:,} bytes after the start, when it has no more than it holds: {functions}", f"{heap}, asked after the start: {functions}")
              for (heap, functions), (size, _) in late.items()]
    return [list(one) for one in found]


def way_of(log):
    """The stages and menus in the order of play."""
    menus = {6: "stars", 7: "pause", 8: "question", 9: "book", 11: "scene", 16: "galaxies", 17: "galaxies", 2: "saving"}
    out = []
    for line in log:
        m = re.match(r"\[roam\] step \d+: (?:now in (\S+)|menu (\d+)|a (miss)|(set down))", line)
        if m:
            word = m[1] or m[3] or (m[4] and "") or (m[2] and "(" + menus.get(int(m[2]), "menu " + m[2]) + ")")
        elif line == "[options] open":
            word = "(options)"
        else:
            continue
        if word and (not out or out[-1] != word):
            out.append(word)
    return out


class Runner(measure.Runner):
    def __init__(self, options, exe):
        options.player = ["roam", str(options.seconds), str(options.still), str(options.warps), str(options.luigi), *options.line]
        super().__init__(options, exe)
        self.key["format"] = [measure.FORMAT, FORMAT]
        options.player = []

    def run(self, piece, until, every, image, more=()):
        if self.stopped:
            raise KeyboardInterrupt
        o = self.options
        result = play.play(self.exe, o.build, o.pack, until, every, piece.script, image,
                           ["heaps=1", "held=0", "mute=1", f"patience={o.still}", f"wall={o.minutes * 60}", f"threads={max(1, 8 // o.jobs)}", *more])
        if result.broken == -signal.SIGINT:
            self.stopped = True
            raise KeyboardInterrupt
        return result

    def piece(self, piece):
        out = self.options.out / piece.name
        kept = self.before(out / "result.json")
        if kept:
            return {**kept, "kept": True}
        out.mkdir(parents=True, exist_ok=True)
        for name in ("result.json", "last.png", "boot.log", "report.txt"):
            (out / name).unlink(missing_ok=True)
        (out / "script.txt").write_text(piece.script, encoding="utf-8", newline="\n")
        watch = Watch(None)
        started = time.monotonic()
        result = self.run(piece, f"stage+{self.options.seconds + 1}", EVERY, watch.image)
        took = time.monotonic() - started
        ending = measure.Ending(result)
        if watch.seen:
            (out / "last.png").write_bytes(play.png(*watch.seen))
        found = findings(result, watch)
        steps = [int(m[1]) for m in (re.match(r"\[roam\] step (\d+)", line) for line in result.log) if m]
        row = {"name": piece.name, "target": piece.target, "seed": piece.seed, "ending": ending.kind, "words": ending.words + ending.near,
               "same": "" if ending.kind == "plays" else re.sub(r"\b[\d,]+ bytes|\b[\d,]+ (free|in one piece)|\b[0-9a-f]{8}\b", "N", ending.words),
               "step": steps[-1] if steps else 0, "seconds": result.end, "found": found, "way": way_of(result.log), "took": round(took)}
        lines = [f"# {piece.name}: {ending.words or 'it played to the end'}", "", f"seed {piece.seed}. The way: {' > '.join(row['way']) or 'none'}",
                 f"ended at {result.end:.1f} s of the console's time, after step {row['step']} of the playing. It took {took:.0f} s here", "",
                 "again, with pictures of the last seconds: the same command with --repeat " + piece.name, "", "found:",
                 *(f"  {place}: {words}" for place, words, _ in found or [("-", "nothing", "")]), ""]
        if ending.kind != "plays":
            lines += [result.failed, ""]
        asked = {}
        for heap, size, times, _ in result.late:
            before = asked.get(heap, (0, 0))
            asked[heap] = before[0] + size, before[1] + times
        lines += ["heaps, at the end:", *measure.heap_table(result, False), "", "asked in all of heaps that outlive the scenes, after the start:",
                  *(f"  {size:>9,} bytes in {times} times, {heap}" for heap, (size, times) in sorted(asked.items())),
                  "", "the last lines of the log:", *("  " + line for line in result.log[-25:])]
        (out / "report.txt").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
        (out / "boot.log").write_text("\n".join(result.log + ([result.failed] if result.failed else [])) + "\n", encoding="utf-8", newline="\n")
        if not result.broken:
            self.keep(out / "result.json", row)
        return row

    def again(self, piece):
        """The run of before, with pictures of its last seconds."""
        out = self.options.out / piece.name
        kept = self.before(out / "result.json")
        if not kept:
            sys.exit(f"{out} has no result of this program, pack and length. Run it first: the same command without --repeat, with --seed {piece.seed} --pieces 1 and the target {piece.target}")
        folder = out / "pictures"
        folder.mkdir(exist_ok=True)
        for old in folder.glob("*.png"):
            old.unlink()
        end = kept["seconds"]

        def image(number, width, height, data):
            (folder / f"{number if isinstance(number, str) else f'{number:06}'}.png").write_bytes(play.png(width, height, data))

        result = self.run(piece, f"stage+{self.options.seconds + 1}", self.options.every, image, [f"from={max(0.0, end - self.options.last):.3f}"])
        ending = measure.Ending(result)
        same = ending.kind == kept["ending"] and abs(result.end - end) < 0.001
        lines = [f"{seconds:9.3f} s  step {steps:6}  {number:06}.png" for number, seconds, steps, *_ in result.pictures if seconds >= end - self.options.last and number % self.options.every == 0]
        (folder / "times.txt").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
        print(f"{piece.name}: {ending.words or 'it played to the end'}, at {result.end:.3f} s. " + ("The same as before" if same else f"BEFORE IT WAS {kept['words'] or 'the end'} at {end:.3f} s"))
        print(f"{len(lines)} pictures of the last {self.options.last} s are in {folder}")
        return 0 if same else 1


def overview(rows, seconds):
    bad = [row for row in rows if row["ending"] != "plays"]
    minutes = sum(row["step"] for row in rows) / 3600
    lines = [f"{len(rows)} pieces of up to {seconds} s, {minutes:.0f} minutes of play in all. {len(bad)} ended early, {sum(bool(row['found']) for row in rows)} have something else to look at", ""]
    lines.append("== what ended a piece ==")
    groups = {}
    for row in bad:
        groups.setdefault(row["same"], []).append(row)
    for words, those in sorted(groups.items(), key=lambda g: -len(g[1])):
        first = min(those, key=lambda row: row["step"])
        lines += [f"{len(those)} times: {first['words']}", f"  soonest: --repeat {first['name']}, step {first['step']}. The way: {' > '.join(first['way'][-8:])}",
                  f"  in: {' '.join(row['name'] for row in those)}"]
    lines += ["none"] if not bad else []
    lines += ["", "== what didn't =="]
    groups = {}
    for row in rows:
        for place, words, kind in row["found"]:
            groups.setdefault(kind, []).append((row["name"], place, words))
    for kind, those in sorted(groups.items(), key=lambda g: (-len(g[1]), g[0])):
        lines += [f"{len(those)} times: {those[0][2]}", f"  in: {'; '.join(f'{name}, {place}' for name, place, _ in those[:6])}" + (f" and {len(those) - 6} more" if len(those) > 6 else "")]
    lines += ["none"] if not groups else []
    seen = {}
    for row in rows:
        for a, b in zip(row["way"], row["way"][1:]):
            seen[a, b] = seen.get((a, b), 0) + 1
    lines += ["", "== where it went ==", *(f"{n:5} times {a} > {b}" for (a, b), n in sorted(seen.items(), key=lambda s: (-s[1], s[0])))]
    lines += ["", "== all pieces ==", *(f"{row['name']}: {row['words'] or 'played to the end'}, {row['step']} steps" for row in rows)]
    return lines


def without_names(lines, stages):
    """The overview for others: stages have a number of their own, the disc's files and other names of it a short sum."""
    names = {name: f"stage-{hashlib.sha256(name.encode()).hexdigest()[:4]}" for name in {*stages, *(s.partition(":")[0] for s in STARTS)} if name not in ("AstroGalaxy", "AstroDome", "FileSelect")}
    names |= {"AstroGalaxy": "observatory", "AstroDome": "dome", "FileSelect": "files"}
    order = re.compile("|".join(map(re.escape, sorted(names, key=len, reverse=True))) or "$^")

    def short(m):
        return f"<{Path(m[0]).suffix[1:] or 'file'} {hashlib.sha256(m[0].lower().encode()).hexdigest()[:6]}>"
    out = []
    for line in lines:
        line = re.sub(r"(?<![\w>])/[\w./$-]*\w|\b[\w$-]+\.(?:arc|bdl|bmd|bti|brlyt|brlan|bck|btk|brk|btp|bva|thp|bcsv|ast|szs)\b", short, line)
        line = order.sub(lambda m: names[m[0]], line)
        out.append(re.sub(r"[^\x20-\x7e]+", "<name>", line))
    return out


def spread(texts, stages):
    return [one for text in texts for one in ([text] if text == "way" else measure.spread([text], stages))]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("targets", nargs="*", metavar="target", help="way, a stage's name with or without :star or :all, stages, all. Without any: way")
    parser.add_argument("--pack", type=Path, required=True, help="GALAXY.GXP, or the folder with it")
    parser.add_argument("--out", type=Path, required=True, help="a folder outside of the repository; made if it isn't there")
    parser.add_argument("--build", type=Path, default=play.ROOT / "build-xbox", help="where default.xbe and default.map are")
    parser.add_argument("--seed", type=int, default=1, help="of the first piece of each target")
    parser.add_argument("--pieces", type=int, default=1, metavar="N", help="of each target, with the seeds after the first")
    parser.add_argument("--seconds", type=int, default=60, metavar="S", help="of the console's time that a piece plays")
    parser.add_argument("--jobs", type=int, default=1, metavar="N", help="pieces at the same time")
    parser.add_argument("--no-warps", dest="warps", action="store_false", help="Mario isn't set down at places by hand")
    parser.add_argument("--luigi", action="store_true", help="with Luigi in place of Mario. His files go where Mario's were, in heaps that were made for Mario's")
    parser.add_argument("--again", action="store_true", help="run what there is a result of, too")
    parser.add_argument("--repeat", metavar="PIECE", help="only this piece again, with pictures of its end")
    parser.add_argument("--last", type=float, default=10, metavar="S", help="with --repeat: how many seconds of pictures")
    parser.add_argument("--every", type=int, default=10, metavar="N", help="with --repeat: one in N pictures")
    parser.add_argument("--minutes", type=int, default=30, help="of this computer's time, the most for one piece")
    parser.add_argument("--still", type=int, default=60, metavar="S", help="of the console's time without a word of the game, after which it hangs")
    parser.add_argument("--line", action="append", default=[], help=argparse.SUPPRESS)  # one more line of the script, for tests
    options = parser.parse_args()
    options.out = play.outside(options.out)
    options.patience = 60  # of the run that asks for the stages
    options.more_room = options.second = False
    if options.pack.is_dir():
        options.pack = options.pack / "GALAXY.GXP"
    if not options.pack.exists():
        sys.exit(f"there's no pack at {options.pack}")
    if not play.check_build(options.build):
        sys.exit("this needs a developer build: GXB_DEVELOPER=1 python3 tools/build.py")
    options.jobs = max(1, options.jobs)
    for text in options.targets:
        if text not in ("way", "stages", "all"):
            play.stage_line(text.removesuffix(":all"))  # ends if it can't be one
    options.out.mkdir(parents=True, exist_ok=True)
    rows = {}
    with tempfile.TemporaryDirectory(prefix="gxb-roam-") as folder, ThreadPoolExecutor(options.jobs) as pool:
        runner = Runner(options, play.program(folder))
        if options.repeat:
            target, _, seed = options.repeat.rpartition("-")
            if not seed.isdecimal() or not target:
                sys.exit(f"{options.repeat} is no piece's name")
            return runner.again(Piece(re.sub(r"-(\d)$", r":\1", target), int(seed), options))
        stages = functools.cache(runner.stages)
        seeds = range(options.seed, options.seed + options.pieces)
        # Seed by seed, so that a night that ends early has seen every target
        pieces = [Piece(target, seed, options) for seed in seeds for target in spread(options.targets or ["way"], stages)]
        print(f"{len(pieces)} pieces", flush=True)

        def add(name, row):
            rows[name] = row
            print(f"{len(rows)} of {len(pieces)}: {name}: {row['words'] or 'played to the end'}" + (f", {len(row['found'])} things to look at" if row["found"] else "") + (" [from before]" if row.get("kept") else ""), flush=True)
            lines = overview([rows[p.name] for p in pieces if p.name in rows], options.seconds)
            (options.out / "overview.txt").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
            there = {word.partition(":")[0] for row in rows.values() for word in [*row["way"], row["target"]] if not word.startswith("(")} - {"miss", "way"}
            (options.out / "for-others.txt").write_text("\n".join(without_names(lines, there)) + "\n", encoding="utf-8", newline="\n")

        jobs = {pool.submit(runner.piece, piece): piece.name for piece in pieces}
        try:
            for job in as_completed(jobs):
                add(jobs[job], job.result())
        except KeyboardInterrupt:
            runner.stopped = True
            pool.shutdown(wait=False, cancel_futures=True)
            sys.exit(f"stopped after {len(rows)} of {len(pieces)}. The same command goes on from there")
    print(f"the reports are in {options.out}")
    return 0 if all(row["ending"] == "plays" and not row["found"] for row in rows.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
