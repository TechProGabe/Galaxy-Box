#!/usr/bin/env python3
"""What each function did with the processor, counted on the made-up console by play.py --costs.

  costs.py A              the 40 dearest functions of A/costs.txt, and those that are dearest with all that they call
  costs.py A B            what changed from A to B, for each picture
  costs.py A --top 100 --only J3D

A, B: the folder of play.py, or a costs.txt. Everything is for one picture. The counts of instructions and of the lines that a model of the caches
missed are exact (tests/console/xbox/costs.h); the time is made from them by the numbers below, which nobody measured: good for "which" and
"more or less", not for "how long". docs/performance.md, "What a step costs". SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import sys
from pathlib import Path

# Cycles at 733 MHz. An instruction, a division or a root more, a line from the second cache, a line from memory
ONE, SLOW, NEAR, FAR = 1.0, 20, 8, 80
CLOCK = 733.3e3  # cycles in a ms


def by_function(result, symbols):
    """The text of costs.txt, from play.Played."""
    functions = {}
    for at, *numbers in result.costs:
        found = symbols.find(at)
        name = found[1] if found else "(elsewhere)"
        old = functions.setdefault(name, [0, 0, 0, 0, 0.0])
        for i, number in enumerate(numbers):
            old[i] += number
    for at, share in result.under.items():
        found = symbols.find(at)
        if found and found[1] in functions:
            functions[found[1]][4] += share
    pictures, steps = result.counted
    lines = [f"# {pictures} pictures, {steps} steps", "# instructions slow near far share-with-calls name"]
    lines += [f"{a} {b} {c} {d} {e:.5f} {name}" for name, (a, b, c, d, e) in sorted(functions.items(), key=lambda entry: -entry[1][0])]
    return "\n".join(lines) + "\n"


class Costs:
    def __init__(self, path):
        path = path / "costs.txt" if path.is_dir() else path
        head, _, *lines = path.read_text(encoding="utf-8").splitlines()
        words = head.split()
        self.pictures, self.steps = int(words[1]), int(words[3])
        self.functions = {}
        for line in lines:
            *numbers, share, name = line.split(" ", 5)
            self.functions[name] = [int(number) / max(self.pictures, 1) for number in numbers] + [float(share)]
        self.total = [sum(f[i] for f in self.functions.values()) for i in range(4)]


def cycles(numbers):
    return numbers[0] * ONE + numbers[1] * SLOW + numbers[2] * NEAR + numbers[3] * FAR


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("a", type=Path)
    parser.add_argument("b", type=Path, nargs="?")
    parser.add_argument("--top", type=int, default=40)
    parser.add_argument("--only", default="", help="names with this in them")
    options = parser.parse_args()
    a = Costs(options.a)
    b = Costs(options.b) if options.b else None
    for costs in filter(None, (a, b)):
        total = cycles(costs.total)
        print(f"{costs.pictures} pictures, {costs.steps / max(costs.pictures, 1):.2f} steps each. A picture: {costs.total[0]:,.0f} instructions, {costs.total[1]:,.0f} divisions and roots, "
              f"{costs.total[2]:,.0f} lines from the second cache, {costs.total[3]:,.0f} from memory, about {total / CLOCK:.2f} ms")
    if b:
        names = {name for name in a.functions.keys() | b.functions.keys() if options.only in name}
        nothing = [0, 0, 0, 0, 0.0]
        changed = sorted(((cycles(b.functions.get(n, nothing)) - cycles(a.functions.get(n, nothing)), n) for n in names), key=lambda entry: -abs(entry[0]))
        print("     cycles instructions   memory")
        for difference, name in changed[:options.top]:
            old, new = a.functions.get(name, nothing), b.functions.get(name, nothing)
            print(f"{difference:+11,.0f} {new[0] - old[0]:+12,.0f} {new[3] - old[3]:+8,.0f}  {name}")
        return 0
    total = cycles(a.total)
    for title, key, share in (("by itself", lambda f: cycles(f), lambda f: cycles(f) / total), ("with all that it calls, of the instructions", lambda f: f[4], lambda f: f[4])):
        print(f"\n{title}\n  share instructions   slow   near memory")
        for name, f in sorted(((n, f) for n, f in a.functions.items() if options.only in n), key=lambda entry: -key(entry[1]))[:options.top]:
            print(f"{share(f):7.2%} {f[0]:12,.0f} {f[1]:6,.0f} {f[2]:6,.0f} {f[3]:6,.0f}  {name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
