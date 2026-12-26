#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests the movies of src/sdk/thp/ with made-up files: no real one is needed, and none is looked for.

    python3 tests/thp/run.py                    needs clang++ (or CXX=...), and for `machine` the toolchain
    python3 tests/thp/run.py --only movies      one part

pictures  the decoder against what a picture should be, and with damaged ones
machine   the same as machine code of the console's CPU: the same bytes, how many instructions, and the x87 afterwards
movies    whole movies with models of the sound chip and of the drive: sound and pictures together over five minutes, slow and silent
          drives, a chip without a voice, pauses, skipping at any moment, damaged and cut files

Playing one through the game's own classes is part of tests/console/run.py. About a minute.
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import setup  # noqa: E402

CHECKED = ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
FLAGS = ["-O2", "-ffp-contract=off", "-Wall", "-Wextra", "-Werror", "-I", ROOT / "include", "-I", ROOT / "src"]
THP = ROOT / "src" / "sdk" / "thp"
CPU = ROOT / "tests" / "console" / "xbox" / "cpu.cpp"


def run(command, **options):
    result = subprocess.run([str(part) for part in command], **options)
    if result.returncode:
        sys.exit(f"{Path(str(command[0])).name} failed")


def start(program, *arguments):
    run([program, *arguments], env=dict(os.environ, ASAN_OPTIONS="symbolize=0"))


def pictures(cxx, out):
    program = out / "test_picture"
    run([cxx, "-std=c++20", *FLAGS, *CHECKED, HERE / "test_picture.cpp", THP / "picture.cpp", CPU, "-o", program])
    start(program)


def machine(cxx, out):
    llvm = setup.tool_dir(setup.load_pins(), "llvm") / "bin"
    # As CMakeLists.txt has them
    flags = ["--target=i686-pc-windows-gnu", "-march=pentium3", "-O2", "-std=c++17", "-fno-exceptions", "-fno-rtti", "-fno-stack-protector",
             "-fno-math-errno", "-fwrapv", "-fno-strict-aliasing", "-mlong-double-64", "-nostdlib", "-D__MM_MALLOC_H", "-I", ROOT / "src"]
    exe = out / "picture.exe"
    run([llvm / "clang++", *flags, f"--ld-path={llvm / 'ld.lld'}", "-Wl,-e,_entry,--image-base,0x100000", HERE / "machine.cpp", THP / "picture.cpp",
         "-o", exe])
    program = out / "test_machine"
    run([cxx, "-std=c++20", *FLAGS, HERE / "test_picture.cpp", THP / "picture.cpp", CPU, "-o", program])
    start(program, exe)


def movies(cxx, out):
    program = out / "test_movie"
    audio = ROOT / "tests" / "audio"
    run([cxx, "-std=c++17", *FLAGS, *CHECKED, "-I", audio, HERE / "test_movie.cpp", audio / "chip.cpp", audio / "drive.cpp",
         *(THP / f"{name}.cpp" for name in ("movie", "picture", "player", "sound")), ROOT / "src/sdk/ax/ring.cpp",
         ROOT / "src/sdk/ax/adpcm.cpp", "-o", program])
    start(program)


PARTS = {"pictures": pictures, "machine": machine, "movies": movies}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", choices=PARTS)
    only = parser.parse_args().only
    with tempfile.TemporaryDirectory(prefix="gxb-thp-") as folder:
        for name, part in PARTS.items():
            if only in (None, name):
                part(os.environ.get("CXX", "clang++"), Path(folder))
                sys.stdout.flush()


if __name__ == "__main__":
    main()
