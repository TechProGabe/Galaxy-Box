#!/usr/bin/env python3
"""Converted models and animations through the game's own J3D classes and DrawBuffer, drawn by the model of the NV2A.

    python3 tests/model/run.py                     needs clang++ (or CXX=...) and tools/petari.py sync
    python3 tests/model/run.py --pictures DIR      also writes what was drawn, as PNG
    python3 tests/model/run.py --only cost         one test; the names are in test_model.cpp
    python3 tests/model/run.py --packs DIR ...     also loads every model of made-up packs (fixtures.py makes them); needs cargo without it

Everything is made up here: files.h writes models and animations as the PC tool converts them, and the made-up packs' own models have
gone through that tool. Petari's J3D is compiled for this computer (64 bits; the headers for files are replaced so that an offset has 32),
next to the GX layer, the driver and tests/nv2a's chip. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import glob
import importlib.util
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
sys.path[:0] = [str(HERE), str(ROOT / "tests" / "nv2a"), str(ROOT / "tools")]
import fixtures  # noqa: E402
import png  # noqa: E402
import setup  # noqa: E402  tools/setup.py


def neighbor(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


layout2d = neighbor(ROOT / "tests" / "layout2d" / "run.py", "layout2d_run")
J3D = PETARI / "libs/JSystem/include/JSystem"


def replaced(folder):
    """Besides layout2d's: structs of files, where the game writes an offset as a pointer, and memory's address for the CPU."""
    layout2d.replaced(folder)
    overlay = json.loads((folder / "overlay.json").read_text(encoding="utf-8"))

    def narrow(match):
        return match.group(0).replace("void* ", "u32 ")

    texts = {
        J3D / "J3DGraphLoader/J3DModelLoader.hpp": lambda t: re.sub(r"struct J3D\w*Block\w*[^{;]*\{.*?\n\};", narrow, t, flags=re.S),
        J3D / "J3DGraphAnimator/J3DAnimation.hpp": lambda t: re.sub(r"struct J3DAnm\w*Data \{.*?\n\};", narrow, t, flags=re.S),
        # Here an address does go into the file. The upper half of all of the test's addresses is the same (game_side.cpp).
        PETARI / "src/JSystem/J3DGraphLoader/J3DAnmLoader.cpp": lambda t: re.sub(r"\(void\*\)\(\(s32\)(indexPtr[01]) \+ \(s32\)", r"(u32)((uintptr_t)\1 + ", t),
        # The game asks whether a pointer is one by its size.
        J3D / "J3DGraphBase/J3DMaterial.hpp": lambda t: t.replace("reinterpret_cast< uintptr_t >(mMaterialAnm) < 0xC0000000 ? mMaterialAnm : nullptr", "mMaterialAnm"),
        J3D / "JKernel/JKRDvdRipper.hpp": lambda t: t.replace("unsigned long", "unsigned int").replace("RAM(long", "RAM(int"),
        ROOT / "include/gxb/mem.h": lambda t: t.replace("(void*)(uintptr_t)(physical | GXB_MEM_CACHED_BASE)", "(void*)(gxb_test_memory + physical)")
        .replace("static inline uint32_t gxb_gpu_address", '#ifdef __cplusplus\nextern "C"\n#else\nextern\n#endif\nuintptr_t gxb_test_memory;\nstatic inline uint32_t gxb_gpu_address'),
    }
    for path, change in texts.items():
        before = path.read_text(encoding="utf-8")
        after = change(before)
        assert after != before, path
        (folder / path.name).write_text(after, encoding="utf-8")
        overlay["roots"].append({"type": "file", "name": str(path), "external-contents": str(folder / path.name)})
    (folder / "overlay.json").write_text(json.dumps(overlay), encoding="utf-8")


def unused_out():
    """Flags that leave out functions nothing calls: they may need the rest of the game."""
    if sys.platform == "darwin":
        return ["-Wl,-dead_strip"]
    # Linux's own linker keeps every function that a checked variable mentions. Ours, which the build has, doesn't.
    return [f"--ld-path={setup.tool_dir(setup.load_pins(), 'llvm') / 'bin' / 'ld.lld'}", "-Wl,--gc-sections"]


def build(cxx, folder, checked, name):
    game = [path for part in ("J3DGraphBase", "J3DGraphLoader", "J3DGraphAnimator") for path in sorted((PETARI / "src/JSystem" / part).glob("*.cpp"))]
    game += [PETARI / "src" / path for path in ("JSystem/JUtility/JUTNameTab.cpp", "JSystem/JMath/JMath.cpp", "JSystem/JMath/JMATrigonometric.cpp",
                                                "Game/System/DrawBuffer.cpp",
                                                "Game/System/ShapePacketUserData.cpp", "Game/Util/ModelUtil.cpp")]
    game += [HERE / "game_side.cpp"]
    host = [HERE / "test_model.cpp", *sorted((ROOT / "src/sdk/model").glob("*.cpp")), ROOT / "tests/nv2a/vp_run.cpp",
            ROOT / "src/nv2a/driver.cpp", ROOT / "src/nv2a/targets.cpp", ROOT / "src/nv2a/tiles.cpp",
            *map(Path, sorted(glob.glob(str(ROOT / "src/sdk/gx/*.cpp")) + glob.glob(str(ROOT / "src/gx/*/*.cpp"))))]
    # Functions that nothing calls may need the rest of the game.
    extra = [*(layout2d.CHECKED if checked else []), "-ffunction-sections", "-fdata-sections"]
    host_flags = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-ffp-contract=off", f"-I{ROOT / 'include'}", f"-I{ROOT / 'src'}",
                  "-ivfsoverlay", str(folder / "overlay.json"), *extra]
    flags = [*layout2d.game_flags(folder), "-fno-sized-deallocation", "-include", str(HERE / "memory.h"), *extra]
    if not checked:
        flags[flags.index("-O1")] = "-O2"
    jobs, objects = [], []
    for source, command in [*((path, [cxx, "-x", "c++", *flags]) for path in game), *((path, [cxx, *host_flags]) for path in host),
                            *((ROOT / "src/math" / path, [cxx, "-x", "c", "-O2", "-ffp-contract=off", *extra]) for path in ("mtx.c", "vec.c"))]:
        objects.append(str(folder / f"{name}{len(objects)}.o"))
        jobs.append([str(part) for part in command] + ["-c", str(source), "-o", objects[-1]])
    layout2d.compile_all(jobs)
    program = str(folder / name)
    result = subprocess.run([cxx, *extra, *unused_out(), *objects, "-o", program], capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode:
        sys.exit("\n".join((result.stdout + result.stderr).splitlines()[:60]))
    return program


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", nargs="+", default=[], help="tests by name")
    parser.add_argument("--pictures", type=Path, help="folder for what was drawn")
    parser.add_argument("--packs", type=Path, nargs="+", help="folders with made-up packs")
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
        converted = folder / "converted"
        if not args.only or "packs" in args.only or "broken" in args.only:
            fixtures.models(args.packs or fixtures.make(folder), converted)
        # The sanitizer's numbers for time mean nothing, so `cost` runs in a program without it.
        for name, checked in (("checked", True), ("fast", False)):
            only = [test for test in args.only if (test == "cost") != checked] or ([] if args.only else [] if checked else ["cost"])
            if args.only and not only:
                continue
            command = [build(cxx, folder, checked, name), "--seed", str(args.seed), "--converted", str(converted),
                       *(["--pictures", str(shots)] if args.pictures and checked else []), *only]
            failed = subprocess.run(command, env=env).returncode
            if args.pictures:
                args.pictures.mkdir(parents=True, exist_ok=True)
                for ppm in shots.glob("*.ppm"):
                    png.convert(ppm, args.pictures / f"{ppm.stem}.png")
            if failed:
                sys.exit("tests/model failed")


if __name__ == "__main__":
    main()
