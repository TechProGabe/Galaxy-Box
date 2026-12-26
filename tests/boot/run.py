#!/usr/bin/env python3
"""Does the program start? default.xbe on the made-up console, from its entry point to its screens. No part of it is replaced.

    python3 tests/boot/run.py            the last build, whichever it is
    python3 tests/boot/run.py --all      makes each kind of build in turn and starts it; the normal one is last and stays

A few seconds for each build that is there. Needs clang++ or another C++20 compiler (set CXX to choose).
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CONSOLE = ROOT / "tests" / "console" / "xbox"
# Each kind of build, and what its log says once its own screen is there. The made-up console has no pack here and no sound chip
KINDS = {
    "GXB_DEVELOPER": "GALAXY.GXP is missing",
    "GXB_GFX_TEST": "test: page 1",
    "GXB_SOUND_TEST": "audio.aram, sound test",
    "GXB_PAD_TEST": "boot steps done",
    "": "boot steps done",
}
PICTURES = 60


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=ROOT / "build-xbox", help="where default.xbe and default.map are")
    parser.add_argument("--all", action="store_true")
    options = parser.parse_args()
    if not options.all and not (options.build / "default.xbe").exists():
        sys.exit(f"no default.xbe in {options.build}. Run tools/build.py")
    failed = []
    with tempfile.TemporaryDirectory(prefix="gxb-boot-") as folder:
        exe = Path(folder) / "test_boot"
        subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++20", "-O2", "-g", "-Wall", "-Wextra", "-Werror", "-pthread",
                        Path(__file__).with_name("test_boot.cpp"), *(CONSOLE / f"{name}.cpp" for name in ("cpu", "machine", "gpu")), "-o", exe], check=True)
        if not options.all:
            sys.exit(subprocess.run([exe, options.build, str(PICTURES), *dict.fromkeys(KINDS.values())]).returncode)
        clean = {name: value for name, value in os.environ.items() if name not in KINDS and name not in ("GXB_START_GAME", "GXB_CACHE_TEST")}
        for kind, end in KINDS.items():
            print(f"{kind or 'the normal build'}:", flush=True)
            made = subprocess.run([sys.executable, ROOT / "tools" / "build.py"], env={**clean, **({kind: "1"} if kind else {})}, capture_output=True,
                                  encoding="utf-8", errors="replace")
            if made.returncode:
                print(made.stdout[-2000:] + made.stderr[-2000:])
            if made.returncode or subprocess.run([exe, ROOT / "build-xbox", str(PICTURES), end]).returncode:
                failed.append(kind or "the normal build")
    if failed:
        sys.exit("these don't start: " + ", ".join(failed))


if __name__ == "__main__":
    main()
