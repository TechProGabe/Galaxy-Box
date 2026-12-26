#!/usr/bin/env python3
"""Effects over the whole picture and shadows: the game's own classes on made-up scenes, drawn by a model of the graphics chip and
compared with plain loops that follow GX's rules.

    python3 tests/fx/run.py                     needs clang++ (or CXX=...) and tools/petari.py sync
    python3 tests/fx/run.py --only bloom        some tests; the names are at the end of test_*.cpp
    python3 tests/fx/water/run.py               only the water, which has a program of its own
    python3 tests/fx/run.py --pictures DIR      also writes what was drawn, as PNG

Prints what each effect costs the chip in passes, pixels and texture reads, and an estimate of its time from those. No game data.
SPDX-License-Identifier: GPL-3.0-or-later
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
sys.path[:0] = [str(ROOT / "tests" / "model"), str(ROOT / "tests" / "nv2a")]
import png  # noqa: E402
import run as model  # noqa: E402  tests/model/run.py
layout2d = model.layout2d

GAME = [*("Screen/%s.cpp" % name for name in ("BloomEffect", "BloomEffectSimple", "ScreenBlurEffect", "DepthOfFieldBlur", "ScreenAlphaCapture",
                                              "ImageEffectResource", "ImageEffectLocalUtil", "ImageEffectBase", "CopyFilterNegater")),
        "Util/DrawUtil.cpp", "Util/DirectDraw.cpp", "Util/MathUtil.cpp", "Util/MtxUtil.cpp", "NameObj/NameObjAdaptor.cpp",
        *("LiveActor/%s.cpp" % name for name in ("ShadowController", "ShadowDrawer", "ShadowVolumeDrawer", "ShadowVolumeModel", "ShadowVolumeBox",
                                                 "ShadowVolumeCylinder", "ShadowVolumeSphere", "ShadowVolumeOvalPole", "ShadowVolumeLine", "VolumeModelDrawer")),
        "Player/MarioShadow.cpp"]


def build(cxx, folder):
    game = [PETARI / "src/Game" / path for path in GAME]
    game += [*sorted((PETARI / "src/JSystem/J2DGraph").glob("J2D*.cpp")), PETARI / "src/JSystem/JUtility/JUTTexture.cpp",
             PETARI / "src/JSystem/JMath/JMATrigonometric.cpp", PETARI / "src/JSystem/JSupport/JSUList.cpp",
             *sorted((PETARI / "src/JSystem/J3DGraphBase").glob("*.cpp")), HERE / "game_side.cpp"]
    game = [path for path in game if path.stem not in layout2d.LEFT_OUT]
    host = [HERE / "scene.cpp", *sorted(HERE.glob("test_*.cpp")), *sorted((ROOT / "src/fx").rglob("*.cpp")), ROOT / "tests/nv2a/vp_run.cpp", *(ROOT / "src/nv2a" / f"{n}.cpp" for n in ("driver", "targets", "tiles")),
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
    program = str(folder / "test_fx")
    result = subprocess.run([cxx, *extra, *model.unused_out(), *objects, "-o", program], capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode:
        sys.exit("\n".join((result.stdout + result.stderr).splitlines()[:60]))
    return program


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", nargs="+", default=[], help="tests by name")
    parser.add_argument("--pictures", type=Path, help="folder for what was drawn")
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
        program = build(cxx, folder)
        names = args.only or subprocess.run([program, "--list"], capture_output=True, encoding="utf-8", env=env, check=True).stdout.split()

        def one(name):
            command = [program, *(["--pictures", str(shots)] if args.pictures else []), name]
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
            sys.exit("tests/fx failed")
    if not args.only:
        water = [sys.executable, str(HERE / "water/run.py"), *(["--pictures", str(args.pictures)] if args.pictures else [])]
        if subprocess.run(water).returncode:
            sys.exit(1)
    print("all passed")


if __name__ == "__main__":
    main()
