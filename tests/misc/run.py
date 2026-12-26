#!/usr/bin/env python3
"""Bent pictures, fur, normal maps, haze and mirrors through the game's own classes, drawn by the model of the NV2A.

    python3 tests/misc/run.py                     needs clang++ (or CXX=...) and tools/petari.py sync
    python3 tests/misc/run.py --pictures DIR      also writes what was drawn and what GX would draw, as PNG
    python3 tests/misc/run.py --only cost         one test; the names are in test_misc.cpp
    python3 tests/misc/run.py --seed 7

Everything is made up here. The pictures to compare with come from wii.h: GX in software, which gets every draw that the game makes,
with the same registers, before the layer does. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import glob
import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PETARI = ROOT / "third_party" / "petari"

spec = importlib.util.spec_from_file_location("model_run", ROOT / "tests" / "model" / "run.py")
model = importlib.util.module_from_spec(spec)
spec.loader.exec_module(model)
layout2d, png = model.layout2d, model.png

GAME = ["Game/LiveActor/MaterialCtrl.cpp", "Game/LiveActor/MirrorCamera.cpp", "Game/MapObj/NormalMapBase.cpp", "Game/Player/MarioActorSpecialDraw.cpp", "Game/Util/FurCtrl.cpp", "Game/Util/FurDrawer.cpp", "Game/Util/FurMulti.cpp", "Game/Util/FurShader.cpp", "Game/Util/MathUtil.cpp",
        "Game/Util/MtxUtil.cpp", "Game/Util/DirectDraw.cpp", "Game/Util/DrawUtil.cpp", "Game/System/ResourceInfo.cpp", "JSystem/JUtility/JUTTexture.cpp",
        "JSystem/JUtility/JUTPalette.cpp"]


def build(cxx, folder, checked, name):
    game = [path for part in ("J3DGraphBase", "J3DGraphLoader", "J3DGraphAnimator") for path in sorted((PETARI / "src/JSystem" / part).glob("*.cpp"))]
    game += [PETARI / "src" / path for path in ("JSystem/JUtility/JUTNameTab.cpp", "JSystem/JMath/JMath.cpp", "JSystem/JMath/JMATrigonometric.cpp",
                                                "Game/System/DrawBuffer.cpp", "Game/System/ShapePacketUserData.cpp", "Game/Util/ModelUtil.cpp", *GAME)]
    game += [ROOT / "tests/model/game_side.cpp", *HERE.glob("game_*.cpp")]
    layer = [*map(Path, sorted(glob.glob(str(ROOT / "src/sdk/gx/*.cpp")) + glob.glob(str(ROOT / "src/gx/*/*.cpp"))))]
    host = [HERE / "test_misc.cpp", *sorted((ROOT / "src/fx/misc").glob("*.cpp")), *sorted((ROOT / "src/sdk/model").glob("*.cpp")), ROOT / "tests/nv2a/vp_run.cpp",
            ROOT / "src/nv2a/driver.cpp", ROOT / "src/nv2a/targets.cpp", ROOT / "src/nv2a/tiles.cpp", *layer]
    extra = [*(layout2d.CHECKED if checked else []), "-ffunction-sections", "-fdata-sections"]
    host_flags = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-Wno-unused-function", "-ffp-contract=off", f"-I{ROOT / 'include'}", f"-I{ROOT / 'src'}", f"-I{ROOT / 'src/gx/tev'}",
                  "-ivfsoverlay", str(folder / "overlay.json"), *extra]
    flags = [*layout2d.game_flags(folder), "-fno-sized-deallocation", "-include", str(ROOT / "tests/model/memory.h"), *extra]
    if not checked:
        flags[flags.index("-O1")] = "-O2"
    jobs, objects = [], []
    for source, command in [*((path, [cxx, "-x", "c++", *flags, *(["-include", HERE / "longs.h"] if path.name == "MarioActorSpecialDraw.cpp" else [])]) for path in game),
                            *((path, [cxx, *host_flags, *(["-Ddraw=layer_draw"] if path.name == "draw.cpp" and path in layer else [])]) for path in host),
                            *((ROOT / "src/math" / path, [cxx, "-x", "c", "-O2", "-ffp-contract=off", *extra]) for path in ("mtx.c", "vec.c"))]:
        objects.append(str(folder / f"{name}{len(objects)}.o"))
        jobs.append([str(part) for part in command] + ["-c", str(source), "-o", objects[-1]])
    layout2d.compile_all(jobs)
    program = str(folder / name)
    result = subprocess.run([cxx, *extra, *model.unused_out(), *objects, "-o", program], capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode:
        sys.exit("\n".join((result.stdout + result.stderr).splitlines()[:60]))
    return program


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", nargs="+", default=[], help="tests by name")
    parser.add_argument("--pictures", type=Path, help="folder for what was drawn")
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--random", type=int, default=60, help="how many indirect states made by chance")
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
        # The sanitizer's numbers for time mean nothing, so `cost` runs in a program without it.
        for name, checked in (("checked", True), ("fast", False)):
            only = [test for test in args.only if (test == "cost") != checked] or ([] if args.only else [] if checked else ["cost"])
            if args.only and not only:
                continue
            command = [build(cxx, folder, checked, name), "--seed", str(args.seed), "--random", str(args.random),
                       *(["--pictures", str(shots)] if args.pictures and checked else []), *only]
            failed = subprocess.run(command, env=env).returncode
            if args.pictures:
                args.pictures.mkdir(parents=True, exist_ok=True)
                for ppm in shots.glob("*.ppm"):
                    png.convert(ppm, args.pictures / f"{ppm.stem}.png")
            if failed:
                sys.exit("tests/misc failed")


if __name__ == "__main__":
    main()
