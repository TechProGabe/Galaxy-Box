#!/usr/bin/env python3
"""Screen copies, and memory the GPU may still read: the pool against a slow reference, and the game's own effects.

    python3 tests/targets/run.py                     needs clang++ (or CXX=...) and tools/petari.py sync
    python3 tests/targets/run.py --only pause blur   some tests; the names are in test_targets.cpp
    python3 tests/targets/run.py --pictures DIR      also writes what was drawn, as PNG
    python3 tests/targets/run.py --seed N --count N  other random runs, or more of them

The game's classes that copy the screen are compiled for this computer (as in tests/model) next to the GX layer, the driver and
tests/nv2a's chip. No game data. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import concurrent.futures
import glob
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PETARI = ROOT / "third_party" / "petari"
sys.path[:0] = [str(ROOT / "tests" / "model"), str(ROOT / "tests" / "nv2a"), str(ROOT / "tools")]
import png  # noqa: E402
import run as model  # noqa: E402  tests/model/run.py
import setup  # noqa: E402  tools/setup.py
layout2d = model.layout2d

GAME = [*("Screen/%s.cpp" % name for name in ("CaptureScreenDirector", "ScreenPreserver", "ScreenAlphaCapture", "FullScreenBlur", "BloomEffect",
                                              "BloomEffectSimple", "ScreenBlurEffect", "ImageEffectResource", "ImageEffectLocalUtil",
                                              "ImageEffectBase", "CopyFilterNegater")), "Util/DrawUtil.cpp", "Util/DirectDraw.cpp",
        "NameObj/NameObjAdaptor.cpp"]


def build(cxx, folder):
    game = [PETARI / "src/Game" / path for path in GAME]
    game += [*sorted((PETARI / "src/JSystem/J2DGraph").glob("J2D*.cpp")), PETARI / "src/JSystem/JUtility/JUTTexture.cpp",
             PETARI / "src/JSystem/JMath/JMATrigonometric.cpp", PETARI / "src/JSystem/JSupport/JSUList.cpp",
             *sorted((PETARI / "src/JSystem/J3DGraphBase").glob("*.cpp")), HERE / "game_side.cpp"]
    game = [path for path in game if path.stem not in layout2d.LEFT_OUT]
    host = [HERE / "test_targets.cpp", ROOT / "tests/nv2a/vp_run.cpp", *(ROOT / "src/nv2a" / f"{n}.cpp" for n in ("driver", "targets", "tiles")),
            *map(Path, sorted(glob.glob(str(ROOT / "src/sdk/gx/*.cpp")) + glob.glob(str(ROOT / "src/gx/*/*.cpp"))))]
    extra = [*layout2d.CHECKED, "-ffunction-sections", "-fdata-sections"]     # functions that nothing calls may need the rest of the game
    host_flags = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-ffp-contract=off", f"-I{ROOT / 'include'}", f"-I{ROOT / 'src'}", *extra]
    flags = [*layout2d.game_flags(folder), "-fno-sized-deallocation", "-include", str(ROOT / "tests/model/memory.h"), *extra]
    jobs, objects = [], []
    for source, command in [*((path, [cxx, "-x", "c++", *flags]) for path in game), *((path, [cxx, *host_flags]) for path in host),
                            *((ROOT / "src/math" / path, [cxx, "-x", "c", "-O2", "-ffp-contract=off", *extra]) for path in ("mtx.c", "vec.c"))]:
        objects.append(str(folder / f"{len(objects)}.o"))
        jobs.append([str(part) for part in command] + ["-c", str(source), "-o", objects[-1]])
    layout2d.compile_all(jobs)
    program = str(folder / "test_targets")
    # Linux's own linker keeps every function that a checked variable mentions, used or not. Ours, which the build has, doesn't.
    lld = setup.tool_dir(setup.load_pins(), "llvm") / "bin" / "ld.lld"
    strip = ["-Wl,-dead_strip"] if sys.platform == "darwin" else [f"--ld-path={lld}", "-Wl,--gc-sections"]
    result = subprocess.run([cxx, *extra, *strip, *objects, "-o", program], capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode:
        sys.exit("\n".join((result.stdout + result.stderr).splitlines()[:60]))
    return program


def build_free(cxx, folder):
    """test_free.cpp: no game in it, but threads."""
    sources = [HERE / "test_free.cpp", ROOT / "src/hw/gpu_free.cpp", *(ROOT / "src/nv2a" / f"{n}.cpp" for n in ("driver", "targets", "tiles")),
               *map(Path, sorted(glob.glob(str(ROOT / "src/sdk/gx/*.cpp")) + glob.glob(str(ROOT / "src/gx/*/*.cpp"))))]
    objects = [str(folder / f"free{i}.o") for i in range(len(sources))]
    flags = ["-std=c++17", "-O1", "-Wall", "-Wextra", "-ffp-contract=off", f"-I{ROOT / 'include'}", f"-I{ROOT / 'src'}", *layout2d.CHECKED]
    layout2d.compile_all([[cxx, *flags, "-c", str(source), "-o", o] for source, o in zip(sources, objects)])
    program = str(folder / "test_free")
    subprocess.run([cxx, *layout2d.CHECKED, "-pthread", *objects, "-o", program], check=True)
    return program


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", nargs="+", default=[], help="tests by name")
    parser.add_argument("--pictures", type=Path, help="folder for what was drawn")
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--count", type=int, default=1)
    args = parser.parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    if not (PETARI / "src").exists():
        sys.exit("third_party/petari is missing: run tools/petari.py sync")
    env = {"ASAN_OPTIONS": "symbolize=0:detect_leaks=0", **os.environ}
    with tempfile.TemporaryDirectory() as temporary:
        folder = Path(temporary)
        model.replaced(folder)
        shots = folder / "pictures"
        shots.mkdir()
        free = build_free(cxx, folder) if not args.only or "free" in args.only else None
        rest = [name for name in args.only if name != "free"]
        program = build(cxx, folder) if rest or not args.only else None
        names = args.only or ["free"] + subprocess.run([program, "--list"], capture_output=True, encoding="utf-8", env=env, check=True).stdout.split()

        def one(name):
            if name == "free":
                result = subprocess.run([free, str(args.seed)], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")
                result.stdout = "free\n" + result.stdout
                return result
            command = [program, "--seed", str(args.seed), "--count", str(args.count), *(["--pictures", str(shots)] if args.pictures else []), name]
            return subprocess.run(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")

        failed = False
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 4) as pool:     # a process each: they draw whole screens slowly
            for result in pool.map(one, names):
                print(result.stdout, end="", flush=True)
                failed |= result.returncode != 0
        if args.pictures:
            args.pictures.mkdir(parents=True, exist_ok=True)
            for ppm in shots.glob("*.ppm"):
                png.convert(ppm, args.pictures / f"{ppm.stem}.png")
        if failed:
            sys.exit("tests/targets failed")
    print("all passed")


if __name__ == "__main__":
    main()
