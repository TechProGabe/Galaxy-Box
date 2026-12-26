#!/usr/bin/env python3
"""The game's water, drawn by its own code and by our patched code, and compared with each other and with GX in software.

    python3 tests/fx/water/run.py                  needs clang++ (or CXX=...) and tools/petari.py sync
    python3 tests/fx/water/run.py --only bowl      some scenes; the names are in test_water.cpp
    python3 tests/fx/water/run.py --pictures DIR   also writes what was drawn, as PNG

tests/fx/run.py runs it too. No game data. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import concurrent.futures
import glob
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
PETARI = ROOT / "third_party" / "petari"
sys.path[:0] = [str(ROOT / "tests" / "model"), str(ROOT / "tests" / "nv2a")]
import png  # noqa: E402
import run as model  # noqa: E402  tests/model/run.py
layout2d = model.layout2d

# Everything that has a patch of ours for water. The first program gets these as Petari has them.
WATER = [*("Map/" + name for name in ("OceanBowl", "OceanBowlPoint", "OceanBowlBloomDrawer", "OceanSphere", "OceanSpherePoint", "OceanRing", "OceanRingDrawer",
                                      "OceanRingBloomDrawer", "OceanRingPipe", "OceanRingPipeInside", "OceanRingPipeOutside", "WaterPoint", "WaterRoad",
                                      "WhirlPoolAccelerator", "WaterPlant")), "MapObj/WhirlPool", "Player/MarineSnow"]
GAME = [*WATER, "Map/WaterInfo", "Screen/WaterCameraFilter", "Screen/CaptureScreenDirector", "Screen/ScreenAlphaCapture", "Util/DrawUtil", "Util/DirectDraw",
        "Util/MathUtil", "Util/MtxUtil", "NameObj/NameObjAdaptor"]


def show(path):
    result = subprocess.run(["git", "-C", str(PETARI), "show", f"HEAD:{path}"], capture_output=True)
    return None if result.returncode else result.stdout.decode("utf-8")


def original(folder):
    """The water's sources and headers without patches."""
    overlay = json.loads((folder / "overlay.json").read_text(encoding="utf-8"))
    out = folder / "original"
    out.mkdir()
    for name in WATER:
        for path in (f"src/Game/{name}.cpp", f"include/Game/{name}.hpp"):
            text = show(path)
            if text is None:
                continue
            (out / Path(path).name).write_text(text, encoding="utf-8")
            overlay["roots"].append({"type": "file", "name": str(PETARI / path), "external-contents": str(out / Path(path).name)})
    (out / "overlay.json").write_text(json.dumps(overlay), encoding="utf-8")


def build(cxx, folder, first, checked):
    wii = first and (ROOT / "tests/misc/wii.h").exists()
    game = [PETARI / "src/Game" / f"{path}.cpp" for path in GAME]
    game += [PETARI / "src/JSystem/JUtility/JUTTexture.cpp", PETARI / "src/JSystem/JMath/JMATrigonometric.cpp", PETARI / "src/JSystem/JMath/JMath.cpp", HERE / "game_water.cpp"]
    layer = [*map(Path, sorted(glob.glob(str(ROOT / "src/sdk/gx/*.cpp")) + glob.glob(str(ROOT / "src/gx/*/*.cpp"))))]
    host = [HERE / "test_water.cpp", HERE.parent / "scene.cpp", *sorted((ROOT / "src/fx").rglob("*.cpp")), ROOT / "tests/nv2a/vp_run.cpp",
            *(ROOT / "src/nv2a" / f"{n}.cpp" for n in ("driver", "targets", "tiles")), *layer]
    extra = [*(layout2d.CHECKED if checked else []), "-ffunction-sections", "-fdata-sections"]
    host_flags = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-Wno-unused-function", "-ffp-contract=off", f"-I{ROOT / 'include'}", f"-I{ROOT / 'src'}",
                  f"-I{ROOT / 'src/gx/tev'}", "-ivfsoverlay", str(folder / "overlay.json"), *(["-DWATER_ORIGINAL"] if first else []), *extra]
    flags = [*layout2d.game_flags(folder), "-fno-sized-deallocation", "-include", str(ROOT / "tests/model/memory.h"), *extra]
    if checked:                         # a normal of 1 becomes 32768; and a corner beside the camera lies far outside the screen
        flags.append("-fno-sanitize=float-cast-overflow")
        host_flags.append("-fno-sanitize=float-cast-overflow")
    if first:
        flags[flags.index(str(folder / "overlay.json"))] = str(folder / "original/overlay.json")
    if not checked:
        flags[flags.index("-O1")] = "-O2"
    name = f"water{first:d}{checked:d}"
    jobs, objects = [], []
    for source, command in [*((path, [cxx, "-x", "c++", *flags, *(["-DgetRandom=not_this_one"] if path.stem == "MathUtil" else [])]) for path in game),
                            *((path, [cxx, *host_flags, *(["-Ddraw=layer_draw"] if wii and path.name == "draw.cpp" and path in layer else [])]) for path in host),
                            *((ROOT / "src/math" / path, [cxx, "-x", "c", "-O2", "-ffp-contract=off", *extra]) for path in ("mtx.c", "vec.c"))]:
        objects.append(str(folder / f"{name}_{len(objects)}.o"))
        jobs.append([str(part) for part in command] + ["-c", str(source), "-o", objects[-1]])
    layout2d.compile_all(jobs)
    program = str(folder / name)
    # What the game's classes do besides drawing (riding a road, sounds) is missing: calling it stops the test.
    missing = ["-Wl,-undefined,dynamic_lookup"] if sys.platform == "darwin" else ["-Wl,--unresolved-symbols=ignore-all", "-no-pie"]
    result = subprocess.run([cxx, *extra, *model.unused_out(), *missing, *objects, "-o", program], capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode:
        sys.exit("\n".join((result.stdout + result.stderr).splitlines()[:80]))
    return program


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", nargs="+", default=[], help="scenes by name")
    parser.add_argument("--pictures", type=Path, help="folder for what was drawn")
    parser.add_argument("--cpu", action="store_true", help="count the CPU's instructions, without sanitizers and pictures")
    parser.add_argument("--keep", type=Path, help="folder that keeps the two programs, for a debugger")
    args = parser.parse_args(arguments)
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    env = {"ASAN_OPTIONS": "symbolize=0:detect_leaks=0", **os.environ}
    with tempfile.TemporaryDirectory() as temporary:
        folder = Path(temporary)
        model.replaced(folder)
        original(folder)
        shots = folder / "pictures"
        shots.mkdir()
        programs = [build(cxx, folder, first, not args.cpu) for first in (True, False)]
        if args.keep:
            args.keep.mkdir(parents=True, exist_ok=True)
            for program in programs:
                shutil.copy(program, args.keep)
        names = args.only or subprocess.run([programs[0], "--list"], capture_output=True, encoding="utf-8", env=env, check=True).stdout.split()

        def one(name):
            text, code = "", 0
            for program in programs:
                command = [program, "--folder", str(folder), *(["--blind"] if args.cpu else []), *(["--pictures", str(shots)] if args.pictures else []), name]
                result = subprocess.run(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")
                if result.returncode < 0:
                    result.stdout += f"  stopped by signal {-result.returncode}\n"
                text, code = text + (result.stdout if not text else result.stdout.partition("\n")[2]), code or result.returncode
            return text, code

        failed = False
        with concurrent.futures.ThreadPoolExecutor(1 if args.cpu else os.cpu_count() or 4) as pool:
            for text, code in pool.map(one, names):
                print(text, end="", flush=True)
                failed |= code != 0
        if args.pictures:
            args.pictures.mkdir(parents=True, exist_ok=True)
            for ppm in shots.glob("*.ppm"):
                png.convert(ppm, args.pictures / f"{ppm.stem}.png")
        if failed:
            sys.exit("tests/fx/water failed")


if __name__ == "__main__":
    main()
