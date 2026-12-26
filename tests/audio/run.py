#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests the sound: the chip's voices and the game's own sound system on top of them, on a model of the chip.

    python3 tests/audio/run.py                  needs clang++ (or CXX=...)
    python3 tests/audio/run.py --only voices    one part

voices   units, loops and the choice of voices in gxb/audio_core.h
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
CHECKED = ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
WARNINGS = ["-Wall", "-Wextra", "-Werror", "-Wshadow"]


def run(command, **options):
    result = subprocess.run([str(part) for part in command], capture_output=True, encoding="utf-8", errors="replace", **options)
    if result.returncode:
        sys.exit(f"{Path(str(command[0])).name} failed:\n{(result.stdout + result.stderr)[:6000]}")
    return result.stdout


def environment():
    return dict(os.environ, ASAN_OPTIONS="symbolize=0:detect_leaks=0")


def voices(cxx, out):
    program = out / "test_voices"
    run([cxx, "-std=c++17", "-O2", *CHECKED, *WARNINGS, "-I", ROOT / "include", "-I", ROOT / "src",
         HERE / "test_voices.cpp", HERE / "chip.cpp", "-o", program])
    print(run([program], env=environment()), end="")


PARTS = {"voices": voices}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", choices=PARTS)
    args = parser.parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++") or sys.exit("needs clang++, or CXX=<compiler>")
    with tempfile.TemporaryDirectory() as folder:
        for name, part in PARTS.items():
            if args.only in (None, name):
                part(cxx, Path(folder))
                print(f"{name}: ok")


if __name__ == "__main__":
    main()
