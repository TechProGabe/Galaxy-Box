#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks include/gxb/mesh.h: struct sizes on 32-bit targets, then mesh_test.cpp on this machine.

Usage: python3 tests/mesh/test_mesh.py    (CXX picks the compiler; clang is needed for the 32-bit checks)
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
INCLUDE = os.path.join(HERE, "..", "..", "include")
WARN = ["-Wall", "-Wextra", "-Werror", "-I", INCLUDE]


def run(cmd):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)


def main():
    cxx = os.environ.get("CXX") or next((c for c in ("clang++", "g++", "c++") if shutil.which(c)), None)
    if not cxx:
        print("FAIL: no C++ compiler found; set CXX")
        return 1
    failed = False

    with tempfile.TemporaryDirectory() as tmp:
        unit = os.path.join(tmp, "unit.c")
        with open(unit, "w") as f:
            f.write('#include "gxb/mesh.h"\ntypedef char is32[sizeof(void*) == 4 ? 1 : -1];\n')
        clang = shutil.which("clang")
        for target in (["-m32"], ["-target", "i686-pc-windows-gnu"]) if clang else ():
            for lang in (["-x", "c", "-std=c11"], ["-x", "c++", "-std=c++17"]):
                r = run([clang] + target + ["-ffreestanding", "-fsyntax-only"] + lang + WARN + [unit])
                failed |= r.returncode != 0
                print("%s  sizes and offsets, %s %s" % ("FAIL" if r.returncode else "ok  ", " ".join(target), lang[-1]))
                if r.returncode:
                    print(r.stdout[-2000:])
        if not clang:
            print("SKIPPED  32-bit checks: clang not found")

        exe = os.path.join(tmp, "mesh_test.exe")
        build = [cxx, "-std=c++17", "-O1", "-g"] + WARN + [os.path.join(HERE, "mesh_test.cpp"), "-o", exe]
        # Probe with an empty program, so a sanitizer report in the real one is never taken for "not available".
        san = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
        probe = os.path.join(tmp, "probe.cpp")
        with open(probe, "w") as f:
            f.write("int main() { return 0; }\n")
        probe_exe = os.path.join(tmp, "probe.exe")
        sanitized = run([cxx, probe, "-o", probe_exe] + san).returncode == 0 and run([probe_exe]).returncode == 0
        r = run(build + (san if sanitized else []))
        if r.returncode:
            print("FAIL: mesh_test.cpp does not compile\n" + r.stdout[-3000:])
            return 1
        r = run([exe])
        print(r.stdout[-4000:].rstrip())
        print("sanitizers: %s" % ("on" if sanitized else "NOT AVAILABLE, reads past the end were not checked"))
        failed |= r.returncode != 0
    print("FAILED" if failed else "PASSED")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
