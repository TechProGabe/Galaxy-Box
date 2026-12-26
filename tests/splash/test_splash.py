#!/usr/bin/env python3
"""Host test for the two loading screens.

The first one (U01):
Builds the harness with warnings as errors and ASan + UBSan, runs it, checks that the screen's object
file needs no outside symbols, and writes PNGs of a few screens. Needs clang++ or g++ (set CXX to
choose). Output goes to build/splash/.

The final one (U05): draws src/port/splash/ with the made-up console's graphics chip, tests/console/painter.cpp, and looks at it.
And the whole of it with src/hw/splash.cpp, its timing: film.cpp.
  --program   writes src/port/splash/program.inc anew, from the vertex programs in test_scene.cpp
  --film DIR [SECONDS]   only writes every picture as PNG, for a look or a video: DIR/first is a first start, whose check takes 20 seconds or as many
              as given, DIR/quick the start after it. times.txt says when each was shown, in seconds; it is 30 a second
"""
import os
import shutil
import struct
import subprocess
import sys
import zlib
from concurrent.futures import ThreadPoolExecutor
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


def build_chip(cxx, name, sources, folders, checked=True):
    """With the made-up console's graphics chip."""
    exe = OUT / (name + (".exe" if os.name == "nt" else ""))
    sources = [*sources, ROOT / "tests" / "console" / "painter.cpp", ROOT / "src" / "port" / "splash" / "scene.cpp", *sorted((ROOT / "src" / "gx" / "vp").glob("*.cpp"))]
    run([cxx, "-std=c++20", "-O2", "-g", "-ffp-contract=off", "-Wall", "-Wextra", "-Werror", "-pthread",
         *(["-fsanitize=address,undefined", "-fno-sanitize-recover=all"] if checked else []),
         *(f for path in (*folders, "include", "src", "tests/console") for f in ("-I", ROOT / path)), *sources, "-o", exe])
    return exe


def build_scene(cxx):
    return build_chip(cxx, "test_scene", [ROOT / "tests" / "splash" / "test_scene.cpp"], [])


def build_film(cxx):
    return build_chip(cxx, "film", [ROOT / "tests" / "splash" / "film.cpp", ROOT / "src" / "hw" / "splash.cpp"], ["tests/splash/xbox"], checked=False)


def main():
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++")
    if not cxx:
        print("no C++ compiler found; set CXX")
        return 1
    OUT.mkdir(parents=True, exist_ok=True)
    table = ROOT / "src" / "port" / "splash" / "program.inc"
    if "--program" in sys.argv[1:]:
        table.touch()
        text = subprocess.run([build_scene(cxx), "program"], check=True, capture_output=True, text=True).stdout
        table.write_text(text, encoding="utf-8", newline="\n")
        print(f"{text.count('{')} instructions")
        return 0
    if "--film" in sys.argv[1:]:
        folder, *seconds = sys.argv[sys.argv.index("--film") + 1:]
        run([build_film(cxx), folder, *(seconds or ["20"])])
        with ThreadPoolExecutor() as pool:
            list(pool.map(write_png, Path(folder).glob("*/*.raw")))
        return 0
    exe = OUT / ("test_splash.exe" if os.name == "nt" else "test_splash")
    run([cxx, *WARNINGS, "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
         "-I", SOURCE.parent, SOURCE, HARNESS, "-o", exe])
    harness = subprocess.run([str(exe), str(OUT)]).returncode
    harness |= subprocess.run([build_scene(cxx), OUT]).returncode
    harness |= subprocess.run([build_film(cxx)]).returncode
    for raw in OUT.glob("*.raw"):
        write_png(raw)
    standalone = check_standalone(cxx)
    print(f"images in {OUT}")
    return 0 if harness == 0 and standalone else 1


if __name__ == "__main__":
    sys.exit(main())
