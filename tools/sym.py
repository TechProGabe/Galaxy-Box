#!/usr/bin/env python3
"""Puts function names under the addresses in boot.log, crash.log or hang.log.

    python3 tools/sym.py boot.log                      with build-xbox/default.map (on Windows: py tools/sym.py boot.log)
    python3 tools/sym.py crash.log --map default.map   with the map kept beside that build's default.xbe
    python3 tools/sym.py 00027070 0001f3c4             only these addresses

The log is printed as it is, with names below each line of a report. A call marked ? went to a function that isn't above it:
either it is left over from earlier, or that function ended by jumping to another. The map must be from the very same build, or every name is wrong, so
a different one is refused (exit code 3). --force uses it all the same.
"""
import argparse
import bisect
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
HEADER = "Address  Size     Align Out     In      Symbol"
ROW = re.compile(r"^([0-9a-f]{8}) ([0-9a-f]{8}) +\d+ (.*)$")
BUILD_ID = "gxb_build_id="
BUILD = re.compile(r"\bbuild (\S+ \S+ \w+), image ([0-9a-f]{8})-([0-9a-f]{8}), marks ([0-9a-f]{8}) ([0-9a-f]{8}) ([0-9a-f]{8})")
MARKS = ("_gxb_log", "_gxb_crash_guard", "_gxb_fatal")  # in the order crash.cpp logs them
REPORT = re.compile(r"\[(crash|hang|box|divide)\] (.*)")
BOX_BUILD = re.compile(r"\bbuild (\S+ \S+ \w+)$")
WORD = re.compile(r"(?<![0-9a-f])[0-9a-f]{8}(?![0-9a-f])")
FRAME = re.compile(r"([0-9a-f]{8})(?:>([0-9a-f]{8}))?")
KEPT = 256 * 1024  # log_core.h: after this many bytes boot.log goes round
MARKER = b"\r\n=== newest line above, oldest below ===\r\n"


class SymError(Exception):
    pass


class Map:
    """Functions of a map file. Its addresses start at 0; `base` is where the console loads the program."""

    def __init__(self, text, base=0x10000):
        lines = text.splitlines()
        if not lines or lines[0].strip() != HEADER:
            raise SymError("not a map file from the pinned linker")
        self.base, self.build, self.places = base, None, {}
        found, end, source, code = {}, 0, "", False  # start: [end, name, source]
        text_end = last = 0
        for line in lines[1:]:
            row = ROW.match(line)
            if not row:
                continue
            at, size, rest = int(row[1], 16), int(row[2], 16), row[3]
            if not rest.startswith(" "):  # a section of the program. Libraries' own have no dot and hold code too
                code = rest == ".text" or not rest.startswith(".")
                text = rest == ".text"
                text_end = at + size if text else text_end
            elif not rest.startswith(" " * 16):  # a piece of an object file
                end = at + size
                last = max(last, end) if text else last
                source = re.split(r"[\\/]", rest.strip().rsplit(":(", 1)[0])[-1]
                source = re.sub(r"^default\.exe\.lto\.|\.(obj|o)$", "", source)
            else:
                name = re.sub(r"( \()?\.llvm\.\d+\)?$", "", rest.strip())  # ThinLTO's mark on a static function
                if name.startswith(BUILD_ID):
                    self.build = name[len(BUILD_ID):]
                self.places.setdefault(name, at)
                if code and at < end:
                    found.setdefault(at, [end, name, source])
        # The linker's own jumps to the kernel's functions, six bytes each, are the end of .text. The map has no line for them
        self.jumps = (last + base, text_end + base)
        self.functions = sorted((at, *entry) for at, entry in found.items())
        self.starts = [entry[0] for entry in self.functions]

    def find(self, address):
        """(start, name, source) of the function that holds this address, or None."""
        i = bisect.bisect_right(self.starts, address - self.base) - 1
        if i < 0 or address - self.base >= self.functions[i][1]:
            return None
        start, _, name, source = self.functions[i]
        return start + self.base, re.sub(r"^_(?=\w)", "", name), source

    def describe(self, address):
        found = self.find(address)
        return found and f"{found[1]}+0x{address - found[0]:x}  ({found[2]})"


def in_order(data):
    """The bytes of boot.log, oldest first, also when it has gone round."""
    kept, rest = data[:KEPT], data[KEPT:]
    if MARKER not in rest:
        return data
    newest, _, oldest = rest.partition(MARKER)
    return kept + b"...lines missing here\r\n" + oldest.partition(b"\n")[2] + newest + b"\r\n"


def check_build(log, symbols):
    """What is wrong with using this map for this log: a list of sentences."""
    builds = {match.groups() for match in BUILD.finditer(log)}
    if not builds:
        return ["the log doesn't say which build it is from"]
    problems = []
    for build, base, _, *marks in sorted(builds):
        if build != symbols.build:
            problems.append(f"the log is from build {build}, the map from {symbols.build or 'one without an ID'}")
            continue
        for name, mark in zip(MARKS, marks):
            place = symbols.places.get(name)
            if place is None or place + int(base, 16) != int(mark, 16):
                problems.append(f"same build ID, but {name} is somewhere else: both had uncommitted changes")
                break
    return problems


class Names:
    """Goes through the lines of a log and says what to print below each."""

    def __init__(self, symbols):
        self.symbols = symbols
        self.above = set()  # where the functions start that may have been called by the next frame

    def below(self, line):
        match = REPORT.search(line)
        if not match:
            return []
        kind, text = match.groups()
        if text.startswith("raw ") or text.startswith("build "):
            return []
        if text.startswith("likely"):
            return [self.frame(*pair) for pair in FRAME.findall(text)]
        if text.startswith("thread ") or " at " in text:
            self.above = set()
        rows = []
        for word in WORD.findall(text):
            place = self.symbols.describe(int(word, 16))
            if place and " at " in text:
                self.above = {self.symbols.find(int(word, 16))[0]}
            if place:
                rows.append(f"{word}   {place}")
        return rows

    def frame(self, address, target):
        place = self.symbols.find(int(address, 16))
        called = self.symbols.find(int(target, 16)) if target else None
        # The function it called must be one of those above. Several, since a jump at the end of a function (a tail call)
        # leaves no trace, and since the one before may itself be left over.
        doubt = bool(target) and bool(self.above) and (not called or called[0] not in self.above)
        if place:
            if target and not doubt:
                self.above = set()
            self.above.add(place[0])
        return f"{address} {'?' if doubt else ' '} {self.symbols.describe(int(address, 16)) or 'not in the map'}"


def annotate(log, symbols):
    names, rows, other = Names(symbols), [], False
    for line in log.splitlines():
        rows.append(line)
        old = re.search(r"\[box\] (?:running|hung|crashed|left) after", line) and BOX_BUILD.search(line)
        if old:
            other = old[1] != symbols.build
        if other and "[box]" in line:
            if old:
                rows.append(f"{'':20}(that run was build {old[1]}: use its map for the addresses in its black box)")
            continue
        rows += [f"{'':20}{row}" for row in names.below(line)]
    return "\n".join(rows)


def main(arguments=None):
    parser = argparse.ArgumentParser(description="Put function names under the addresses in a log from the console.")
    parser.add_argument("what", nargs="+", help="a log file, or addresses of 8 hex digits")
    parser.add_argument("--map", type=Path, default=REPO / "build-xbox" / "default.map", help="default: build-xbox/default.map")
    parser.add_argument("--force", action="store_true", help="use a map that isn't from the log's build")
    args = parser.parse_args(arguments)
    try:
        symbols = Map(args.map.read_text(encoding="utf-8", errors="replace"))
        if all(re.fullmatch(r"[0-9a-fA-F]{8}", word) for word in args.what):
            for word in args.what:
                print(f"{word}  {symbols.describe(int(word, 16)) or 'not in the map'}")
            return 0
        for name in args.what:
            log = in_order(Path(name).read_bytes()).decode("utf-8", "replace")
            problems = check_build(log, symbols)
            for problem in problems:
                print(f"WRONG MAP? {name}: {problem}", file=sys.stderr)
            if problems and not args.force:
                print(f"Nothing printed. Find the default.map of that build, or use --force to see names that are "
                      f"probably wrong. Map used: {args.map}", file=sys.stderr)
                return 3
            print(annotate(log, symbols))
    except (OSError, SymError) as error:
        print(f"sym.py: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
