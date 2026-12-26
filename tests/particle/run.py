#!/usr/bin/env python3
"""Particle effects through the game's own JParticle classes, drawn by the model of the NV2A.

    python3 tests/particle/run.py                     needs clang++ (or CXX=...) and tools/petari.py sync
    python3 tests/particle/run.py --pictures DIR      also writes what was drawn, as PNG
    python3 tests/particle/run.py --only cost         one test; the names are in test_particle.cpp
    python3 tests/particle/run.py --seed 7 --random 200

Everything is made up here: effects.h writes .jpc files as the PC tool converts them. The pictures to compare with come from a
program of their own: JParticle and Overwrite.cpp as Petari has them, without our patches, on wii_gx.cpp, a small GX that draws in
software by the Wii's rules. Both play scenes.h with the same numbers. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import glob
import importlib.util
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PETARI = ROOT / "third_party" / "petari"
sys.path[:0] = [str(ROOT / "tests" / "nv2a")]
import png  # noqa: E402

spec = importlib.util.spec_from_file_location("layout2d_run", ROOT / "tests" / "layout2d" / "run.py")
layout2d = importlib.util.module_from_spec(spec)
spec.loader.exec_module(layout2d)

JPA = "src/JSystem/JParticle"
OVERWRITE = "src/Game/System/Overwrite.cpp"
REST = ["src/JSystem/JUtility/JUTTexture.cpp", "src/JSystem/JSupport/JSUList.cpp", "src/JSystem/JMath/JMATrigonometric.cpp",
        "src/JSystem/JMath/JMath.cpp"]
# Angles go round by dropping what doesn't fit 16 bits, on the Wii and with the console's cvttss2si alike. And a
# texture's yes or no is a byte of the file, handed on without a look.
CHECKED = [*layout2d.CHECKED, "-fno-sanitize=float-cast-overflow,bool"]
# The reference is Petari's code as it is, but a division by 0 must not depend on the machine: x86 stops, ARM goes on with 0.
REFERENCE = ["-fsanitize=integer-divide-by-zero", "-fno-sanitize-recover=all"]
# Where effects do divide by 0. The PowerPC goes on with 0 (-1 below zero), which is what JPAMath.hpp's gxb_divide gives
DIVISIONS = {
    "JPADynamicsBlock": [(r"\(s16\)\(\((work->mVolumeEmitIdx << 16)\) / (work->mEmitCount)\)", r"(s16)gxb_divide(\1, \2)", 1),
                         (r"(work->mVolumeX \* 0x8000) / \((work->mDivNumber - 1)\)", r"gxb_divide(\1, \2)", 1),
                         (r"(work->mVolumeAngleNum \* 0x10000) / \((work->mVolumeAngleMax - 1)\)", r"gxb_divide(\1, \2)", 1)],
    "JPABaseShape": [(r"\btick / (maxFrm|keyNum)\b", r"gxb_divide(tick, \1)", 4), (r"\btick % (maxFrm|keyNum)\b", r"gxb_modulo(tick, \1)", 7)],
    "JPAKeyBlock": [(r"\(\(int\)p1 / v1\)", r"gxb_divide((int)p1, v1)", 1)],
}


def change(text, pattern, to, count):
    text, found = re.subn(pattern, to, text, flags=re.M | re.S)
    if found != count:
        sys.exit(f"Petari's code has changed: {pattern}")
    return text


def original(path):
    result = subprocess.run(["git", "-C", str(PETARI), "show", f"HEAD:{path}"], capture_output=True)
    if result.returncode:
        sys.exit(f"{path} isn't in Petari's commit")
    return result.stdout.decode("utf-8")


def sources(folder):
    """JParticle twice, as Petari has it and with our patches; and what Overwrite.cpp has of it. Copies, because lists of functions
    have 8 bytes for each one here."""
    lists = {}
    for kind in ("old", "new"):
        (folder / kind).mkdir()
        lists[kind] = []
        for path in sorted((PETARI / JPA).glob("*.cpp")):
            text = original(f"{JPA}/{path.name}") if kind == "old" else path.read_text(encoding="utf-8")
            if path.stem == "JPAResource":
                text = change(text, r"(JKRAllocFromHeap\(heap, \w+) \* 4, 4\)", r"\1 * sizeof(void*), 8)", 7)
            if path.stem == "JPABaseShape":         # a width over 255 starts at 0 again on the Wii; ARM would stop at 255
                text = change(text, r"\(u8\)\((ptcl->mParticleScaleX|25\.0f)", r"(u8)(s32)(\1", 4)
            for pattern, to, count in DIVISIONS.get(path.stem, []) if kind == "old" else []:
                text = change(text, pattern, to, count)
            lists[kind].append(folder / kind / path.name)
            lists[kind][-1].write_text(text, encoding="utf-8")
        # Overwrite.cpp: the start, then JParticle's part
        text = (PETARI / OVERWRITE).read_text(encoding="utf-8")
        text = change(text, r"^#include <(?:JSystem/(?!JParticle)|revolution/sc|cstdarg)[^>]*>\n|^#include \"Game/System/[^\n]*\n", "", 27)
        text = change(text, r"^namespace \{\n    const u8 sUnitMask.*?(?=^namespace \{\n(?:(?!^\};?).)*?noLoadPrj)", "", 1)
        text = change(text, r"^void JKRAramPiece::startDMA.*", "", 1)
        lists[kind].append(folder / kind / "Overwrite.cpp")
        lists[kind][-1].write_text(text, encoding="utf-8")
    return lists


def build(cxx, folder, name, jparticle, chip, checked):
    extra = CHECKED if checked else [] if chip else REFERENCE
    flags = [*layout2d.game_flags(folder), *extra]
    if not chip:
        flags.append("-DGXB_EFFECTS_AS_ON_THE_WII")
    if not checked:
        flags[flags.index("-O1")] = "-O2"
    host_flags = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-ffp-contract=off", f"-I{ROOT / 'include'}", f"-I{ROOT / 'src'}", *extra]
    game = [*jparticle, *(PETARI / path for path in REST), HERE / "game_side.cpp"]
    if chip:
        game += [*sorted((ROOT / "src/sdk/particle").glob("*.cpp")), ROOT / "src/sdk/layout/tpl.cpp"]
        host = [HERE / "test_particle.cpp", ROOT / "tests/nv2a/vp_run.cpp",
                *(path for path in (ROOT / f"src/nv2a/{name}.cpp" for name in ("driver", "copy", "targets", "tiles")) if path.exists()),
                *sorted(glob.glob(str(ROOT / "src/sdk/gx/*.cpp")) + glob.glob(str(ROOT / "src/gx/*/*.cpp")))]
    else:
        host = [HERE / "wii_gx.cpp"]
    jobs, objects = [], []
    for source, command in [*((path, [cxx, "-x", "c++", *flags]) for path in game), *((path, [cxx, *host_flags]) for path in host),
                            *((ROOT / "src/math" / path, [cxx, "-x", "c", "-O2", "-ffp-contract=off", *extra]) for path in ("mtx.c", "vec.c"))]:
        objects.append(str(folder / f"{name}{len(objects)}.o"))
        jobs.append([str(part) for part in command] + ["-c", str(source), "-o", objects[-1]])
    layout2d.compile_all(jobs)
    program = str(folder / name)
    result = subprocess.run([cxx, *extra, *objects, "-o", program], capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode:
        sys.exit("\n".join((result.stdout + result.stderr).splitlines()[:60]))
    return program


def ended(result):
    """How a program that failed ended, in words"""
    if result.returncode < 0:
        try:
            return f"signal {signal.Signals(-result.returncode).name}"
        except ValueError:
            return f"signal {-result.returncode}"
    return f"code {result.returncode}"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", nargs="+", default=[], help="tests by name")
    parser.add_argument("--pictures", type=Path, help="folder for what was drawn")
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--random", type=int, default=30, help="how many effects made by chance")
    args = parser.parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    if not (PETARI / "src").exists():
        sys.exit("third_party/petari is missing: run tools/petari.py sync")
    env = {"ASAN_OPTIONS": "symbolize=0:detect_leaks=0", **os.environ}
    same = ["--seed", str(args.seed), "--random", str(args.random)]
    with tempfile.TemporaryDirectory() as temporary:
        folder = Path(temporary)
        layout2d.replaced(folder)
        lists = sources(folder)
        shots = folder / "pictures"
        shots.mkdir()
        # The sanitizer's numbers for time mean nothing, so `cost` runs in a program without it.
        for name, checked in (("checked", True), ("fast", False)):
            only = [test for test in args.only if (test == "cost") != checked] or ([] if args.only else [] if checked else ["cost"])
            if args.only and not only:
                continue
            if checked and (not only or {"scenes", "random"} & set(only)):
                wii = build(cxx, folder, "wii", lists["old"], False, False)
                result = subprocess.run([wii, *same, "--out", str(shots)])
                if result.returncode:
                    sys.exit(f"tests/particle: the original code on wii_gx.cpp failed: {ended(result)}")
            program = build(cxx, folder, name, lists["new"], True, checked)
            command = [program, *same, "--wanted", str(shots), *(["--pictures", str(shots)] if args.pictures and checked else []), *only]
            result = subprocess.run(command, env=env)
            if args.pictures:
                args.pictures.mkdir(parents=True, exist_ok=True)
                for ppm in shots.glob("*.ppm"):
                    png.convert(ppm, args.pictures / f"{ppm.stem}.png")
            if result.returncode:
                sys.exit(f"tests/particle failed: {ended(result)}")


if __name__ == "__main__":
    main()
