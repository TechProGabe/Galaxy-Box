#!/usr/bin/env python3
"""Builds and runs the TEV compiler's tests with this computer's own C++ compiler.

  run.py                     hand-written materials and random states, fixed seed
  run.py --states FILE       states from a file (the census): one per line, the hex of gxb::tev::State, then
                             optionally how often it was seen and a name. --list prints every one.
  run.py --dump FILE         also writes the hand-written materials in that format
  run.py --count N --pixels N --seed N
  run.py --float             combiners at full precision, as xemu runs them, instead of 1/255 steps
  run.py --sanitize          with the address and undefined-behavior sanitizers

Without --states it first compiles states over differently filled stacks, with tev.cpp built without optimization, which
keeps every read of memory that nothing wrote. The answers must be the same.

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
        # the compiler itself builds with the console's restrictions, the test around it does not
        small = ["-fno-exceptions", "-fno-rtti"]
        test = os.path.join(tmp, "test_tev.o")
        jobs = [[os.path.join(HERE, "test_tev.cpp"), "-o", test]]
        programs = []
        for name, extra, options in (("repeat", ["-O0"], ["--repeat"]), ("tev", [], args)):
            if name == "repeat" and "--states" in args:
                continue
            obj = os.path.join(tmp, name + ".o")
            jobs.append([os.path.join(SRC, "tev.cpp"), "-o", obj, *small, *extra])
            programs.append((obj, os.path.join(tmp, name + ".exe"), options))
        for job in jobs:
            r = subprocess.run([cxx, *flags, "-c", *job])
            if r.returncode:
                return r.returncode
        for obj, exe, options in programs:
            r = subprocess.run([cxx, *flags, test, obj, "-o", exe])
            r = r if r.returncode else subprocess.run([exe, *options])
            if r.returncode:
                return r.returncode
        return 0


if __name__ == "__main__":
    sys.exit(main())
