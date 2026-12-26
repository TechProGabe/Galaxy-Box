#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Does what was in memory before change the game? For members of objects that no constructor sets.

    python3 tools/owner/check_heap.py --pack GALAXY.GXP --stage HeavensDoorGalaxy:1 --seconds 15 [--from PeachCastleGardenGalaxy] [--find 3]

On a console a new object lies where the last scene had something, and finds plausible numbers there. This runs the game three times on the
made-up console: with every block that a heap gives out full of dd, of 0, and of 100.0. Correct code can't tell. If the states of the game
differ (tools/statehash.py), somebody read a member without a value. --find N looks for up to N of them, by halves: which block it is, who
asked for it, and which bytes of it. That takes about ten rounds of three runs for each. A difference may be harmless: the state has some
members in it that nobody looks at before they are set.

It needs clang++ and a developer build. The pack is only read, and nothing is written.
"""
import argparse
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


def difference(base, run):
    """In words, or None"""
    if run.failed:
        return "stopped: " + "\n".join(run.failed.splitlines()[:12])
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
    parser.add_argument("--room", action="store_true", help="more memory than a console has")
    options = parser.parse_args(argv)
    if not play.check_build(options.build):
        sys.exit("it has to be a developer build: GXB_START_GAME=1 GXB_DEVELOPER=1 python3 tools/build.py")
    until = f"{options.stage.partition(':')[0]}+{options.seconds:g}"
    known = []
    with tempfile.TemporaryDirectory(prefix="gxb-heap-") as folder, ThreadPoolExecutor(AT_ONCE) as pool:
        exe = play.program(Path(folder))

        def run(fresh):
            more = [f"fresh={fresh}", f"cpu={options.cpu}", *(["keep=" + ",".join(map(str, known))] if known else []), *(["heaps=2"] if options.room else [])]
            return play.play(exe, options.build, options.pack, until, 0, check_stack.script(options), None, more)

        base, *others = pool.map(run, (BASE, *WORDS))
        if base.failed:
            sys.exit("already with dd everywhere it " + (difference(base, base) or "stopped"))
        count = blocks_of(base)
        print(f"{count} blocks. Compared with dd in all of them:")
        wrong = []
        for (word, words), other in zip(WORDS.items(), others):
            answer = difference(base, other)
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
