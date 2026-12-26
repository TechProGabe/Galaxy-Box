#!/usr/bin/env python3
"""Host test for the first loading screen (U01).

Builds the harness with warnings as errors and ASan + UBSan, runs it, checks that the screen's object
file needs no outside symbols, and writes PNGs of a few screens. Needs clang++ or g++ (set CXX to
choose). Output goes to build/splash/.
"""
import os
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "src" / "port" / "splash_simple.cpp"
HARNESS = ROOT / "tests" / "splash" / "test_splash.cpp"
OUT = ROOT / "build" / "splash"

WARNINGS = ["-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wshadow", "-Wconversion", "-Wsign-conversion",
            "-Wpedantic", "-fno-exceptions", "-fno-rtti"]


def run(cmd):
    subprocess.run([str(c) for c in cmd], check=True)


def write_png(raw_path):
    data = raw_path.read_bytes()
    width, height = struct.unpack_from("<II", data)
    rows = bytearray()
    for y in range(height):
        row = data[8 + y * width * 4: 8 + (y + 1) * width * 4]
        rgb = bytearray(width * 3)
        rgb[0::3], rgb[1::3], rgb[2::3] = row[2::4], row[1::4], row[0::4]
        rows += b"\0" + rgb

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(bytes(rows))) + chunk(b"IEND", b""))
    raw_path.with_suffix(".png").write_bytes(png)
    raw_path.unlink()


def check_standalone(cxx):
    """The object must link against nothing: no memset, strlen or C++ runtime."""
    nm = shutil.which("nm") or shutil.which("llvm-nm")
    if not nm:
        print("standalone: SKIPPED (no nm)")
        return True
    ok = True
    for opt in ("-O0", "-O2", "-Os"):
        obj = OUT / f"splash{opt}.o"
        # -fno-stack-protector: host hardening, not something the source asks for.
        run([cxx, *WARNINGS, opt, "-fno-stack-protector", "-c", SOURCE, "-o", obj])
        listing = subprocess.run([nm, "-u", str(obj)], check=True, capture_output=True, text=True).stdout
        needed = [line.split()[-1] for line in listing.splitlines() if line.strip()]
        needed = [s for s in needed if s != "_GLOBAL_OFFSET_TABLE_"]
        if needed:
            print(f"standalone {opt}: FAILED, needs {needed}")
            ok = False
    if ok:
        print("standalone: no undefined symbols at -O0, -O2, -Os")
    return ok


def main():
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++")
    if not cxx:
        print("no C++ compiler found; set CXX")
        return 1
    OUT.mkdir(parents=True, exist_ok=True)
    exe = OUT / ("test_splash.exe" if os.name == "nt" else "test_splash")
    run([cxx, *WARNINGS, "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
         "-I", SOURCE.parent, SOURCE, HARNESS, "-o", exe])
    harness = subprocess.run([str(exe), str(OUT)]).returncode
    for raw in OUT.glob("*.raw"):
        write_png(raw)
    standalone = check_standalone(cxx)
    print(f"images in {OUT}")
    return 0 if harness == 0 and standalone else 1


if __name__ == "__main__":
    sys.exit(main())
