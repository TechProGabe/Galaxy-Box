#!/usr/bin/env python3
"""Tests of the prep page (card P07).

    python3 tests/web/run.py                 build the page, gxprep and made-up discs, then test the page in Chromium
    python3 tests/web/run.py --big 410       instead: time and peak memory on one made-up disc with that many MB of files.
                                             3300 is a full one; needs 25 GB of disk and 8 GB of memory
    python3 tests/web/run.py --shots DIR     keep a picture of every stage

Needs Rust 1.96.0 with wasm32-unknown-unknown, Node 22, and once: npm ci --prefix tests/web, then
npx --prefix tests/web playwright-core install chromium firefox webkit
"""

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
PREP = ROOT / "prep"
EXE = ".exe" if os.name == "nt" else ""


def run(*command, **more):
    subprocess.run([str(c) for c in command], check=True, **more)


def make_own(folder):
    """A made-up Galaxy-Box, as big a program as the page has to handle and small enough to be quick."""
    program = bytearray(b"made up " * 40_000 + b"!")  # not a whole sector, and not a multiple of three bytes
    program[:4] = b"XBEH"
    (folder / "licenses").mkdir(parents=True)
    (folder / "default.xbe").write_bytes(program)
    (folder / "LOADING.GXM").write_bytes(b"a made-up song" * 700)
    (folder / "default.tbn").write_bytes(b"a picture")
    (folder / "licenses" / "LICENSE.txt").write_bytes(b"")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--big", type=int, metavar="MB")
    parser.add_argument("--shots", type=Path)
    args = parser.parse_args()
    if not (HERE / "node_modules" / "playwright-core").is_dir():
        sys.exit(f"run.py: first run: npm ci --prefix {HERE}")

    with tempfile.TemporaryDirectory(prefix="gxb-web-") as temp:
        temp = Path(temp)
        page, again, discs = temp / "Galaxy-Box Prep.html", temp / "again.html", temp / "discs"
        own = temp / "own"
        make_own(own)
        build = [sys.executable, ROOT / "prep" / "web" / "build.py", "--own", own, "--out"]
        run(*build, page)
        site = temp / "site"
        run(sys.executable, ROOT / "prep" / "web" / "build.py", "--own", own, "--site", site)
        env = {**os.environ, "GXB_WEB_DISCS": str(discs)}
        if args.big:
            env["GXB_WEB_BIG"] = str(args.big)
        # Release: encrypting and hashing a disc is slow without it.
        run("cargo", "build", "--quiet", "--locked", "--release", "-p", "gxprep", cwd=PREP)
        run("cargo", "test", "--quiet", "--locked", "--release", "-p", "gxprep-web", "--test", "discs", cwd=PREP, env=env,
            stdout=subprocess.DEVNULL)
        env = {**os.environ, "GXB_PAGE": str(page), "GXB_DISCS": str(discs), "GXB_OWN": str(own), "GXB_SITE": str(site),
               "GXB_PREP": str(PREP / "target" / "release" / f"gxprep{EXE}")}
        if args.shots:
            args.shots.mkdir(parents=True, exist_ok=True)
            env["GXB_SHOTS"] = str(args.shots.resolve())
        if args.big:
            run("node", HERE / "measure.mjs", env=env)
            return

        # A copy of the sources somewhere else has to give the same page: no path and no leftover gets in.
        copy = temp / "a copy"
        for name in ["prep", "assets", "tests/fixtures/gen"]:  # the last is in the workspace
            shutil.copytree(ROOT / name, copy / name, ignore=shutil.ignore_patterns("target"))
        run(sys.executable, copy / "prep" / "web" / "build.py", "--own", own, "--out", again)
        if page.read_bytes() != again.read_bytes():
            sys.exit("run.py: two builds of the page differ")
        print("Two builds in different folders gave the same page.", flush=True)
        run("node", "--test", HERE / "test_page.mjs", env=env)


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as e:
        sys.exit(e.returncode or 1)
