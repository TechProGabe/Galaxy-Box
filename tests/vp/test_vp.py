#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks src/gx/vp: vertex programs against GX's formulas, in an interpreter (vp_test.cpp).

Usage: python3 tests/vp/test_vp.py [N]    (N times the 50,000 random states; CXX picks the compiler;
clang is needed for the 32-bit build check)
"""
import glob
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..", "..")
SOURCES = sorted(glob.glob(os.path.join(ROOT, "src", "gx", "vp", "*.cpp")))
FLAGS = ["-std=c++17", "-Wall", "-Wextra", "-I", os.path.join(ROOT, "include")]


def run(cmd):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)


def main():
    cxx = os.environ.get("CXX") or next((c for c in ("clang++", "g++", "c++") if shutil.which(c)), None)
    if not cxx:
        print("FAIL: no C++ compiler found; set CXX")
        return 1
    failed = False
    with tempfile.TemporaryDirectory() as tmp:
        # As the console builds it: 32-bit, Pentium III, no C library headers, exceptions or RTTI.
        clang = shutil.which("clang++")
        if clang:
            for src in SOURCES:
                obj = os.path.join(tmp, "unit.o")
                r = run([clang, "-target", "i686-pc-windows-gnu", "-march=pentium3", "-ffreestanding", "-fno-exceptions",
                         "-fno-rtti", "-O2", "-Werror", "-c", src, "-o", obj] + FLAGS)
                failed |= r.returncode != 0
                print("%s  32-bit freestanding build, %s" % ("FAIL" if r.returncode else "ok  ", os.path.basename(src)))
                if r.returncode:
                    print(r.stdout[-2000:])
        exe = os.path.join(tmp, "vp_test.exe")
        # no fused multiply-adds: the same results on every machine
        r = run([cxx, "-O2", "-ffp-contract=off"] + FLAGS + SOURCES + [os.path.join(HERE, "vp_test.cpp"), "-o", exe])
        if r.returncode:
            print("FAIL: build\n" + r.stdout[-4000:])
            return 1
        if r.stdout.strip():
            print(r.stdout[-2000:])
        r = run([exe] + sys.argv[1:2])
        print(r.stdout, end="")
        failed |= r.returncode != 0
    print("FAILED" if failed else "all passed")
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
