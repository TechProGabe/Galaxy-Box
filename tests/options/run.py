#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Tests the settings file (U02), for this computer.

    python3 tests/options/run.py            about a minute; needs clang++ (or CXX=...)
    python3 tests/options/run.py --quick    fewer power cuts

settings   src/port/settings.cpp on the made-up FATX drive of tests/nand/: every value there and back, files damaged at every
           byte and cut at every length, and the power going at every step of a save
With address and undefined-behaviour checks.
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
FLAGS = ["-std=c++17", "-O2", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
         "-DGXB_SETTINGS_TEST=1", '-DGXB_TITLE_ID_TEXT="47580001"', f"-I{ROOT / 'include'}", f"-I{ROOT / 'src'}",
         f"-I{ROOT / 'tests' / 'nand'}"]
ENVIRONMENT = {**os.environ, "ASAN_OPTIONS": "symbolize=0:detect_leaks=0", "UBSAN_OPTIONS": "symbolize=0"}


def run(command):
    result = subprocess.run([str(part) for part in command], capture_output=True, encoding="utf-8", errors="replace",
                            env=ENVIRONMENT, timeout=900)
    if result.returncode:
        sys.exit(f"{Path(str(command[0])).name} failed:\n{(result.stdout + result.stderr)[-6000:]}")
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--quick", action="store_true")
    args = parser.parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++") or sys.exit("clang++ is missing: set CXX")
    with tempfile.TemporaryDirectory() as temporary:
        folder = Path(temporary)
        settings = ROOT / "src" / "port" / "settings.cpp"
        run([cxx, *FLAGS, HERE / "test_settings.cpp", settings, ROOT / "tests" / "nand" / "fatx.cpp", "-o", folder / "settings"])
        print(run([folder / "settings", *(["quick"] if args.quick else [])]), end="")


if __name__ == "__main__":
    main()
