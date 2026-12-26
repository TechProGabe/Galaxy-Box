#!/usr/bin/env python3
"""Tests the controllers and the synthetic Wii Remote.

    python3 tests/input/run.py                  needs clang++ (or CXX=...) and tools/petari.py sync
    python3 tests/input/run.py --only pad       one of the three; `pad` and `pointer` need no Petari

pad      what src/hw/pad.cpp decides, on made-up controllers
pointer  src/port/pointer.cpp on made-up targets: speed, magnet, jumps between buttons, hiding, player 2
remote   src/sdk/wpad/ read by the game's own classes, and next to the Wii library's KPAD.c, compiled for this computer
"""
import argparse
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
sys.path.insert(0, str(ROOT / "tools"))
import parse_petari  # noqa: E402

CHECKED = ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
GAME = [f"src/Game/System/{name}.cpp" for name in (
    "WPad", "WPadAcceleration", "WPadButton", "WPadHVSwing", "WPadHolder", "WPadInfoChecker", "WPadLeaveWatcher", "WPadPointer",
    "WPadRumble", "WPadRumbleData", "WPadStick", "PauseButtonCheckerInGame")] + ["src/Game/Util/GamePadUtil.cpp"]
# Nintendo's library gets other names, so that it can stand next to ours.
RENAMED = """KPADInit KPADRead KPADReset KPADSetAccParam KPADSetBtnRepeat KPADSetPosParam KPADSetHoriParam KPADSetDistParam
    KPADSetSensorHeight WPADInit WPADGetStatus WPADProbe WPADRead WPADGetDataFormat WPADSetDataFormat WPADGetAccGravityUnit
    WPADSetSamplingCallback WPADIsDpdEnabled WPADControlDpd WPADGetDpdSensitivity WPADGetSensorBarPosition WPADControlMotor
    OSDisableInterrupts OSRestoreInterrupts OSRegisterVersion""".split()


def run(command):
    result = subprocess.run([str(part) for part in command], capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode:
        sys.exit(f"{Path(str(command[0])).name} failed:\n{(result.stdout + result.stderr)[:6000]}")
    return result.stdout


def pad(cxx, folder):
    run([cxx, "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", *CHECKED, "-I", ROOT / "include", HERE / "test_pad.cpp",
         "-o", folder / "pad"])
    print(run([folder / "pad"]), end="")


def pointer(cxx, folder):
    run([cxx, "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", *CHECKED, "-I", ROOT / "include", HERE / "test_pointer.cpp",
         ROOT / "src/port/pointer.cpp", "-o", folder / "pointer"])
    print(run([folder / "pointer"]), end="")


def remote(cxx, folder):
    if not PETARI.exists():
        sys.exit("third_party/petari is missing: run tools/petari.py sync, or --only pad")
    # The game's flags without the ones for a 32-bit Windows target, as in tests/math/test_math.py.
    keep = {"-fms-extensions", "-fms-compatibility", "-fno-rtti", "-fno-exceptions", "-fno-math-errno", "-fcheck-new",
            "-fno-threadsafe-statics"}
    drop = {*parse_petari.abi_flags()} - keep | {"-fno-strict-bool"}
    flags = [flag for flag in parse_petari.flags_for() if flag not in drop and flag != "-isystem" and "/lib/clang/" not in flag]
    flags += ["-O1", "-fshort-wchar", "-nostdinc", "-Dstatic_assert(a,b)=", "-ffp-contract=off", "-DGXB_HOST=1", f"-I{ROOT / 'src'}", *CHECKED,
              "-fno-sanitize=vptr,function,alignment"]
    # size_t is 32 bits in Petari's headers. These two are replaced for the compiler, not on disk.
    size = folder / "size_t.h"
    size.write_text("#pragma once\ntypedef __SIZE_TYPE__ size_t;\n", encoding="utf-8")
    roots = [{"type": "file", "name": str(PETARI / "libs" / name), "external-contents": str(size)}
             for name in ("MSL_C/include/size_t.h", "MSL_C/include/__internal/__size_t.h")]
    (folder / "overlay.json").write_text(json.dumps({"version": 0, "roots": roots}), encoding="utf-8")
    flags += ["-ivfsoverlay", folder / "overlay.json"]
    sources = [HERE / "test_remote.cpp", HERE / "game_parts.cpp", ROOT / "src/sdk/wpad/kpad.cpp", ROOT / "src/sdk/wpad/remote.cpp",
               *(PETARI / name for name in GAME)]
    jobs = [[cxx, "-x", "c++", *flags, "-c", source] for source in sources]
    jobs.append([cxx, "-x", "c++", *flags, *(f"-D{name}=ref_{name}" for name in RENAMED), "-include", "mem.h", "-c", PETARI / "src/RVL_SDK/kpad/KPAD.c"])
    jobs.append([cxx, "-std=c++17", "-O1", *CHECKED, "-I", ROOT / "include", "-c", ROOT / "src/port/pointer.cpp"])
    objects, running = [], []
    for number, job in enumerate(jobs):
        objects.append(folder / f"{number}.o")
        running.append((job, subprocess.Popen([str(part) for part in [*job, "-o", objects[-1]]], stderr=subprocess.PIPE,
                                              encoding="utf-8", errors="replace")))
    for job, process in running:
        errors = process.communicate()[1]
        if process.returncode:
            sys.exit(f"{job[-1]}:\n" + "\n".join(errors.splitlines()[:30]))
    run([cxx, *CHECKED, *objects, "-o", folder / "remote"])
    print(run([folder / "remote"]), end="")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", choices=["pad", "pointer", "remote"])
    args = parser.parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    with tempfile.TemporaryDirectory() as folder:
        for test in (pad, pointer, remote):
            if args.only in (None, test.__name__):
                test(cxx, Path(folder))


if __name__ == "__main__":
    main()
