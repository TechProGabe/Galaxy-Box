# SPDX-License-Identifier: GPL-3.0-or-later
"""Does what happens to lie on the stack change the game? For local variables that are read before they have a value.

    python3 tools/owner/check_stack.py --pack GALAXY.GXP --stage HeavensDoorGalaxy:1 --seconds 40 [--taps 12,14,16] [--from PeachCastleGardenGalaxy]

A console's interrupts leave their own things under the stack of whatever thread runs. The made-up console has none, so this runs the game
three times on it: as it is, with 50,000 there as a float, and with something that isn't a number. Correct code can't tell. If the states
of the game differ (tools/statehash.py), or a [bind] line comes, somebody read a variable without a value; the first actor that differs is
named. --from goes there first, so that the heaps have another scene's contents. --taps: seconds of the stage at which A is pressed.

It needs clang++ and a developer build. The pack is only read, and nothing is written.
"""
import argparse
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import play  # noqa: E402
import statehash  # noqa: E402

WORDS = {"0": "nothing", "47435000": "50,000", "7fc00000": "not a number"}


def script(options):
    name = options.stage.partition(":")[0]
    lines = ""
    if options.first:
        lines += play.stage_line(options.first) + play.stage_line(options.stage).replace("title", options.first.partition(":")[0] + "+8", 1)
    else:
        lines += play.stage_line(options.stage)
    return lines + "".join(f"{name}+{second.strip()} tap A\n" for second in options.taps.split(",") if second.strip())


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--pack", type=Path, required=True)
    parser.add_argument("--build", type=Path, default=ROOT / "build-xbox")
    parser.add_argument("--stage", required=True)
    parser.add_argument("--from", dest="first")
    parser.add_argument("--seconds", type=float, default=20)
    parser.add_argument("--taps", default="")
    parser.add_argument("--room", action="store_true", help="more memory than a console has")
    options = parser.parse_args()
    if not play.check_build(options.build):
        sys.exit("it has to be a developer build: GXB_START_GAME=1 GXB_DEVELOPER=1 python3 tools/build.py")
    until = f"{options.stage.partition(':')[0]}+{options.seconds:g}"
    with tempfile.TemporaryDirectory(prefix="gxb-stack-") as folder, ThreadPoolExecutor(len(WORDS)) as pool:
        exe = play.program(Path(folder))
        more = ["heaps=2"] if options.room else []
        runs = list(pool.map(lambda word: play.play(exe, options.build, options.pack, until, 0, script(options), None, [f"stack={word}", *more]),
                             WORDS))
    wrong = False
    for (word, words), run in zip(WORDS.items(), runs):
        said = [line for line in run.log if "[bind]" in line]
        print(f"== {words} under the stack: " + ("stopped: " + "\n".join(run.failed.splitlines()[:20]) if run.failed else "played to the end"))
        print("\n".join(said), end="\n" if said else "")
        wrong |= bool(run.failed) or any("the most steps so far" not in line for line in said)
        if word != "0" and runs[0].states and run.states:
            difference = statehash.compare(statehash.read(runs[0].states, "as it is"), statehash.read(run.states, words))
            print("the game's state: " + (difference or "the same"))
            wrong |= bool(difference)
    return int(wrong)


if __name__ == "__main__":
    sys.exit(main())
