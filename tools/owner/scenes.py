#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Is everything the same after a scene that was skipped? For the scenes that the game plays itself (U10), with your own pack.

    python3 tools/owner/scenes.py --pack GALAXY.GXP --stage PeachCastleGardenGalaxy:1 --seconds 120 --out DIR [--press pad.txt] [--not 2,5]

Plays the stage twice on the made-up console, and holds Start in every scene. The first time, a skipped scene runs at its usual speed, seen and heard;
the second time it runs fast behind black, as for a player. All else is the same, the presses of A in its talks too, so the game's state has to be the
same in every step: tools/statehash.py. The actors at the end, the memory and the scenes themselves are compared too.

--press has what the player does besides, as for tools/play.py. "demo3" is the start of the third scene, "demo-end3" its end. --not leaves scenes
alone, by their numbers. --hold 8 presses Start 8 seconds after a scene's start, when somebody already talks. --watch plays once without the button,
for a list of what there is. A line "stage+3 star" in the script wins the star at once: so begin the scenes that come after a star, a grand one too.

It prints every scene: its number, the game's name for it, what the button does there, how long it was, and how long it took to run fast. DIR gets
scene-1.png and so on, each scene with the hint, to see if that lies over words. Without a table a scene is started by an actor. The rest of DIR is as
from play.py: boot.log, state.bin and state.txt in DIR/usual and DIR/fast.

It needs clang++ and a developer build: GXB_START_GAME=1 GXB_DEVELOPER=1 python3 tools/build.py. The pack is only read.
"""
import argparse
import re
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import play  # noqa: E402
import statehash  # noqa: E402

MOST = 30          # scenes in a run: more lines than that don't fit in a script
HOLD = 0.5         # seconds after a scene's start: Start is pressed, and let go LONG later
LONG = 1.2
# The flare's three models. They go by what the last picture shows of the sun, and it is another one: src/port/statehash.cpp leaves them out too
FLARE = "レンズフレアリング", "グレア（円形）", "グレア（ライン）"
HINT = 0.5, 0.95   # after that press: the hint is fully there, and the scene still too


def held(numbers, after=HOLD):
    return "".join(f"demo{n}+{after:g} press START\ndemo{n}+{after + LONG:g} release START\n" for n in numbers)


class Scene:
    def __init__(self, name, how):
        self.name, self.how, self.end, self.start = name, how, "", 0.0


def scenes_of(run):
    """From the log: [demo] <name in hex>: <what the button does>, and [skip] <how it went>, after N steps in M ms."""
    found = []
    for line in run.log:
        if match := re.fullmatch(r"\[demo\] ([0-9a-f]*): (.*)", line):
            found.append(Scene(bytes.fromhex(match[1]).decode("cp932", "replace"), match[2]))
            found[-1].start = run.points.get(f"demo{len(found)}", 0.0)
        # The next one may start in the step in which this one ends, and is in the log first
        elif line.startswith("[skip] the scene "):
            waiting = [one for one in found if one.end == "held"]
            if waiting:
                waiting[0].end = line.removeprefix("[skip] the scene ")
        elif line == "[skip] Start was held" and found and not found[-1].end:
            found[-1].end = "held"
    return found


def differences(usual, fast):
    """What isn't the same, in words, and how many steps were compared."""
    wrong = []
    a, b = statehash.read(usual.states, "the usual speed"), statehash.read(fast.states, "fast")
    found = statehash.compare(a, b)
    if isinstance(found, str):
        wrong.append(found)
    elif found:
        wrong.append(f"from step {found[1]} of {a[found[0]][0]} on: " + (", ".join(f"{part} from step {n}" for part, n in found[2].items()) or "the number of actors"))
    actors = [{key: one for key, one in statehash.actors(run.details.decode("ascii")).items() if one[0] not in FLARE} for run in (usual, fast)]
    lines = statehash.compare_actors(*actors)
    if lines or not actors[0]:
        wrong.append(f"the actors at the end: {len(lines)} differ" + "".join("\n    " + line for line in lines[:statehash.MOST]))
    used = [{heap: (numbers["used"], numbers["blocks"]) for scene, heap, numbers in run.heaps if scene == "now"} for run in (usual, fast)]
    if used[0] != used[1] or not used[0]:
        wrong.append(f"the memory in use at the end: {used}")
    ends = [[(one.name, one.how, one.end.partition(" in ")[0]) for one in scenes_of(run)] for run in (usual, fast)]
    if ends[0] != ends[1]:
        wrong.append(f"the scenes: {ends}")
    return wrong, sum(min(len(x[1]), len(y[1])) for x, y in zip(a, b))


def both(exe, build, pack, stage, seconds, script, image=None, every=0):
    """The run at the usual speed, and the fast one, of which image() gets pictures."""
    at = f"stage+{seconds:g}"
    script = play.stage_line(stage) + script + f"{at} state\n"
    return (play.play(exe, build, pack, f"stage+{seconds + 0.2:g}", 0, "0 slow\n" + script, options=["heaps=1"]),
            play.play(exe, build, pack, f"stage+{seconds + 0.2:g}", every, script, image, ["heaps=1"]))


def save(folder, run):
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "state.bin").write_bytes(run.states)
    (folder / "state.txt").write_bytes(run.details)
    (folder / "boot.log").write_text("\n".join([*run.log, *([run.failed] if run.failed else [])]) + "\n", encoding="utf-8", newline="\n")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--pack", type=Path, required=True)
    parser.add_argument("--build", type=Path, default=ROOT / "build-xbox")
    parser.add_argument("--stage", required=True, metavar="NAME[:N]")
    parser.add_argument("--seconds", type=float, default=60)
    parser.add_argument("--press", type=Path, metavar="SCRIPT")
    parser.add_argument("--hold", type=float, default=HOLD, metavar="SECONDS")
    parser.add_argument("--not", dest="leave", default="", metavar="N,N")
    parser.add_argument("--watch", action="store_true")
    parser.add_argument("--out", type=Path, required=True, metavar="DIR")
    options = parser.parse_args(argv)
    if not play.check_build(options.build):
        sys.exit("it has to be a developer build: GXB_START_GAME=1 GXB_DEVELOPER=1 python3 tools/build.py")
    out = play.outside(options.out)
    out.mkdir(parents=True, exist_ok=True)
    pack = options.pack / "GALAXY.GXP" if options.pack.is_dir() else options.pack
    leave = {int(n) for n in options.leave.split(",") if n}
    # B: the check of a whole pack at the start would take long here
    script = play.SKIP_CHECK + (options.press.read_text(encoding="utf-8") + "\n" if options.press else "")
    images = {}
    with tempfile.TemporaryDirectory(prefix="gxb-scenes-") as folder:
        exe = play.program(Path(folder))
        if options.watch:
            runs = [play.play(exe, options.build, pack, f"stage+{options.seconds:g}", 0, play.stage_line(options.stage) + script)]
        else:
            script += held((n for n in range(1, MOST + 1) if n not in leave), options.hold)
            runs = both(exe, options.build, pack, options.stage, options.seconds, script, lambda n, *image: images.__setitem__(n, image), 10)
    names = ["usual"] if options.watch else ["usual", "fast"]
    for name, run in zip(names, runs):
        save(out / name, run)
        if run.failed:
            print(f"{name}: the game stopped: " + "\n   ".join(run.failed.splitlines()[:16]))
    if any(run.failed for run in runs):
        return 1
    fast = runs[-1]
    for number, scene in enumerate(scenes_of(fast), 1):
        print(f"{number:3} {scene.name}: {scene.how}; {scene.end or 'not skipped in this run'}")
        shown = [p[0] for p in fast.pictures if p[0] in images and scene.start + options.hold + HINT[0] < p[1] < scene.start + options.hold + HINT[1]]
        if shown and scene.start:
            (out / f"scene-{number}.png").write_bytes(play.png(*images[shown[-1]]))
    if options.watch:
        return 0
    wrong, steps = differences(*runs)
    for line in wrong:
        print("DIFFERENT: " + line)
    if not wrong:
        print(f"the same: {steps} steps, the actors at the end and the memory")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.stdout.reconfigure(errors="backslashreplace")
    sys.exit(main())
