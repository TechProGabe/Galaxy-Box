#!/usr/bin/env python3
"""Plays made-up movies on the made-up console, through the game's own classes: tests/console/movie.cpp says what is looked at.

  movie.py              about a minute and a half. run.py does the same beside its other runs
  movie.py --out DIR    also saves pictures (PPM) and the sound (sound.raw)

It needs a program that starts the game: GXB_START_GAME=1 python3 tools/build.py. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import play  # noqa: E402


def run(folder, build, pack, out=None):
    """What the program wrote, and the lines of it that say what is wrong."""
    folder = Path(folder) / "movie"
    folder.mkdir()
    cxx = os.environ.get("CXX", "clang++")
    sources = [*sorted((HERE / "xbox").glob("*.cpp")), HERE / "painter.cpp", HERE / "movie.cpp", ROOT / "tests" / "nv2a" / "vp_run.cpp",
               ROOT / "tests" / "audio" / "chip.cpp", *sorted((ROOT / "src" / "gx" / "vp").glob("*.cpp"))]
    flags = [cxx, "-std=c++20", "-O2", "-ffp-contract=off", "-Wall", "-Wextra", "-Werror", "-pthread", "-I", ROOT / "include", "-I", ROOT / "src"]
    objects = [folder / f"{i}.o" for i in range(len(sources))]
    with ThreadPoolExecutor() as pool:
        built = list(pool.map(lambda job: subprocess.run([*flags, "-c", job[0], "-o", job[1]]).returncode, zip(sources, objects)))
    if any(built) or subprocess.run([cxx, "-pthread", *objects, "-o", folder / "movie"]).returncode:
        return "", ["tests/console/movie.cpp doesn't build"]
    result = subprocess.run([folder / "movie", build, pack, *([f"out={out}"] if out else [])], capture_output=True, encoding="utf-8", errors="replace")
    text = result.stdout + result.stderr
    wrong = ["movies: " + line.removeprefix("FAILED: ") for line in text.splitlines() if line.startswith("FAILED: ")]
    return text, wrong or (["movies: the program ended with " + str(result.returncode)] if result.returncode else [])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=ROOT / "build-xbox", help="where default.xbe and default.map are")
    parser.add_argument("--out", type=Path)
    options = parser.parse_args()
    play.check_build(options.build)
    out = options.out.resolve() if options.out else None
    if out:
        out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="gxb-movie-") as folder:
        text, wrong = run(folder, options.build, play.made_up_pack(Path(folder) / "pack", "loud"), out)
    print(text, end="")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
