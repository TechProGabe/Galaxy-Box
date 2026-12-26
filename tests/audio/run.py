#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests the sound: the chip's voices and the game's own sound system on top of them, on a model of the chip.

    python3 tests/audio/run.py                  needs clang++ (or CXX=...)
    python3 tests/audio/run.py --only voices    one part

voices   units, loops and the choice of voices in gxb/audio_core.h
game     the game's sequencer, banks and channels, and src/sdk/ax/ below them, with made-up music
streams  the game's streamed music, with a model of the hard disk
samples  which waves are in memory, with the game's own scheme for each scene and more than fits
effects  the reverb, the Remote's speaker, and phrases and small tables with damage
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
WARNINGS = ["-Wall", "-Wextra", "-Werror", "-Wshadow"]


def run(command, **options):
    result = subprocess.run([str(part) for part in command], capture_output=True, encoding="utf-8", errors="replace", **options)
    if result.returncode:
        lines = (result.stdout + result.stderr).splitlines()
        missing = [line for line in lines if "referenced from" in line or "undefined reference" in line]  # of a long story of a linker
        sys.exit(f"{Path(str(command[0])).name} failed:\n" + "\n".join(missing or lines[:80] + lines[80:][-14:]))
    return result.stdout


def environment():
    # The game's heaps are calloc here, and the game gives back with delete[] what it took from them. Only Linux compares the two.
    return dict(os.environ, ASAN_OPTIONS="symbolize=0:detect_leaks=0:alloc_dealloc_mismatch=0")


def voices(cxx, out):
    program = out / "test_voices"
    run([cxx, "-std=c++17", "-O2", *CHECKED, *WARNINGS, "-I", ROOT / "include", "-I", ROOT / "src",
         HERE / "test_voices.cpp", HERE / "chip.cpp", "-o", program])
    print(run([program], env=environment()), end="")


# Petari's, compiled for this computer. The rest of JAudio2 is about files, 3D sound and effects.
GAME = ["JASAiCtrl", "JASBNKParser", "JASBank", "JASBasicBank", "JASBasicInst", "JASBasicWaveBank", "JASCalc", "JASCallback",
        "JASChannel", "JASCmdStack", "JASDSPChannel", "JASDSPInterface", "JASDriverIF", "JASDrumSet", "JASHeapCtrl", "JASInstRand",
        "JASInstSense", "JASLfo", "JASOscillator", "JASProbe", "JASRegisterParam", "JASReport", "JASSeqCtrl", "JASSeqParser", "JASSeqReader",
        "JASSimpleWaveBank", "JASSoundParams", "JASTrack", "JASTrackPort", "JASWSParser", "JASWaveArcLoader"]
GAME = [*(f"src/JSystem/JAudio2/{name}.cpp" for name in GAME), "src/JSystem/JSupport/JSUList.cpp", "src/JSystem/JGadget/linklist.cpp",
        "src/JSystem/JMath/JMATrigonometric.cpp", "src/JSystem/JMath/random.cpp", "src/Game/AudioLib/OverwriteJAudio.cpp",
        "src/Game/AudioLib/AudSceneMgr.cpp", "src/Game/AudioLib/AudEffector.cpp",
        *(f"src/Game/Speaker/Spk{name}.cpp" for name in ("Data", "MixingBuffer", "Sound", "SpeakerCtrl", "System", "Table", "Wave")),
        *(f"src/Game/RhythmLib/{name}.cpp" for name in ("AudChordInfo", "AudMeChannelMgr", "AudMeSeqCtrl", "AudMeSeqParser", "AudMeSeqReader", "AudMeTrack",
                                                        "AudMeTrackCallback"))]
# What only works with 4-byte pointers, and isn't what is tested here: the compiler gets a changed copy.
WIDER = {
    "libs/MSL_C/include/size_t.h": None,
    "libs/MSL_C/include/__internal/__size_t.h": None,
    "libs/RVL_SDK/include/revolution/types.h": [("signed long s32", "signed int s32"), ("unsigned long u32", "unsigned int u32")],
    "libs/JSystem/include/JSystem/JKernel/JKRDvdRipper.hpp": [("unsigned long", "unsigned int"), ("(long, ", "(int, ")],
    "libs/JSystem/include/JSystem/JAudio2/JASTrack.hpp": [("-0x248", "-TEST_NODE")],
    "src/JSystem/JAudio2/JASTrack.cpp": [(", 0x18)", ", sizeof(JASOscillator::Data))")],
    "include/Game/RhythmLib/AudMeTrack.hpp": [("-384", "-TEST_PHRASE_NODE")],
    "src/Game/Speaker/SpkTable.cpp": [("+= (s32)pRes", "+= (long)pRes"), ("(s32)pRes", "(char*)pRes")],
    "src/Game/Speaker/SpkWave.cpp": [("(u32)mResource", "(char*)mResource")],
}


def game_flags(out):
    """The game's flags without the ones for a 32-bit Windows target, and with 32-bit u32 and a size_t of this computer."""
    keep = {"-fms-extensions", "-fms-compatibility", "-fno-rtti", "-fno-exceptions", "-fno-math-errno", "-fcheck-new", "-fno-threadsafe-statics"}
    drop = {*parse_petari.abi_flags()} - keep | {"-fno-strict-bool"}
    flags = [flag for flag in parse_petari.flags_for() if flag not in drop and flag != "-isystem" and "/lib/clang/" not in flag]
    compat = (ROOT / "include/gxb/compat.h").read_text(encoding="utf-8")
    changed = compat.replace("unsigned long __cntlzw(unsigned long", "unsigned int __cntlzw(unsigned int").replace("long __abs(long", "int __abs(int")
    if changed == compat:
        sys.exit("compat.h has changed")
    (out / "compat.h").write_text(changed, encoding="utf-8")
    roots = []
    for index, (path, changes) in enumerate(WIDER.items()):
        text = (PETARI / path).read_text(encoding="utf-8") if changes else "#pragma once\ntypedef __SIZE_TYPE__ size_t;\n"
        for old, new in changes or []:
            if old not in text:
                sys.exit(f"{path} has changed: no {old!r}")
            text = text.replace(old, new)
        (out / f"wider{index}").write_text(text, encoding="utf-8")
        roots.append({"type": "file", "name": str(PETARI / path), "external-contents": str(out / f"wider{index}")})
    (out / "overlay.json").write_text(json.dumps({"version": 0, "roots": roots}), encoding="utf-8")
    flags = [str(out / "compat.h") if flag.endswith("gxb/compat.h") else flag for flag in flags]
    return [*flags, "-O1", "-fshort-wchar", "-nostdinc", "-Dstatic_assert(...)=", "-ffp-contract=off", "-w", "-DGXB_HOST=1", "-DTEST_NODE=792", "-DTEST_PHRASE_NODE=552", f"-I{HERE}", f"-I{ROOT / 'src'}",
            "-ivfsoverlay", out / "overlay.json"]


def compile_all(jobs):
    running, failed = [], []

    def wait():
        name, process = running.pop(0)
        errors = process.communicate()[1]
        if process.returncode:
            failed.append(f"{name}:\n" + "\n".join(errors.splitlines()[:12]))

    for job in jobs:
        if len(running) == (os.cpu_count() or 4):
            wait()
        running.append((job[-3], subprocess.Popen([str(part) for part in job], stderr=subprocess.PIPE, encoding="utf-8", errors="replace")))
    while running:
        wait()
    if failed:
        sys.exit("\n".join(failed[:3]))


def build_game(cxx, out, checked):
    # Not alignment and enum: the game takes both from files as they come. Not function: its callbacks are cast. Not null: it takes
    # the address of a member of nothing. Reading there still ends the test.
    # Not float-cast-overflow: a pitch too high for 16 bits is cut off, on x86 as on the PowerPC.
    extra = [*CHECKED, "-fno-sanitize=vptr,function,alignment,enum,null,float-cast-overflow"] if checked else []
    sources = [*(PETARI / name for name in GAME), HERE / "game_side.cpp", *(path for path in sorted((ROOT / "src/sdk/ax").glob("*.cpp")) if path.name != "host_audio.cpp"),
               ROOT / "src/sdk/thp/movie.cpp", ROOT / "src/sdk/thp/sound.cpp"]
    tests = [HERE / f"test_{name}.cpp" for name in ("game", "stream", "waves", "effects")]
    ours = [*tests, HERE / "chip.cpp", HERE / "drive.cpp"]
    flags, jobs, objects = game_flags(out), [], []
    for source in (*sources, *ours):
        command = [cxx, "-std=c++17", "-O2", *WARNINGS, "-I", ROOT / "include", "-I", ROOT / "src"] if source in ours else [cxx, "-x", "c++", *flags]
        objects.append(out / f"game{checked}{len(objects)}.o")
        jobs.append([*command, *extra, "-c", source, "-o", objects[-1]])
    compile_all(jobs)
    shared = objects[:len(sources)] + objects[len(sources) + len(tests):]
    for test, made in zip(tests, objects[len(sources):]):
        run([cxx, *extra, *shared, made, "-o", out / f"{test.stem}{checked}"])
    built.add(checked)


built = set()


def game(cxx, out, name="test_game"):
    if not (PETARI / "src").exists():
        sys.exit("third_party/petari is missing: run tools/petari.py sync")
    for checked in (1, 0):
        if checked not in built:
            build_game(cxx, out, checked)
    print(run([out / f"{name}1"], env=environment()), end="")
    print(run([out / f"{name}0", "long"]), end="")


def streams(cxx, out):
    game(cxx, out, "test_stream")


def samples(cxx, out):
    game(cxx, out, "test_waves")


def effects(cxx, out):
    game(cxx, out, "test_effects")


PARTS = {"voices": voices, "game": game, "streams": streams, "samples": samples, "effects": effects}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", choices=PARTS)
    args = parser.parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++") or sys.exit("needs clang++, or CXX=<compiler>")
    with tempfile.TemporaryDirectory() as folder:
        for name, part in PARTS.items():
            if args.only in (None, name):
                part(cxx, Path(folder))
                print(f"{name}: ok")


if __name__ == "__main__":
    main()
