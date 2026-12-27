#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Tests the settings file (U02) and the options screen (U03), for this computer.

    python3 tests/options/run.py            about a minute; needs clang++ (or CXX=...)
    python3 tests/options/run.py --quick    fewer power cuts

settings   src/port/settings.cpp on the made-up FATX drive of tests/nand/: every value there and back, files damaged at every
           byte and cut at every length, and the power going at every step of a save
menu       src/port/options/ driven by scripted pads through every row and value, and what it draws: inside the TV-safe
           borders of 640x480. Once with today's rows and once with all of them
stages     the list of stages of developer builds, src/port/stage_list*.cpp, with a made-up game behind it
All with address and undefined-behaviour checks.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
OPTIONS = ["menu", "hold", "draw", "words", "apply"]
FLAGS = ["-std=c++17", "-O2", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
         "-DGXB_SETTINGS_TEST=1", '-DGXB_TITLE_ID_TEXT="47580001"', f"-I{ROOT / 'include'}", f"-I{ROOT / 'src'}",
         f"-I{ROOT / 'tests' / 'nand'}"]
ENVIRONMENT = {**os.environ, "ASAN_OPTIONS": "symbolize=0:detect_leaks=0", "UBSAN_OPTIONS": "symbolize=0"}


def run(command):
    result = subprocess.run([str(part) for part in command], capture_output=True, encoding="utf-8", errors="replace",
                            env=ENVIRONMENT, timeout=900)
    if result.returncode:
        sys.exit(f"{Path(str(command[0])).name} failed:\n{(result.stdout + result.stderr)[-6000:]}")
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--quick", action="store_true")
    parser.add_argument("--screens", type=Path, help="a folder for pictures of the screen (PPM) from each build of the menu, in each language")
    args = parser.parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++") or sys.exit("clang++ is missing: set CXX")
    with tempfile.TemporaryDirectory() as temporary:
        folder = Path(temporary)
        settings = ROOT / "src" / "port" / "settings.cpp"
        run([cxx, *FLAGS, HERE / "test_settings.cpp", settings, ROOT / "tests" / "nand" / "fatx.cpp", "-o", folder / "settings"])
        print(run([folder / "settings", *(["quick"] if args.quick else [])]), end="")
        shaders = [ROOT / "src" / "port" / "shaders.cpp", ROOT / "src" / "sdk" / "gx" / "shader_list.cpp"]
        run([cxx, *FLAGS, HERE / "test_shaders.cpp", *shaders, ROOT / "tests" / "nand" / "fatx.cpp", "-o", folder / "shaders"])
        print(run([folder / "shaders", *(["quick"] if args.quick else [])]), end="")
        stages = [ROOT / "src" / "port" / f"{name}.cpp" for name in ("stage_list", "stage_list_draw")]
        run([cxx, *FLAGS, "-DGXB_DEVELOPER=1", "-DGXB_HOST=1", HERE / "test_stages.cpp", *stages, "-o", folder / "stages"])
        print(run([folder / "stages"]), end="")
        for name, extra in (("menu", []), ("menu_all", ["-DGXB_OPTIONS_ALL_ROWS"])):
            sources = [HERE / "test_menu.cpp", settings, ROOT / "src" / "port" / "language.cpp", *(ROOT / "src" / "port" / "options" / f"{n}.cpp" for n in OPTIONS)]
            run([cxx, *FLAGS, *extra, *sources, "-o", folder / name])
            picture = [args.screens.resolve() / name] if args.screens else []
            if args.screens:
                args.screens.mkdir(parents=True, exist_ok=True)
            print(run([folder / name, *picture]), end="")


if __name__ == "__main__":
    main()
