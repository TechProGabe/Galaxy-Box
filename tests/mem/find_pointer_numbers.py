#!/usr/bin/env python3
"""Lists the places where the game may depend on what an address looks like: which bits are set, or its sign.

    python3 tests/mem/find_pointer_numbers.py            all of the game, about 20 seconds
    python3 tests/mem/find_pointer_numbers.py --check    fails when a place isn't in the list below

Two searches. Numbers: every constant and macro that is about the Wii's address map. Casts: the game is parsed for a
64-bit target, where the compiler itself reports each pointer that is put into a 32-bit number, with its type; the signed
ones are listed, since an address from 0x80000000 up is negative there. docs/nonmatching.md has the verdicts.
"""
import argparse
import collections
import concurrent.futures
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import parse_petari  # noqa: E402
import setup  # noqa: E402

CONSTANT = re.compile(r"0x[89a-f]0000000\b|0x[37]fffffff\b|0x1fffffff\b|0x8[0-3]ffffff\b|0x83000000\b|0x0?4000000\b"
                      r"|OS(Cached|Physical|Uncached)To[A-Z]\w+|OS_BASE_(UN)?CACHED|OSIsMEM\w+", re.I)
WARNING = re.compile(r"^(.*?):(\d+):\d+: (?:warning|error): cast (?:to smaller integer type|from pointer to smaller type) ?"
                     r"(?:'([^']+)'(?: \(aka '([^']+)'\))?)?")
SIGNED = {"int", "long", "short", "char", "signed char"}

# Places in each file that have a verdict in docs/nonmatching.md, "Pointers that look like numbers". After judging a new
# one, or patching an old one away, change the count here and the text there.
KNOWN = {
    "libs/JSystem/include/JSystem/J3DGraphBase/J3DMaterial.hpp": 1,
    "libs/JSystem/include/JSystem/J3DGraphBase/J3DPacket.hpp": 2,
    "libs/JSystem/include/JSystem/J3DGraphLoader/J3DModelLoader.hpp": 3,
    "libs/JSystem/include/JSystem/JSupport/JSupport.hpp": 2,
    "libs/nw4r/include/nw4r/db/assert.h": 5,
    "src/Game/Camera/CameraManGame.cpp": 1,
    "src/Game/Gravity/CubeGravity.cpp": 1,
    "src/Game/Map/KCollision.cpp": 1,
    "src/Game/MapObj/BrightObj.cpp": 1,
    "src/Game/MapObj/DynamicCollisionObj.cpp": 1,
    "src/Game/Player/J3DModelX.cpp": 1,
    "src/Game/Player/MarioActorMatrix.cpp": 1,
    "src/Game/Player/MarioSound.cpp": 6,
    "src/Game/RhythmLib/AudMePlayer.cpp": 3,
    "src/Game/Scene/StageDataHolder.cpp": 2,
    "src/Game/Screen/odh.cpp": 1,
    "src/Game/Speaker/SpkTable.cpp": 3,
    "src/Game/System/DrawSyncManager.cpp": 1,
    "src/Game/System/Overwrite.cpp": 2,
    "src/Game/System/WPadRumble.cpp": 2,
    "src/Game/Util/CameraUtil.cpp": 1,
    "src/Game/Util/PlayerUtil.cpp": 8,
    "src/JSystem/J3DGraphBase/J3DGD.cpp": 2,
    "src/JSystem/J3DGraphBase/J3DMaterial.cpp": 2,
    "src/JSystem/J3DGraphBase/J3DShape.cpp": 1,
    "src/JSystem/J3DGraphBase/J3DSys.cpp": 1,
    "src/JSystem/J3DGraphLoader/J3DAnmLoader.cpp": 4,
    "src/JSystem/J3DGraphLoader/J3DModelLoader.cpp": 2,
    "src/JSystem/JAudio2/JASAudioThread.cpp": 1,
    "src/JSystem/JAudio2/JASBNKParser.cpp": 9,
    "src/JSystem/JAudio2/JASBasicWaveBank.cpp": 1,
    "src/JSystem/JAudio2/JASSimpleWaveBank.cpp": 1,
    "src/JSystem/JAudio2/dsptask.cpp": 2,
    "src/JSystem/JKernel/JKRAramArchive.cpp": 2,
    "src/JSystem/JKernel/JKRDecomp.cpp": 2,
    "src/JSystem/JKernel/JKRDvdFile.cpp": 1,
    "src/JSystem/JKernel/JKRHeap.cpp": 1,
    "src/JSystem/JKernel/JKRMemArchive.cpp": 2,
    "src/JSystem/JKernel/JKRUnitHeap.cpp": 4,
    "src/JSystem/JSupport/JSUMemoryStream.cpp": 2,
    "src/JSystem/JUtility/JUTDirectPrint.cpp": 1,
    "src/JSystem/JUtility/JUTException.cpp": 4,
    "src/nw4r/db/db_assert.cpp": 2,
    "src/nw4r/ut/ut_ResFont.cpp": 1,
}


def can_run():
    exe = ".exe" if os.name == "nt" else ""
    return parse_petari.PETARI.is_dir() and (setup.tool_dir(setup.load_pins(), "llvm") / "bin" / f"clang++{exe}").exists()


def changes(found):
    """What differs from KNOWN, one line for each file."""
    counts = collections.Counter(place.rpartition(":")[0] for place in found)
    return [f"{path}: {counts[path]} places, {KNOWN.get(path, 0)} judged" for path in sorted({*counts, *KNOWN})
            if counts[path] != KNOWN.get(path, 0)]


def constants(files):
    found = {}
    for path in files:
        text = path.read_text(encoding="utf-8", errors="replace")
        # Comments blanked, rows kept.
        text = re.sub(r"//[^\n]*|/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m[0]), text, flags=re.S)
        for number, row in enumerate(text.splitlines(), 1):
            if CONSTANT.search(row):
                found[f"{path.relative_to(parse_petari.PETARI).as_posix()}:{number}"] = row.strip()
    return found


def casts(clang, source):
    c_file = source.suffix == ".c"
    flags = [f for f in parse_petari.flags_for(c_file, ("-Wno-everything",)) if not f.startswith(("--target", "-march"))]
    result = subprocess.run([clang, "--target=x86_64-pc-windows-gnu", *flags, "-fsyntax-only", "-ferror-limit=0",
                             "-Wno-error", "-Wpointer-to-int-cast", "-Wvoid-pointer-to-int-cast", str(source)],
                            capture_output=True, text=True, encoding="utf-8", errors="replace")
    return result.stderr


def signed_casts(text):
    """{place: code} for the casts to a signed type in what clang printed."""
    found, rows = {}, text.splitlines()
    for at, row in enumerate(rows):
        match = WARNING.match(row)
        if match and (match[4] or match[3] or "") in SIGNED:
            path = Path(match[1]).resolve()
            code = rows[at + 1].partition("|")[2].strip() if at + 1 < len(rows) else ""
            found[f"{path.relative_to(parse_petari.PETARI.resolve()).as_posix()}:{match[2]}"] = code
    return found


def search():
    """{place: code} for the whole game, headers included."""
    sources = [parse_petari.PETARI / path for _, path in parse_petari.wanted_sources()]
    headers = [path for folder in ("include", "libs/JSystem/include", "libs/nw4r/include")
               for path in (parse_petari.PETARI / folder).rglob("*.h*")]
    found = constants(sorted({*sources, *headers}))
    exe = ".exe" if os.name == "nt" else ""
    clang = setup.tool_dir(setup.load_pins(), "llvm") / "bin" / f"clang++{exe}"
    with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 4) - 2)) as pool:
        for text in pool.map(lambda source: casts(clang, source), sources):
            found.update(signed_casts(text))
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true")
    check = parser.parse_args().check
    if not can_run():
        sys.exit("run tools/setup.py and tools/petari.py sync first")
    found = search()
    for place, code in sorted(found.items() if not check else ()):
        print(f"{place}: {code[:110]}")
    different = changes(found)
    print("\n".join(different) or f"{len(found)} places, all judged")
    return 1 if check and different else 0


if __name__ == "__main__":
    sys.exit(main())
