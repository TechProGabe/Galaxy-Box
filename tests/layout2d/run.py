#!/usr/bin/env python3
"""Layouts, animations, fonts and J2D through the game's own classes, drawn by the model of the NV2A.

    python3 tests/layout2d/run.py                     needs clang++ (or CXX=...) and tools/petari.py sync
    python3 tests/layout2d/run.py --pictures DIR      also writes what was drawn, as PNG
    python3 tests/layout2d/run.py --only cost         one test; the names are in test_layout2d.cpp

Everything is made up here: files.h writes layouts, moves, textures and fonts as the PC tool converts them. Petari's nw4r,
J2DGraph and tag files are compiled for this computer (64 bits; two headers are replaced so that u32 has 32), next to the
GX layer, the driver and tests/nv2a's chip. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import glob
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PETARI = ROOT / "third_party" / "petari"
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests" / "nv2a")]
import parse_petari  # noqa: E402
import png  # noqa: E402

# Not `enum`: the game stores a file's numbers as GX's enumerations before anyone looks at them. The GX layer has to cope.
CHECKED = ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-sanitize=vptr,function,alignment,enum"]
# Not these: the ROM font needs the console's, the archive accessor needs the archives (S06), the last needs JKernel.
LEFT_OUT = {"ut_RomFont", "lyt_arcResourceAccessor", "J2DManage"}
GAME = ["src/Game/Screen/CustomTagProcessor.cpp", "src/Game/Screen/ReplaceTagProcessor.cpp",
        "src/Game/Screen/MessageTagSkipTagProcessor.cpp", "src/JSystem/JUtility/JUTTexture.cpp",
        "src/JSystem/JSupport/JSUList.cpp"]


def replaced(folder):
    """Headers whose long is 32 bits on the console. They are replaced for the compiler, not on disk."""
    types = (PETARI / "libs/RVL_SDK/include/revolution/types.h").read_text(encoding="utf-8")
    compat = (ROOT / "include/gxb/compat.h").read_text(encoding="utf-8")
    texts = {
        "size_t.h": "#pragma once\ntypedef __SIZE_TYPE__ size_t;\n",
        "types.h": types.replace("signed long s32", "signed int s32").replace("unsigned long u32", "unsigned int u32"),
        "compat.h": compat.replace("unsigned long __cntlzw(unsigned long", "unsigned int __cntlzw(unsigned int")
                          .replace("long __abs(long", "int __abs(int"),
    }
    for name, text in texts.items():
        (folder / name).write_text(text, encoding="utf-8")
    roots = [{"type": "file", "name": str(PETARI / "libs" / path), "external-contents": str(folder / name)} for path, name in (
        ("MSL_C/include/size_t.h", "size_t.h"), ("MSL_C/include/__internal/__size_t.h", "size_t.h"),
        ("RVL_SDK/include/revolution/types.h", "types.h"))]
    (folder / "overlay.json").write_text(json.dumps({"version": 0, "roots": roots}), encoding="utf-8")


def game_flags(folder):
    # The game's flags without the ones for a 32-bit Windows target, as in tests/input/run.py.
    keep = {"-fms-extensions", "-fms-compatibility", "-fno-rtti", "-fno-exceptions", "-fno-math-errno", "-fcheck-new",
            "-fno-threadsafe-statics"}
    drop = {*parse_petari.abi_flags()} - keep | {"-fno-strict-bool"}
    flags = [flag for flag in parse_petari.flags_for() if flag not in drop and flag != "-isystem" and "/lib/clang/" not in flag]
    flags = [str(folder / "compat.h") if flag.endswith("gxb/compat.h") else flag for flag in flags]
    return [*flags, "-O1", "-fshort-wchar", "-nostdinc", "-Dstatic_assert(...)=", "-ffp-contract=off", "-DGXB_HOST=1", f"-I{ROOT / 'src'}",
            "-ivfsoverlay", str(folder / "overlay.json")]


def more_for(path, checked):
    # The text writer fetches the character after the last one before it looks for the end, and doesn't use it. The picture tag
    # prints one character that lies on the stack, so there is nothing after it. Everything else stays checked.
    return ["-mllvm", "-asan-stack=0"] if checked and path.name == "CustomTagProcessor.cpp" else []


def compile_all(jobs):
    running, limit = [], os.cpu_count() or 4
    failed = []

    def wait():
        job, process = running.pop(0)
        errors = process.communicate()[1]
        if process.returncode:
            failed.append(f"{job[-3]}:\n" + "\n".join(errors.splitlines()[:20]))

    for job in jobs:
        if len(running) == limit:
            wait()
        running.append((job, subprocess.Popen(job, stderr=subprocess.PIPE, encoding="utf-8", errors="replace")))
    while running:
        wait()
    if failed:
        sys.exit("\n".join(failed[:3]))


def build(cxx, folder, checked, name):
    game = [path for part in ("nw4r/lyt", "nw4r/ut", "nw4r/math", "JSystem/J2DGraph")
            for path in sorted((PETARI / "src" / part).glob("*.cpp")) if path.stem not in LEFT_OUT]
    game += [PETARI / path for path in GAME] + sorted((ROOT / "src/sdk/layout").glob("*.cpp")) + [HERE / "game_side.cpp"]
    host = [HERE / "test_layout2d.cpp", ROOT / "src/port/prompts.cpp", ROOT / "tests/nv2a/vp_run.cpp", ROOT / "src/nv2a/driver.cpp", ROOT / "src/nv2a/targets.cpp",
            ROOT / "src/nv2a/tiles.cpp", *map(Path, sorted(glob.glob(str(ROOT / "src/sdk/gx/*.cpp")) + glob.glob(str(ROOT / "src/gx/*/*.cpp"))))]
    extra = CHECKED if checked else []
    host_flags = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-ffp-contract=off", f"-I{ROOT / 'include'}", f"-I{ROOT / 'src'}", *extra]
    flags = [*game_flags(folder), *extra]
    if not checked:
        flags[flags.index("-O1")] = "-O2"
    jobs, objects = [], []
    for source, command in [*((path, [cxx, "-x", "c++", *flags, *more_for(path, checked)]) for path in game), *((path, [cxx, *host_flags, *(["-include", HERE / "prompts_memory.h"] if path.name == "prompts.cpp" else [])]) for path in host),
                            *((ROOT / "src/math" / path, [cxx, "-x", "c", "-O2", "-ffp-contract=off", *extra]) for path in ("mtx.c", "vec.c"))]:
        objects.append(str(folder / f"{name}{len(objects)}.o"))
        jobs.append([str(part) for part in command] + ["-c", str(source), "-o", objects[-1]])
    compile_all(jobs)
    program = str(folder / name)
    result = subprocess.run([cxx, *extra, *objects, "-o", program], capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode:
        sys.exit("\n".join((result.stdout + result.stderr).splitlines()[:40]))
    return program


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", nargs="+", default=[], help="tests by name")
    parser.add_argument("--pictures", type=Path, help="folder for what was drawn")
    parser.add_argument("--seed", type=int, default=1)
    args = parser.parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    if not (PETARI / "src").exists():
        sys.exit("third_party/petari is missing: run tools/petari.py sync")
    env = {"ASAN_OPTIONS": "symbolize=0:detect_leaks=0", **os.environ}
    with tempfile.TemporaryDirectory() as temporary:
        folder = Path(temporary)
        replaced(folder)
        shots = folder / "pictures"
        shots.mkdir()
        # The sanitizer's numbers for time mean nothing, so `cost` runs in a program without it.
        for name, checked in (("checked", True), ("fast", False)):
            only = [test for test in args.only if (test == "cost") != checked] or ([] if args.only else [] if checked else ["cost"])
            if args.only and not only:
                continue
            command = [build(cxx, folder, checked, name), "--seed", str(args.seed), *(["--pictures", str(shots)] if args.pictures and checked else []), *only]
            failed = subprocess.run(command, env=env).returncode
            if args.pictures:
                args.pictures.mkdir(parents=True, exist_ok=True)
                for ppm in shots.glob("*.ppm"):
                    png.convert(ppm, args.pictures / f"{ppm.stem}.png")
            if failed:
                sys.exit("tests/layout2d failed")


if __name__ == "__main__":
    main()
