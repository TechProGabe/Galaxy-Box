#!/usr/bin/env python3
"""Did two runs of the game go the same way? Compares the state of each step that a developer build wrote down.

  statehash.py A B          A, B: state.bin, or a folder with it: from play.py --out, or E:\\UDATA\\<title id> of a console
  statehash.py A            what is in it

Ends with 0 if every step that both have is the same, with 1 at a difference: it names the first step and the parts, and then when the
other parts followed. The parts:

  pad       what the controller was. If this is first, the runs were told different things, and the rest means nothing
  random    the game's random number
  game      the scene's own state, the star, coins, star pieces, how many actors there are
  player    Mario's movement, speeds and timers, his health
  places    where the actors are, their rotation and size
  speeds    how they move, and their gravity
  states    what the actors do and for how long, and if they are dead, hidden, clipped
  camera    from where it looks. It turns what the stick means

A scene that only waits for files, such as the logo, has no steps in it. To see which actor it is, put the line that this prints into both scripts, and play again: then the folders have a state.txt too, and
this compares the actors in it. docs/testing.md, "State hash", has the rest. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import struct
import sys
from pathlib import Path

PARTS = ["pad", "random", "game", "player", "places", "speeds", "states", "camera"]
WORDS = 3 + len(PARTS)   # scene, step, actors, and the parts: GxbStateRecord in include/gxb/autopad.h
START = 0xFFFFFFFF       # in place of a step: a scene starts, and its name follows
FIELDS = [f"{what} {axis}" for what in ("place", "rotation", "size", "speed", "gravity") for axis in "xyz"]
MOST = 12                # actors to print


class Bad(Exception):
    pass


def read(data, name):
    """The scenes: [(name, [(actors, parts) of each step])]"""
    head = struct.pack("<4s3I", b"GXSH", 1, len(PARTS), WORDS * 4)
    if data[:16] != head:
        raise Bad(f"{name} isn't a state.bin of this version")
    body = data[16:len(data) - (len(data) - 16) % (WORDS * 4)]  # a console that was turned off may leave half a record
    scenes = []
    for record in struct.iter_unpack(f"<{WORDS}I", body):
        number, step, actors, parts = record[0], record[1], record[2], record[3:]
        if step == START:
            text = struct.pack(f"<{len(PARTS)}I", *parts).split(b"\0")[0].decode("ascii", "replace")
            scenes.append((text, []))
        elif number != len(scenes) or step != len(scenes[-1][1]):
            raise Bad(f"{name}: step {step} of scene {number} is out of order")
        else:
            scenes[-1][1].append((actors, parts))
    return scenes


def compare(a, b):
    """The first difference as (scene, step, {part: its first step from there on}), or words for another kind, or None."""
    for i, ((name, steps), (other, more)) in enumerate(zip(a, b)):
        if name != other:
            return f"scene {i + 1} is {name} in the first and {other} in the second"
        first = next((n for n, (x, y) in enumerate(zip(steps, more)) if x != y), None)
        if first is not None:
            parts = {}
            for n in range(first, min(len(steps), len(more))):
                for part, x, y in zip(PARTS, steps[n][1], more[n][1]):
                    if x != y:
                        parts.setdefault(part, n)
                if len(parts) == len(PARTS):
                    break
            return i, first, parts
        # The last scene of a run ends where somebody stopped it. One in between has as many steps, or something went another way
        if len(steps) != len(more) and i + 1 < min(len(a), len(b)):
            return f"scene {i + 1}, {name}, has {len(steps)} steps in the first and {len(more)} in the second, all the same until then"
    return None


def actors(text):
    """state.txt: {(scene, step, number): (name, flags, nerve, next nerve, its step, 15 floats)}"""
    found = {}
    for line in text.splitlines():
        scene, step, number, name, flags, nerve, following, count, *words = line.split()
        values = [struct.unpack("<f", struct.pack("<I", int(w, 16)))[0] for w in words]
        found[int(scene), int(step), int(number)] = (bytes.fromhex(name.rstrip("-")).decode("cp932", "replace"), flags, nerve, following, count, words, values)
    return found


def compare_actors(a, b):
    """Lines about the actors that aren't the same."""
    lines = []
    for key in sorted(a.keys() | b.keys()):
        x, y = a.get(key), b.get(key)
        if x == y or (x and y and x[:6] == y[:6]):
            continue
        what = f"scene {key[0]} step {key[1]}, actor {key[2]} {(x or y)[0]}: "
        if not x or not y:
            lines.append(what + f"lives only in the {'first' if x else 'second'}")
            continue
        changes = [f"{name} {p} / {q}" for name, p, q in zip(("name", "flags", "nerve", "next nerve", "steps in it"), x, y) if p != q]
        changes += [f"{name} {p:.9g} / {q:.9g}" for name, v, w, p, q in zip(FIELDS, x[5], y[5], x[6], y[6]) if v != w]
        lines.append(what + ", ".join(changes))
    return lines


def load(path):
    file = path / "state.bin" if path.is_dir() else path
    if not file.is_file():
        raise Bad(f"there's no {file}. Only a developer build that plays a script writes it: docs/testing.md, \"State hash\"")
    details = file.with_name("state.txt")
    return read(file.read_bytes(), file), actors(details.read_text("ascii")) if details.is_file() else {}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("first", type=Path)
    parser.add_argument("second", type=Path, nargs="?")
    options = parser.parse_args(argv)
    try:
        a, a_actors = load(options.first)
        if not options.second:
            for i, (name, steps) in enumerate(a):
                print(f"scene {i + 1}: {name}, {len(steps)} steps, up to {max((s[0] for s in steps), default=0)} actors")
            return 0
        b, b_actors = load(options.second)
    except Bad as problem:
        print(problem, file=sys.stderr)
        return 2
    if not a or not b or not any(steps for _, steps in a[:len(b)]) or not any(steps for _, steps in b[:len(a)]):
        print("nothing to compare: one of them has no steps", file=sys.stderr)
        return 2
    difference = compare(a, b)
    if difference is None:
        steps = sum(min(len(x[1]), len(y[1])) for x, y in zip(a, b))
        print(f"the same: {steps} steps in {min(len(a), len(b))} scenes")
        extra = sum(len(s) for _, s in a) - sum(len(s) for _, s in b)
        if extra or len(a) != len(b):
            print(f"note: one goes on for {abs(extra)} more steps, {abs(len(a) - len(b))} more scenes, with nothing to compare them to")
        return 0
    if isinstance(difference, str):
        print("different: " + difference)
        return 1
    scene, step, parts = difference
    name = a[scene][0]
    print(f"different from step {step} of scene {scene + 1}, {name}, on: " + (", ".join(p for p, n in parts.items() if n == step) or "the number of actors"))
    later = [f"{p} from step {n}" for p, n in parts.items() if n > step]
    if later:
        print("then " + ", ".join(later))
    if [n for n, _ in a[:scene]].count(name) == 0:
        print(f"which actors: add this line to both scripts, and play again: {name}+{step}f state")
    lines = compare_actors(a_actors, b_actors)
    print("\n".join(lines[:MOST]))
    if len(lines) > MOST:
        print(f"... and {len(lines) - MOST} more")
    return 1


if __name__ == "__main__":
    sys.stdout.reconfigure(errors="backslashreplace")  # Windows consoles can't print every name
    sys.exit(main())
