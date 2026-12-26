#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the prep tool's model converter against include/gxb/mesh.h.

A Rust test converts made-up models and writes the meshes, and what the originals draw, to a temporary folder.
model_check.cpp validates each mesh with the header and compares it triangle by triangle.

Usage: python3 tests/mesh/test_model.py    (CXX and CARGO pick the compilers)
"""
import glob
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..", "..")
TEST = "conv::j3d::tests::write_samples"


def run(cmd, **more):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True, **more)


def main():
    cxx = os.environ.get("CXX") or next((c for c in ("clang++", "g++", "c++") if shutil.which(c)), None)
    cargo = os.environ.get("CARGO") or shutil.which("cargo")
    if not cxx or not cargo:
        print("FAIL: needs a C++ compiler (CXX) and cargo (CARGO)")
        return 1

    with tempfile.TemporaryDirectory() as tmp:
        exe = os.path.join(tmp, "model_check")
        r = run([cxx, "-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                 "-I", os.path.join(ROOT, "include"), os.path.join(HERE, "model_check.cpp"), "-o", exe])
        if r.returncode:
            print("FAIL: model_check.cpp doesn't build\n" + r.stdout)
            return 1
        r = run([cargo, "test", "--locked", "-p", "gxprep-core", "--lib", "--", "--exact", TEST],
                cwd=os.path.join(ROOT, "prep"), env=dict(os.environ, GXB_MODEL_SAMPLES=tmp))
        samples = sorted(p[:-4] for p in glob.glob(os.path.join(tmp, "*.cpu")))
        # A renamed test would run nothing and still succeed.
        if r.returncode or not samples:
            print("FAIL: no samples\n" + r.stdout)
            return 1
        failed = triangles = 0
        for s in samples:
            r = run([exe, s])
            if r.returncode:
                failed += 1
                print("FAIL %s: %s" % (os.path.basename(s), r.stdout.strip()))
            else:
                triangles += int(r.stdout.split()[0])
    print("%d models, %d triangles, %d failed" % (len(samples), triangles, failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
