#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Does what was in memory before change the game? For members of objects that no constructor sets.

    python3 tools/owner/check_heap.py --pack GALAXY.GXP --stage HeavensDoorGalaxy:1 --seconds 15 --out DIR [--from PeachCastleGardenGalaxy] [--find 3]

On a console a new object lies where the last scene had something, and finds plausible numbers there. This runs the game three times on the
made-up console: with every block that a heap gives out full of dd, of 0, and of 100.0. Correct code can't tell. If the states of the game
differ (tools/statehash.py), somebody read a member without a value. --find N looks for up to N of them, by halves: which block it is, who
asked for it, and which bytes of it. That takes about ten rounds of three runs for each. A difference may be harmless: the state has some
members in it that nobody looks at before they are set.

A run that stops is an answer too: a value that makes the game crash. Which one it was, how it ended and the last lines of its log come out,
and the other runs are still compared. As soon as a run ends, DIR/dd, DIR/0 or DIR/100.0 has its state.bin and boot.log. The same command
again takes finished runs from there. For the first step at which two of them differ: tools/statehash.py DIR/dd DIR/0.

It needs clang++ and a developer build. The pack is only read. With other work on the computer, --jobs 1 has one run at a time.
"""
import argparse
import hashlib
import json
import re
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools" / "owner")]
import check_stack  # noqa: E402
import play  # noqa: E402
import statehash  # noqa: E402

BASE = "dddddddd"
WORDS = {"00000000": "0", "42c80000": "100.0"}
AT_ONCE = 3


def blocks_of(run):
    return next(int(line.split()[1]) for line in reversed(run.log) if re.fullmatch(r"\[fresh] \d+ blocks", line))


def stopped(run):
    return "stopped: " + "\n   ".join(run.failed.splitlines()[:16])


def difference(base, run):
    """In words, or None"""
    if run.failed:
        return stopped(run)
    found = statehash.compare(statehash.read(base.states, "dd"), statehash.read(run.states, "the other"))
    if not found or isinstance(found, str):
        return found
    scene, step, parts = found
    name = statehash.read(base.states, "dd")[scene][0]
    return f"{name}, step {step}: " + ", ".join(f"{part} from step {first}" for part, first in parts.items())


def narrow(low, high, differs, pool):
    """The first part of [low, high) that is enough for a difference, by quarters; None if no single one is."""
    while high - low > 1:
        edges = sorted({low + (high - low) * i // (AT_ONCE + 1) for i in range(AT_ONCE + 2)})
        parts = list(zip(edges, edges[1:]))
        answers = list(pool.map(lambda part: differs(*part), parts[:AT_ONCE]))
        found = next((part for part, answer in zip(parts, answers) if answer), None)
        if not found:
            found = parts[-1]
            if len(parts) <= AT_ONCE or not differs(*found):
                return None
        low, high = found
    return low


def keep(folder, run, command):
    """What a run gave, for later. command.json comes last and only after a run to the end: it says that the rest is whole."""
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "command.json").unlink(missing_ok=True)
    (folder / "state.bin").write_bytes(run.states)
    (folder / "boot.log").write_text("\n".join([*run.log, *(["", stopped(run)] if run.failed else [])]) + "\n", encoding="utf-8", newline="\n")
    if not run.failed:
        (folder / "command.json").write_text(command, encoding="utf-8", newline="\n")


def kept(folder, command):
    """The run of the same command from before, or None"""
    try:
        if (folder / "command.json").read_text(encoding="utf-8") != command:
            return None
        run = play.Played()
        run.states, run.log = (folder / "state.bin").read_bytes(), (folder / "boot.log").read_text(encoding="utf-8").splitlines()
        return run
    except OSError:
        return None


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--pack", type=Path, required=True)
    parser.add_argument("--build", type=Path, default=ROOT / "build-xbox")
    parser.add_argument("--stage", required=True)
    parser.add_argument("--from", dest="first")
    parser.add_argument("--seconds", type=float, default=15)
    parser.add_argument("--taps", default="")
    parser.add_argument("--find", type=int, default=0, metavar="N")
    parser.add_argument("--cpu", type=int, default=2, metavar="NS", help="for an instruction. 24: a slow console, where only one step in four is drawn")
    parser.add_argument("--out", type=Path, required=True, metavar="DIR", help="for what the runs give; made if it isn't there")
    parser.add_argument("--jobs", type=int, default=AT_ONCE, metavar="N", help=f"so many runs at once, {AT_ONCE} without it")
    parser.add_argument("--room", action="store_true", help="more memory than a console has")
    options = parser.parse_args(argv)
    if not play.check_build(options.build):
        sys.exit("it has to be a developer build: GXB_START_GAME=1 GXB_DEVELOPER=1 python3 tools/build.py")
    until = f"{options.stage.partition(':')[0]}+{options.seconds:g}"
    known = []
    out = play.outside(options.out)
    script, pack = check_stack.script(options), options.pack.stat()
    build = hashlib.sha256((options.build / "default.xbe").read_bytes()).hexdigest()
    with tempfile.TemporaryDirectory(prefix="gxb-heap-") as folder, ThreadPoolExecutor(max(options.jobs, 1)) as pool:
        exe = play.program(Path(folder))

        def run(fresh):
            more = [f"fresh={fresh}", f"cpu={options.cpu}", *(["keep=" + ",".join(map(str, known))] if known else []), *(["heaps=2"] if options.room else [])]
            return play.play(exe, options.build, options.pack, until, 0, script, None, more)

        def first_run(name, fresh):
            command = json.dumps([fresh, until, script, options.cpu, options.room, build, str(options.pack.resolve()), pack.st_size, pack.st_mtime_ns])
            found = kept(out / name, command)
            if not found:
                found = run(fresh)
                keep(out / name, found, command)
            print(f"-- {name}: {stopped(found) if found.failed else 'to the end'}", flush=True)
            return found

        base, *others = pool.map(first_run, ("dd", *WORDS.values()), (BASE, *WORDS))
        if base.failed:
            good = [(words, other) for words, other in zip(WORDS.values(), others) if not other.failed]
            if len(good) == 2:
                print(f"{good[0][0]} and {good[1][0]}: {difference(good[0][1], good[1][1]) or 'the same'}")
            sys.exit("already with dd everywhere it stopped: nothing to compare the others with")
        count = blocks_of(base)
        print(f"{count} blocks. Compared with dd in all of them:")
        wrong = []
        for (word, words), other in zip(WORDS.items(), others):
            answer = "stopped, see above" if other.failed else difference(base, other)
            print(f"== {words}: {answer or 'the same'}", flush=True)
            if answer:
                wrong.append(word)
        for word in wrong[:1] if options.find else []:
            for _ in range(options.find):
                block = narrow(0, count, lambda low, high: difference(base, run(f"{word},{low},{high}")), pool)
                if block is None:
                    print("no single block more makes a difference")
                    break
                one = run(f"{word},{block},{block + 1}")
                about = next(line for line in one.log if line.startswith("[fresh] block"))
                size = int(re.search(r", (\d+) bytes", about)[1])
                at = narrow(0, size // 4, lambda low, high: difference(base, run(f"{word},{block},{block + 1},{low * 4},{high * 4}")), pool)
                print(f"-- {'some bytes together' if at is None else f'offset {at * 4:#x}'}: {difference(base, one)}\n   {about}", flush=True)
                known.append(block)
    return int(bool(wrong))


if __name__ == "__main__":
    sys.exit(main())
