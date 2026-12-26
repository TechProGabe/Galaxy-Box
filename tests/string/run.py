#!/usr/bin/env python3
"""memcpy, memmove, memset and memcmp as they are in default.xbe (src/hw/string.c), run by the made-up console's interpreter.

    python3 tools/build.py && python3 tests/string/run.py     needs clang++ (or CXX=...)
    python3 tests/string/run.py --build DIR                   another folder with default.xbe and default.map

Every length to 80 and some to 4,101, in every alignment, at both edges of memory that is there; overlaps both ways; a difference at every
place. Then the map: the whole program, its libraries included, has only these. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import sym  # noqa: E402

NAMES = ("memcpy", "memmove", "memset", "memcmp")


def others(text):
    """What is wrong with where the map has the four: a list of sentences."""
    problems, piece, found = [], "", {name: set() for name in NAMES}
    for row in filter(None, map(sym.ROW.match, text.splitlines())):
        rest = row[3]
        if rest.startswith(" ") and not rest.startswith(" " * 16):
            piece = rest.strip()
        elif rest.strip().lstrip("_") in found and rest.startswith(" " * 16):
            found[rest.strip().lstrip("_")].add(piece)
    for name, pieces in found.items():
        if len(pieces) != 1 or "string.c" not in next(iter(pieces)):
            problems.append(f"{name} should only come from src/hw/string.c, and the map has {sorted(pieces) or 'none'}")
    return problems


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=ROOT / "build-xbox")
    options = parser.parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    if not (options.build / "default.map").exists():
        sys.exit(f"{options.build} has no build: python3 tools/build.py")
    problems = others((options.build / "default.map").read_text(encoding="utf-8", errors="replace"))
    with tempfile.TemporaryDirectory(prefix="gxb-string-") as folder:
        program = Path(folder) / "test_string"
        sources = [Path(__file__).with_name("test_string.cpp"), *(ROOT / "tests/console/xbox" / name for name in ("cpu.cpp", "machine.cpp"))]
        subprocess.run([cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread", f"-I{ROOT / 'include'}", f"-I{ROOT / 'src'}", *sources, "-o", program], check=True)
        if subprocess.run([program, options.build]).returncode:
            problems.append("test_string")
    for problem in problems:
        print("FAILED:", problem)
    if problems:
        sys.exit(1)
    print("all ok")


if __name__ == "__main__":
    main()
