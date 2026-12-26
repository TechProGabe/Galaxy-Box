#!/usr/bin/env python3
"""Tests the controllers.

    python3 tests/input/run.py      needs clang++ (or CXX=...)

test_pad.cpp: what src/hw/pad.cpp decides, on made-up controllers.
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
STRICT = ["-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]


def run(command):
    result = subprocess.run([str(part) for part in command], capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode:
        sys.exit(f"{Path(command[0]).name} failed:\n{(result.stdout + result.stderr)[-6000:]}")
    return result.stdout


def main():
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    with tempfile.TemporaryDirectory() as folder:
        program = Path(folder) / "test_pad"
        run([cxx, *STRICT, "-I", ROOT / "include", HERE / "test_pad.cpp", "-o", program])
        print(run([program]), end="")


if __name__ == "__main__":
    main()
