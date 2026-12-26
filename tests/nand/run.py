#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Tests the saves.

    python3 tests/nand/run.py                about a minute; needs clang++ (or CXX=...) and, for the second, tools/petari.py sync
    python3 tests/nand/run.py --only store   one of the two; `store` needs no Petari
    python3 tests/nand/run.py --quick        a tenth of the power cuts

store    src/sdk/nand/store.cpp on a made-up FATX drive (fatx.h) that loses power at every single step, tears, loses and reorders
         what wasn't flushed, runs full, fails and rots. Plain with everything, then with address and undefined-behaviour checks
game     the game's own NANDManager and save classes with S04's threads and src/sdk/nand/ on that drive: every message, trying
         again, leaving in the middle. Plain, with address checks and with thread checks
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
SDK = PETARI / "libs/RVL_SDK/include"
sys.path.insert(0, str(ROOT / "tools"))
import parse_petari  # noqa: E402

ADDRESS = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-sanitize=vptr,function,alignment"]
KINDS = {"plain": [], "address": ADDRESS, "thread": ["-fsanitize=thread"]}
# Reports without names: macOS's atos can hang while it looks them up.
ENVIRONMENT = {**os.environ, "ASAN_OPTIONS": "symbolize=0:detect_leaks=0", "UBSAN_OPTIONS": "symbolize=0",
               "TSAN_OPTIONS": "halt_on_error=1:symbolize=0"}
OURS = ["-std=c++17", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-fshort-wchar", "-DGXB_HOST=1", "-pthread", f"-I{ROOT / 'include'}",
        f"-I{ROOT / 'src'}", f"-I{HERE}"]
GAME = [f"src/Game/System/{name}.cpp" for name in (
    "NANDManager", "NANDManagerThread", "OSThreadWrapper", "SaveDataHandler", "SaveDataFileAccessor", "NANDErrorSequence",
    "SaveDataHandleSequence", "NerveExecutor", "UserFile")]
GAME += [f"src/Game/LiveActor/{name}.cpp" for name in ("Nerve", "ActorStateBase", "ActorStateKeeper", "Spine")]
GAME += ["src/Game/Util/NerveUtil.cpp"]


def run(command, folder=None, seconds=900):
    try:
        result = subprocess.run([str(part) for part in command], capture_output=True, encoding="utf-8", errors="replace", cwd=folder,
                                env=ENVIRONMENT, timeout=seconds)
    except subprocess.TimeoutExpired:
        sys.exit(f"{Path(str(command[0])).name} stands still")
    if result.returncode:
        sys.exit(f"{Path(str(command[0])).name} failed:\n{(result.stdout + result.stderr)[:6000]}")
    return result.stdout


def compile_all(jobs):
    """Pairs of a command and its object, as many at once as there are processors."""
    waiting, running = list(jobs), []
    while waiting or running:
        while waiting and len(running) < (os.cpu_count() or 4):
            command, target = waiting.pop(0)
            running.append((command, subprocess.Popen([str(part) for part in [*command, "-o", target]], stderr=subprocess.PIPE,
                                                      encoding="utf-8", errors="replace")))
        command, process = running.pop(0)
        errors = process.communicate()[1]
        if process.returncode:
            sys.exit(f"{command[-1]}:\n" + "\n".join(errors.splitlines()[:30]))


def store(cxx, folder, quick):
    title = re.search(r"GXB_TITLE_ID (\w+)", (ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))[1]
    if f'GXB_TITLE_ID_TEXT "{title}"' not in (ROOT / "src/sdk/nand/store.h").read_text(encoding="utf-8"):
        sys.exit("store.h has another title ID than CMakeLists.txt")
    maker = ROOT / "src/sdk/nand/save_image.py"
    run([sys.executable, maker, "--check"])
    run([sys.executable, maker, "--xbx", folder])
    sources = [HERE / "test_store.cpp", HERE / "fatx.cpp", ROOT / "src/sdk/nand/store.cpp"]
    run([cxx, *OURS, "-O2", *sources, "-o", folder / "store"])
    run([cxx, *OURS, *ADDRESS, *sources, "-o", folder / "store_address"])
    print(run([folder / "store", "all", 10 if quick else 1], folder), end="")
    run([folder / "store_address", "all", 37], folder)
    print("store with address and undefined-behaviour checks: fine")


def game(cxx, folder, quick):
    if not PETARI.exists():
        sys.exit("third_party/petari is missing: run tools/petari.py sync, or --only store")
    # The game's flags without the ones for a 32-bit Windows target, as in tests/input/run.py.
    keep = {"-fms-extensions", "-fms-compatibility", "-fno-rtti", "-fno-exceptions", "-fno-math-errno", "-fcheck-new",
            "-fno-threadsafe-statics"}
    drop = {*parse_petari.abi_flags()} - keep | {"-fno-strict-bool"}
    flags = [flag for flag in parse_petari.flags_for() if flag not in drop and flag != "-isystem" and "/lib/clang/" not in flag]
    flags += ["-O1", "-g", "-fshort-wchar", "-nostdinc", "-Dstatic_assert(a,b)=", "-ffp-contract=off", "-DGXB_HOST=1", f"-I{ROOT / 'src'}", f"-I{HERE}"]
    # The save's structures are made of u32, which is `long`: 64 bits here. And size_t is 32 bits in Petari's headers. Both are
    # replaced for the compiler, not on disk.
    types = SDK / "revolution/types.h"
    text = types.read_text(encoding="utf-8")
    changed = text.replace("typedef signed long s32;", "typedef signed int s32;").replace("typedef unsigned long u32;", "typedef unsigned int u32;")
    if changed.count("int s32;") != 1 or changed.count("int u32;") != 1:
        sys.exit("types.h has changed")
    (folder / "types.h").write_text(changed, encoding="utf-8")
    # Linux's math.h declares some of the intrinsics too, in another way. Our files don't use them.
    ours, count = re.subn(r"^\w+ __(?:frsqrte|cntlzw|abs|fabsf|fabs)\(.*\);\n", "", changed, flags=re.M)
    if count != 5:
        sys.exit("types.h has changed")
    (folder / "types_ours.h").write_text(ours, encoding="utf-8")
    (folder / "size_t.h").write_text("#pragma once\ntypedef __SIZE_TYPE__ size_t;\n", encoding="utf-8")
    replaced = {types: "types.h", PETARI / "libs/MSL_C/include/size_t.h": "size_t.h", PETARI / "libs/MSL_C/include/__internal/__size_t.h": "size_t.h"}
    overlays = {}
    for who, files in (("game", replaced), ("ours", {**replaced, types: "types_ours.h"})):
        roots = [{"type": "file", "name": str(path), "external-contents": str(folder / name)} for path, name in files.items()]
        (folder / f"{who}.json").write_text(json.dumps({"version": 0, "roots": roots}), encoding="utf-8")
        overlays[who] = ["-ivfsoverlay", folder / f"{who}.json"]
    host = [*OURS, *overlays["ours"], "--system-header-prefix=revolution/", f"-I{SDK}"]
    like_game = [HERE / "game_parts.cpp", *(PETARI / name for name in GAME), *(ROOT / f"src/sdk/nand/{name}.cpp" for name in ("nand", "store", "text"))]
    like_host = [HERE / "test_game.cpp", HERE / "fatx.cpp", *(ROOT / f"src/sdk/os/{name}.cpp" for name in ("sched", "sync", "alarm", "time", "kernel_posix"))]
    jobs, objects = [], {}
    for kind, extra in KINDS.items():
        objects[kind] = []
        for base, sources in ((["-x", "c++", *flags, *overlays["game"]], like_game), (host, like_host)):
            for source in sources:
                objects[kind].append(folder / f"{kind}_{source.stem}.o")
                developer = ["-DGXB_DEVELOPER=1"] if source.stem == "nand" else []  # for gxb_save_off(); nothing else in it differs
                jobs.append(([cxx, *base, *extra, *developer, "-c", source], objects[kind][-1]))
    compile_all(jobs)
    for kind, extra in KINDS.items():
        program = folder / f"game_{kind}"
        # The game brings its own operator new. On Linux the thread checker has one too, in a library of its own. clang++ always
        # links it (clang 18 ignores -fno-sanitize-link-c++-runtime there), clang doesn't.
        ours = ["--driver-mode=gcc", "-lstdc++", "-lm"] if kind == "thread" and sys.platform == "linux" else []
        run([cxx, *extra, *objects[kind], *ours, "-pthread", "-o", program])
        # 1 and 2: how a thread loses the CPU on this computer, see kernel_posix.cpp. The thread sanitizer can't stand the signals
        # of 1. In 2 two of the game's threads run at the same time for a moment, which its own flag for "done"
        # (NANDRequestInfo::_40) isn't made for, and the console's one processor never does.
        for mode in ((0,) if quick or kind == "thread" else (0, 1, 2)):
            out = run([program, mode])
            print(f"{kind}, mode {mode}: " + out.strip().replace("\n", "; "))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", choices=["store", "game"])
    parser.add_argument("--quick", action="store_true")
    parser.add_argument("--keep", type=Path, help="leave the programs in this folder")
    args = parser.parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    with tempfile.TemporaryDirectory() as temporary:
        folder = args.keep or Path(temporary)
        folder.mkdir(parents=True, exist_ok=True)
        for test in (store, game):
            if args.only in (None, test.__name__):
                test(cxx, folder, args.quick)


if __name__ == "__main__":
    main()
