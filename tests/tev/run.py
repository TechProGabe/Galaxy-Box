#!/usr/bin/env python3
"""Builds and runs the TEV compiler's tests with this computer's own C++ compiler.

  run.py                     hand-written materials and random states, fixed seed
  run.py --states FILE       states from a file (the census): one per line, the hex of gxb::tev::State, then
                             optionally how often it was seen and a name. --list prints every one.
  run.py --dump FILE         also writes the hand-written materials in that format
  run.py --count N --pixels N --seed N
  run.py --float             combiners at full precision, as xemu runs them, instead of 1/255 steps
  run.py --sanitize          with the address and undefined-behavior sanitizers

CXX picks the compiler. SPDX-License-Identifier: GPL-3.0-or-later
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(os.path.dirname(os.path.dirname(HERE)), "src", "gx", "tev")


def main():
    args = sys.argv[1:]
    cxx = os.environ.get("CXX") or next((c for c in ("clang++", "g++", "c++") if shutil.which(c)), None)
    if not cxx:
        print("no C++ compiler found; set CXX")
        return 2
    flags = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror", "-I" + SRC]
    if "--sanitize" in args:
        args.remove("--sanitize")
        flags += ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    with tempfile.TemporaryDirectory() as tmp:
        obj = os.path.join(tmp, "tev.o")
        exe = os.path.join(tmp, "test_tev.exe")
        # the compiler itself builds with the console's restrictions, the test around it does not
        for cmd in ([cxx, *flags, "-fno-exceptions", "-fno-rtti", "-c", os.path.join(SRC, "tev.cpp"), "-o", obj],
                    [cxx, *flags, os.path.join(HERE, "test_tev.cpp"), obj, "-o", exe]):
            r = subprocess.run(cmd)
            if r.returncode:
                return r.returncode
        return subprocess.run([exe, *args]).returncode


if __name__ == "__main__":
    sys.exit(main())
