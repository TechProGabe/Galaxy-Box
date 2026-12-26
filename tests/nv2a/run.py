#!/usr/bin/env python3
"""Checks the push-buffer driver (src/nv2a) on a PC, with a model of the chip instead of the console.

  run.py                     everything below
  run.py --sanitize          the C++ tests with the address and undefined-behavior sanitizers
  run.py --test NAME         only this C++ test (see kTests in test_nv2a.cpp). May be repeated
  run.py --seed N --count N  other random sequences, or more of them
  run.py --pictures DIR      also writes the graphics test's pages there as PNG, as the model draws them

The driver, the GX layer and the graphics test are the console's own source files. Only device.cpp (Direct3D) and
gfx_test_loop.cpp (the pad and the clock) are left out. What the model can't know is in docs/renderer.md, "The driver".

CXX picks the compiler. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import glob
import os
import shutil
import subprocess
import sys
import tempfile

import png

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
SRC = os.path.join(ROOT, "src")


def build(cxx, sanitize, tmp):
    flags = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-ffp-contract=off", "-I" + os.path.join(ROOT, "include"), "-I" + SRC]
    if sanitize:
        flags += ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    small = ["-fno-exceptions", "-fno-rtti"]
    # the console build is clang's; what other compilers think of our enums doesn't matter
    clang = "clang" in subprocess.run([cxx, "--version"], capture_output=True, text=True).stdout
    strict = ["-Werror"] if clang else ["-w"]
    shared = [os.path.join(SRC, "nv2a", n + ".cpp") for n in ("driver", "targets", "tiles", "gfx_test")]
    shared += [os.path.join(SRC, "fx", n) for n in ("query.cpp", os.path.join("water", "water.cpp"))] + sorted(glob.glob(os.path.join(SRC, "sdk", "gx", "*.cpp")) + glob.glob(os.path.join(SRC, "gx", "*", "*.cpp")))
    units = [(p, small + strict) for p in shared]
    units += [(os.path.join(HERE, n), strict) for n in ("vp_run.cpp", "test_nv2a.cpp")]
    jobs, objects = [], []
    for i, (path, extra) in enumerate(units):
        objects.append(os.path.join(tmp, "%d.o" % i))
        jobs.append(subprocess.Popen([cxx, *flags, *extra, "-c", path, "-o", objects[-1]]))
    if any([j.wait() for j in jobs]):
        return None
    exe = os.path.join(tmp, "test_nv2a.exe")
    link = ["-fsanitize=address,undefined"] if sanitize else []
    return exe if subprocess.run([cxx, *link, *objects, "-o", exe]).returncode == 0 else None


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--sanitize", action="store_true")
    p.add_argument("--test", action="append", default=[])
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--count", type=int, default=1)
    p.add_argument("--pictures")
    args = p.parse_args()
    cxx = os.environ.get("CXX") or next((c for c in ("clang++", "g++", "c++") if shutil.which(c)), None)
    if not cxx:
        print("no C++ compiler found; set CXX")
        return 2
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(cxx, args.sanitize, tmp)
        if not exe:
            print("FAILED: the tests don't build")
            return 1
        r = subprocess.run([exe, "--seed", str(args.seed), "--count", str(args.count), "--pictures", tmp, *args.test])
        if args.pictures:
            os.makedirs(args.pictures, exist_ok=True)
            for ppm in glob.glob(os.path.join(tmp, "*.ppm")):
                png.convert(ppm, os.path.join(args.pictures, os.path.basename(ppm)[:-3] + "png"))
    print("FAILED: exit code %d" % r.returncode if r.returncode else "all ok")
    return 1 if r.returncode else 0


if __name__ == "__main__":
    sys.exit(main())
