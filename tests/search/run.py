#!/usr/bin/env python3
"""Searches by name that were made faster (O14, O15) give the answers they gave before.

    python3 tests/search/run.py            needs clang++ (or CXX=...) and tools/petari.py sync

Petari's own files, as they are in its commit ("old") and with our patches ("new"), are asked the same questions: every string in the
game's source, pieces and changed copies of the tables' names, and names made by chance. And the Remote's acceleration gets the same samples in
both. The sounds' names are a made-up table. The animations are Mario's own, without what is in his files. Nothing here comes from the game's files. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import importlib.util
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
sys.path[:0] = [str(ROOT / "tests" / "layout2d"), str(ROOT / "tools")]
import sjis  # noqa: E402
from run import CHECKED, game_flags, replaced  # noqa: E402

spec = importlib.util.spec_from_file_location("model_run", ROOT / "tests" / "model" / "run.py")
model = importlib.util.module_from_spec(spec)
spec.loader.exec_module(model)

ASKED = ("Game/MapObj/StageEffectDataTable.cpp", "Game/AreaObj/AreaObjContainer.cpp", "Game/System/WPadAcceleration.cpp",
         "Game/AudioLib/AudSoundNameConverter.cpp")
RENAMED = ("StageEffect", "AreaObjContainer", "getAreaObjContainer", "WPadAcceleration", "AudSoundNameConverter", "AudSoundNameData")
# "Is this animation running?": here the headers changed too, so the old side has a folder with the old ones
MOTION = ("Game/Util/HashUtil.cpp", "Game/System/ResourceInfo.cpp", "Game/Animation/XanimeResource.cpp", "Game/Animation/XanimePlayer.cpp", "Game/Player/MarioModule.cpp")
MOTION_HEADERS = ("Game/Animation/XanimePlayer.hpp", "Game/Player/MarioModule.hpp", "Game/Player/MarioActor.hpp")
MOTION_RENAMED = ("HashSortTable", "ResFileInfo", "ResTable", "XanimeResourceTable", "XanimeGroupInfo", "XanimePlayer", "XanimeFrameCtrl", "MarioModule",
                  "MarioModule_FORCE_EMIT_STRING", "getHashCode", "getHashCodeLower", "marioAnimeTable", "marioAnimeAuxTable", "marioAnimeOfsTable", "luigiAnimeSwapTable",
                  "singleAnimeTable", "doubleAnimeTable", "tripleAnimeTable", "quadAnimeTable")
ASKED_FOR = re.compile(r'sAnimationRun\(("(?:[^"\\\n]|\\.)*")')
STRING = re.compile(r'(?<![\w\'])"((?:[^"\\\n]|\\.)*)"')


def original(path):
    result = subprocess.run(["git", "-C", str(PETARI), "show", f"HEAD:{path}"], capture_output=True)
    if result.returncode:
        sys.exit(f"{path} isn't in Petari's commit")
    return result.stdout.decode("utf-8")


def strings():
    """All strings of the game's source without escapes, each once."""
    found = set()
    for path in sorted((PETARI / "src").rglob("*.cpp")):
        found.update(text for text in STRING.findall(path.read_text(encoding="utf-8", errors="replace")) if "\\" not in text)
    return sorted(found)


def motion(folder):
    """The files of the animations, with their names in the game's own bytes."""
    def write(path, text):
        path.parent.mkdir(parents=True, exist_ok=True)
        text = text.replace('#include "Game/Util.hpp"', '#include "Game/Util/HashUtil.hpp"')  # all of them don't compile for 64 bits
        path.write_text(sjis.convert(text)[0], encoding="utf-8")

    for path in MOTION:
        # clang refuses to jump over this one
        write(folder / f"old_{Path(path).name}", original(f"src/{path}").replace("s32 groupIndex = getGroupIndex(pArg);", "static s32 groupIndex; groupIndex = getGroupIndex(pArg);"))
        write(folder / f"new_{Path(path).name}", (PETARI / "src" / path).read_text(encoding="utf-8"))
    for path in MOTION_HEADERS:
        write(folder / "old" / path, original(f"include/{path}"))
    for side in ("old", "new"):
        path = "Game/Player/MarioAnimatorData.hpp"
        write(folder / side / path, (PETARI / "include" / path).read_text(encoding="utf-8"))
    names = {name for path in sorted((PETARI / "src").rglob("*.cpp")) for name in ASKED_FOR.findall(path.read_text(encoding="utf-8", errors="replace"))}
    if len(names) < 50:
        sys.exit("the game's source doesn't ask for animations by name any more?")
    write(folder / "literals.inc", "".join(f"LITERAL({name})\n" for name in sorted(names)))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    if not (PETARI / "src").exists():
        sys.exit("third_party/petari is missing: run tools/petari.py sync")
    with tempfile.TemporaryDirectory(prefix="gxb-search-") as name:
        folder = Path(name)
        replaced(folder)
        # The Japanese names as the game has them
        (folder / "strings.txt").write_bytes(b"\n".join(text.encode("cp932", "replace") for text in strings()) + b"\n")
        for path in ASKED:
            for side, text in (("old", original(f"src/{path}")), ("new", (PETARI / "src" / path).read_text(encoding="utf-8"))):
                # No functions that make managers: they need the rest of the game
                (folder / f"{side}_{Path(path).name}").write_text(re.sub(r"createManager< \w+ >,", "nullptr,", text), encoding="utf-8")
        motion(folder)
        flags = [*game_flags(folder), *CHECKED, "-fno-access-control", "-ffunction-sections", "-fdata-sections", f"-I{folder}", f"-I{HERE}"]
        objects, jobs = [], []
        for side, more in (("old", [f"-D{word}=Old{word}" for word in RENAMED]), ("new", [])):
            objects.append(folder / f"{side}.o")
            jobs.append([cxx, "-x", "c++", *flags, *more, f"-DSIDE_{side.upper()}=1", "-c", HERE / f"side_{side}.cpp", "-o", objects[-1]])
            objects.append(folder / f"motion_{side}.o")
            named = [f"-D{word}=Old{word}" for word in MOTION_RENAMED] if side == "old" else ["-DSIDE_NEW=1"]
            jobs.append([cxx, "-x", "c++", f"-I{folder / side}", *flags, *named, "-c", HERE / f"motion_{side}.cpp", "-o", objects[-1]])
        objects.append(folder / "test.o")
        jobs.append([cxx, "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", *CHECKED, "-I", ROOT / "include", "-c", HERE / "test_search.cpp", "-o", objects[-1]])
        objects.append(folder / "vec.o")
        jobs.append([cxx, "-x", "c", "-O2", "-ffp-contract=off", *CHECKED, "-c", ROOT / "src" / "math" / "vec.c", "-o", objects[-1]])
        jobs.append([cxx, *CHECKED, *model.unused_out(), *objects, "-o", folder / "search"])
        for job in jobs:
            result = subprocess.run([str(part) for part in job], capture_output=True, encoding="utf-8", errors="replace")
            if result.returncode:
                sys.exit((result.stdout + result.stderr)[:6000])
        done = subprocess.run([str(folder / "search"), str(folder / "strings.txt")], env={"ASAN_OPTIONS": "symbolize=0:detect_leaks=0", **os.environ})
        if done.returncode:
            sys.exit("tests/search failed")


if __name__ == "__main__":
    main()
