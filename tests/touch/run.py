#!/usr/bin/env python3
"""Who touches whom: our loops over sensors and collision parts find what Petari's find.

    python3 tests/touch/run.py            needs clang++ (or CXX=...) and tools/petari.py sync

SensorHitChecker.cpp and CollisionCategorizedKeeper.cpp, as they are in Petari's commit ("old") and with our patches and src/port/sensor_hits.cpp
("new"), get the same made-up sensors and parts. Nothing here comes from the game's files. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tests" / "layout2d"))
from run import CHECKED, game_flags, replaced  # noqa: E402

spec = importlib.util.spec_from_file_location("search_run", ROOT / "tests" / "search" / "run.py")
search = importlib.util.module_from_spec(spec)
spec.loader.exec_module(search)

FILES = ("Game/LiveActor/SensorHitChecker.cpp", "Game/Map/CollisionCategorizedKeeper.cpp")
RENAMED = ("SensorHitChecker", "CollisionCategorizedKeeper")


def main():
    argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter).parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    if not (search.PETARI / "src").exists():
        sys.exit("third_party/petari is missing: run tools/petari.py sync")
    with tempfile.TemporaryDirectory(prefix="gxb-touch-") as name:
        folder = Path(name)
        replaced(folder)
        flags = [*game_flags(folder), *CHECKED, "-fno-access-control", "-ffunction-sections", "-fdata-sections", f"-I{HERE}", f"-I{ROOT / 'include'}"]
        jobs, objects = [], []
        for side in ("old", "new"):
            texts = [search.original(f"src/{path}") if side == "old" else (search.PETARI / "src" / path).read_text(encoding="utf-8") for path in FILES]
            # That file is empty in the host build, which has no game
            texts += ["#undef GXB_HOST\n" + (ROOT / "src/port/sensor_hits.cpp").read_text(encoding="utf-8")] if side == "new" else []
            source = folder / f"{side}.cpp"
            source.write_text("\n".join([*texts, f"#define SIDE side_{side}", '#include "side.inc"', ""]), encoding="utf-8")
            jobs.append([cxx, *flags, *([f"-D{word}=Old{word}" for word in RENAMED] if side == "old" else []), "-c", source, "-o", folder / f"{side}.o"])
        jobs.append([cxx, *flags, "-c", HERE / "test_touch.cpp", "-o", folder / "test.o"])
        for path in ("Game/LiveActor/HitSensor.cpp", "Game/Util/MathUtil.cpp"):
            jobs.append([cxx, *flags, "-c", search.PETARI / "src" / path, "-o", folder / f"{Path(path).stem}.o"])
        jobs.append([cxx, "-x", "c", "-O2", "-ffp-contract=off", *CHECKED, "-c", ROOT / "src/math/vec.c", "-o", folder / "vec.o"])
        objects = [job[-1] for job in jobs]
        # Both sides have the classes that aren't renamed, and those are the same. The Mac's linker drops what nobody calls before it compares
        twice = [] if sys.platform == "darwin" else ["-Wl,--allow-multiple-definition"]
        jobs.append([cxx, *CHECKED, *search.model.unused_out(), *twice, *objects, "-o", folder / "touch"])
        for job in jobs:
            result = subprocess.run([str(part) for part in job], capture_output=True, encoding="utf-8", errors="replace")
            if result.returncode:
                sys.exit((result.stdout + result.stderr)[:6000])
        if subprocess.run([str(folder / "touch")], env={"ASAN_OPTIONS": "symbolize=0:detect_leaks=0", **os.environ}).returncode:
            sys.exit("tests/touch failed")


if __name__ == "__main__":
    main()
