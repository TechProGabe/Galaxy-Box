#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What a slow hard disk does to the game, in made-up time: docs/performance.md, "The hard disk".

    python3 tests/disk/run.py                needs clang++ (or CXX=...). A few seconds
    python3 tests/disk/run.py --only stock   one disk

The same numbers each time, on every computer. It fails when a disk of an Xbox as it was sold can't keep up any more: the limits are in LIMITS.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
# A little above what was reached: a change that costs more than that should be on purpose
LIMITS = {
    "fast": {"start_s": 1.5, "stage_s": 2.8, "stage_seeks": 350, "dry": 0, "missed": 0, "wait_ms": 40, "at_once_ms": 60, "dropped": 0, "lost_lines": 0},
    "stock": {"start_s": 3.0, "stage_s": 5.6, "stage_seeks": 340, "dry": 0, "missed": 0, "wait_ms": 100, "at_once_ms": 200, "dropped": 0, "lost_lines": 0},
}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", choices=("fast", "stock"))
    options = parser.parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    with tempfile.TemporaryDirectory(prefix="gxb-disk-") as folder:
        program = Path(folder) / "test_disk"
        subprocess.run([cxx, "-std=c++17", "-O2", "-g", "-Wall", "-Wextra", "-Werror", "-pthread", "-I", ROOT / "include", "-I", ROOT / "src",
                        HERE / "test_disk.cpp", ROOT / "src/sdk/thp/movie.cpp", "-o", program], check=True)
        names = [options.only] if options.only else ["fast", "stock"]
        with ThreadPoolExecutor() as pool:
            results = list(pool.map(lambda name: subprocess.run([program, name], capture_output=True, encoding="utf-8", timeout=300), names))
    wrong = []
    for name, result in zip(names, results):
        print(result.stdout + result.stderr)
        if result.returncode:
            sys.exit(f"{name}: ended with {result.returncode}")
        found = dict((key, float(value)) for key, value in re.findall(r"^= (\S+) ([\d.]+)$", result.stdout, re.M))
        for key, most in LIMITS.get(name, {}).items():
            if key not in found or found[key] > most:
                wrong.append(f"{name}: {key} is {found.get(key)}, the limit is {most}")
    if wrong:
        sys.exit("\n".join(wrong))
    print("disk: all within the limits")


if __name__ == "__main__":
    main()
