#!/usr/bin/env python3
"""Names the functions that took the CPU's time, from the samples of a developer build (src/hw/prof.cpp).

    python3 tools/prof.py prof.bin                      with build-xbox/default.map (on Windows: py tools/prof.py prof.bin)
    python3 tools/prof.py prof.bin --map default.map    with the map kept beside that build's default.xbe
    python3 tools/prof.py prof.bin --top 100            more functions (50 is the default)
    python3 tools/prof.py prof.bin --threads            every thread by itself, not only the game's own and all others together
    python3 tools/prof.py prof.bin --from 20 --to 30    only these seconds of it
    python3 tools/prof.py prof.bin --inside NAME        where in a function, in steps of 16 bytes

How to get a prof.bin, and what it can't show, is in docs/performance.md, "The profiler". A function that the compiler inlined counts for
the one it went into, as in tools/sym.py. "+-" is chance alone: twice the standard deviation. The map must be from the very same build,
or it is refused (exit code 3); --force uses it all the same. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import collections
import math
import struct
import sys
from pathlib import Path

import sym

HEAD, MAGIC = 256, b"GXBPROF1 "  # include/gxb/prof.h
NOBODY, UNREADABLE, LATE, NAME, END = range(5)
GAME = "main"  # the thread that runs the game's steps and draws
TICK = 0.001
JUMP = "(on the way into the kernel)"  # one of the linker's jumps to a kernel function. The map can't say which


class Profile:
    """What a file says: `samples` are (second, thread, in the kernel, address), address None where nothing could be read."""

    def __init__(self, data):
        if not data.startswith(MAGIC) or len(data) < HEAD:
            raise sym.SymError("not a prof.bin of this version")
        self.build = data[len(MAGIC):HEAD].split(b"\0")[0].decode("ascii", "replace")
        self.samples, self.nobody, self.late, self.end = [], [], [], None
        names, ticks = {}, 0
        words = [word for word, in struct.iter_unpack("<I", data[HEAD:len(data) & ~3])]
        at = 0
        while at < len(words):
            word = words[at]
            at += 1
            what, number = word >> 24 & 63, word & 0xFFFFFF
            if word >> 30 == 0:
                self.samples.append((ticks * TICK, names.get(what & 31, f"thread {what & 31}"), bool(what & 32), number))
            elif word >> 30 != 3 or what > END:
                raise sym.SymError(f"word {at - 1} makes no sense: the file is damaged")
            elif what == LATE:
                self.late.append((ticks * TICK, number))
                ticks += number
                continue
            elif what == NAME:
                names[number] = struct.pack("<4I", *words[at:at + 4]).split(b"\0")[0].decode("ascii", "replace") if at + 4 <= len(words) else "?"
                at += 4
                continue
            elif what == END:
                if at + 7 <= len(words):
                    self.end = dict(zip(("samples", "ms", "by_ticks", "unlike", "late", "lost", "busy_us"), words[at:at + 7]))
                break
            elif what == NOBODY:
                self.nobody.append(ticks * TICK)
            else:
                self.samples.append((ticks * TICK, names.get(number, f"thread {number}"), False, None))
            ticks += 1
        self.seconds = ticks * TICK

    def cut(self, start, end):
        self.samples = [sample for sample in self.samples if start <= sample[0] < end]
        self.nobody = [second for second in self.nobody if start <= second < end]
        self.late = [entry for entry in self.late if start <= entry[0] < end]
        self.seconds = max(min(end, self.seconds) - start, 0)


def function_of(symbols, sample):
    _, _, kernel, address = sample
    if address is None:
        return "(place not readable)", ""
    found = symbols.find(address) if address else None
    if address and not found and symbols.jumps[0] <= address < symbols.jumps[1]:
        return JUMP, ""
    name, source = (found[1], found[2]) if found else ("(not in the map)" if address else "(caller not found)", "")
    return (f"kernel, for {name}" if kernel else name), source


def table(symbols, samples, seconds, top):
    counts = collections.Counter(function_of(symbols, sample) for sample in samples)
    whole = len(samples)
    rows = [f"   {'share':>6} {'+-':>4} {'ms/s':>6}  function"]
    ranked = sorted(counts.items(), key=lambda entry: (-entry[1], entry[0]))
    for (name, source), count in ranked[:top]:
        share = count / whole
        chance = 200 * math.sqrt(share * (1 - share) / whole)
        rows.append(f"   {100 * share:5.1f}% {chance:4.1f} {count / seconds:6.1f}  {name}{f'  ({source})' if source else ''}")
    rest = sum(count for _, count in ranked[top:])
    if rest:
        rows.append(f"   {100 * rest / whole:5.1f}%      {rest / seconds:6.1f}  {len(ranked) - top} more")
    return rows


def inside(symbols, samples, name):
    counts = collections.Counter()
    for _, _, kernel, address in samples:
        found = symbols.find(address) if address and not kernel else None
        if found and found[1] == name:
            counts[(found[2], (address - found[0]) & ~15)] += 1
    if not counts:
        raise sym.SymError(f"no sample is in a function called {name}. Write it as the table does")
    whole = sum(counts.values())
    return [f"{name}: {whole} samples"] + [f"   {100 * count / whole:5.1f}%  +0x{offset:x}  ({source})"
                                           for (source, offset), count in sorted(counts.items(), key=lambda entry: entry[0])]


def report(profile, symbols, top=50, threads=False):
    seconds, count = profile.seconds or TICK, len(profile.samples)
    late = sum(number for _, number in profile.late)
    by_thread = collections.defaultdict(list)
    for sample in profile.samples:
        by_thread[sample[1]].append(sample)

    def part(number):
        return f"{100 * number * TICK / seconds:.1f}%"

    rows = [f"{seconds:.1f} s, a sample every {1000 * TICK:g} ms: the game's own thread {part(len(by_thread[GAME]))}, other threads "
            f"{part(count - len(by_thread[GAME]))}, nobody {part(len(profile.nobody))}, not seen {part(late)}"]
    if late:
        rows.append(f"Not seen: {late} ms with interrupts off or in the kernel's own work for a whole tick, {max(n for _, n in profile.late)} ms at most at a time.")
    end = profile.end
    if not end:
        rows.append("The file has no end: the console was off before the time was over. What is here is good.")
    else:
        rows.append(f"The sampler itself worked {end['busy_us'] / max(end['ms'], 1) / 10:.2f}% of the time, without the two switches of threads for each sample.")
        if end["lost"]:
            rows.append(f"LOST: {end['lost']} words, the disk was too slow. The times above and --from, --to are off by that.")
        if not end["by_ticks"]:
            rows.append("DOUBT: this kernel didn't say which thread a tick hit. The most important of those that could go on was taken.")
        elif end["unlike"]:
            rows.append(f"For {end['unlike']} samples the kernel's count named another thread than the priorities. The count was taken.")
    groups = [(f"The game's own thread ({GAME})", by_thread.pop(GAME, []))]
    if threads:
        groups += [(f"Thread {name}", samples) for name, samples in sorted(by_thread.items(), key=lambda entry: (-len(entry[1]), entry[0]))]
    else:
        groups.append(("All other threads: " + ", ".join(f"{name} {part(len(samples))}" for name, samples in sorted(by_thread.items())),
                       [sample for samples in by_thread.values() for sample in samples]))
    for title, samples in groups:
        if samples:
            rows += ["", f"{title}, {len(samples)} samples"] + table(symbols, samples, seconds, top)
    return rows


def main(arguments=None):
    parser = argparse.ArgumentParser(description="Name the functions that took the CPU's time.")
    parser.add_argument("file", type=Path, help="prof.bin from the console")
    parser.add_argument("--map", type=Path, default=sym.REPO / "build-xbox" / "default.map", help="default: build-xbox/default.map")
    parser.add_argument("--top", type=int, default=50)
    parser.add_argument("--threads", action="store_true", help="every thread by itself")
    parser.add_argument("--from", dest="start", type=float, default=0, metavar="SECOND")
    parser.add_argument("--to", dest="end", type=float, default=math.inf, metavar="SECOND")
    parser.add_argument("--inside", metavar="NAME", help="where in this function")
    parser.add_argument("--force", action="store_true", help="use a map that isn't from the same build")
    args = parser.parse_args(arguments)
    try:
        profile = Profile(args.file.read_bytes())
        symbols = sym.Map(args.map.read_text(encoding="utf-8", errors="replace"))
        problems = sym.check_build(profile.build, symbols)
        for problem in problems:
            print(f"WRONG MAP? {args.file}: {problem}", file=sys.stderr)
        if problems and not args.force:
            return 3
        profile.cut(args.start, args.end)
        print("\n".join(inside(symbols, profile.samples, args.inside) if args.inside else report(profile, symbols, args.top, args.threads)))
    except (OSError, sym.SymError) as error:
        print(f"prof.py: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
