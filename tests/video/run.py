#!/usr/bin/env python3
"""Tests the frame pacing, the Wii's video interface and the game's main loop on it (S08), for this computer.

    python3 tests/video/run.py                  needs clang++ (or CXX=...) and tools/petari.py sync
    python3 tests/video/run.py --only pacer     one of the two; `pacer` needs no Petari

pacer    which steps a picture gets, over simulated hours, and the choice of the screen mode
loop     src/sdk/vi/vi.cpp against a model of the Wii's; then the game's own frameLoop, MainLoopFramework, JUTVideo and JUTXfb on
         src/port/frame.cpp and frame_skip.cpp, with a made-up screen and GPU in virtual time
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PETARI = ROOT / "third_party" / "petari"
sys.path.insert(0, str(ROOT / "tools"))
import parse_petari  # noqa: E402

CHECKED = ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
GAME = ["src/Game/System/MainLoopFramework.cpp", "src/JSystem/JUtility/JUTVideo.cpp", "src/JSystem/JUtility/JUTXfb.cpp"]


def run(command):
    result = subprocess.run([str(part) for part in command], capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode:
        sys.exit(f"{Path(str(command[0])).name} failed:\n{(result.stdout + result.stderr)[-6000:]}")
    return result.stdout


def pacer(cxx, folder):
    run([cxx, "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", *CHECKED, "-I", ROOT / "include", HERE / "test_pacer.cpp",
         "-o", folder / "pacer"])
    print(run([folder / "pacer"]), end="")


def loop(cxx, folder):
    if not PETARI.exists():
        sys.exit("third_party/petari is missing: run tools/petari.py sync, or --only pacer")
    # The game's flags without the ones for a 32-bit Windows target, as in tests/input/run.py.
    keep = {"-fms-extensions", "-fms-compatibility", "-fno-rtti", "-fno-exceptions", "-fno-math-errno", "-fcheck-new",
            "-fno-threadsafe-statics"}
    drop = {*parse_petari.abi_flags()} - keep | {"-fno-strict-bool"}
    flags = [flag for flag in parse_petari.flags_for() if flag not in drop and flag != "-isystem" and "/lib/clang/" not in flag]
    flags += ["-O1", "-fshort-wchar", "-nostdinc", "-Dstatic_assert(a,b)=", "-ffp-contract=off", f"-I{ROOT / 'src'}", f"-I{folder}",
              *CHECKED, "-fno-sanitize=vptr,function,alignment"]
    # size_t is 32 bits in Petari's headers. These two are replaced for the compiler, not on disk.
    size = folder / "size_t.h"
    size.write_text("#pragma once\ntypedef __SIZE_TYPE__ size_t;\n", encoding="utf-8")
    roots = [{"type": "file", "name": str(PETARI / "libs" / name), "external-contents": str(size)}
             for name in ("MSL_C/include/size_t.h", "MSL_C/include/__internal/__size_t.h")]
    (folder / "overlay.json").write_text(json.dumps({"version": 0, "roots": roots}), encoding="utf-8")
    flags += ["-ivfsoverlay", folder / "overlay.json"]
    # All of GameSystem.cpp would need the whole game. Its loop is one function, taken as it stands.
    text = (PETARI / "src/Game/System/GameSystem.cpp").read_text(encoding="utf-8")
    (folder / "frame_loop.inc").write_text(re.search(r"^void GameSystem::frameLoop\(\) \{\n.*?^\}\n", text, re.S | re.M)[0], encoding="utf-8")
    sources = [HERE / "test_loop.cpp", HERE / "gx_nothing.cpp", ROOT / "src/sdk/vi/vi.cpp", *(PETARI / name for name in GAME)]
    objects = []
    for number, source in enumerate(sources):
        objects.append(folder / f"{number}.o")
        run([cxx, "-x", "c++", *flags, "-c", source, "-o", objects[-1]])
    for name in ("frame", "frame_skip"):
        objects.append(folder / f"{name}.o")
        run([cxx, "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", *CHECKED, "-I", ROOT / "include", "-c", ROOT / f"src/port/{name}.cpp",
             "-o", objects[-1]])
    run([cxx, *CHECKED, *objects, "-o", folder / "loop"])
    print(run([folder / "loop"]), end="")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", choices=["pacer", "loop"])
    args = parser.parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    with tempfile.TemporaryDirectory() as folder:
        for test in (pacer, loop):
            if args.only in (None, test.__name__):
                test(cxx, Path(folder))


if __name__ == "__main__":
    main()
