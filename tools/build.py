#!/usr/bin/env python3
"""Build the XBE with the pinned tools. Run tools/setup.py first.

    python3 tools/build.py            release, with ThinLTO (on Windows: py tools/build.py)
    python3 tools/build.py --debug    less optimization, no LTO, quicker to rebuild
    python3 tools/build.py --clean    throw away earlier results first
    python3 tools/build.py --train    counts what runs, for the profile (docs/performance.md, "PGO"). Only for tools/play.py
    python3 tools/build.py --crash-test    can crash on purpose, for docs/first-boot.md. Never release it

Makes build-xbox/default.xbe, default.map and default.exe. Only changed files are rebuilt; each kind has its own
folder under build-xbox/. The build itself is described in CMakeLists.txt.
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
from pathlib import Path

import ledger
import setup

REPO = Path(__file__).resolve().parent.parent
OUT = REPO / "build-xbox"
RESULTS = ("default.xbe", "default.map", "default.exe")  # the checks read the EXE


def run(command):
    result = subprocess.run([str(c) for c in command], cwd=REPO)
    if result.returncode:
        sys.exit(f"build failed: {Path(command[0]).stem} returned {result.returncode}")


def build(kind, clean=False, jobs=None, verbose=False, crash_test=False, music=False, train=False):
    stale = ledger.check_budgets(REPO, ledger.load(REPO / "port" / "ledger.toml"))
    if stale:
        sys.exit(f"build failed: {stale[0]}")
    pins = setup.load_pins()
    tools = {name: setup.tool_dir(pins, name) for name in ("llvm", "rxdk", "dotnet", "sdk", "cmake", "ninja")}
    missing = [name for name, path in tools.items() if not path.exists()]
    if missing:
        sys.exit(f"missing tools: {', '.join(missing)}. Run tools/setup.py first.")
    song = setup.install_music(pins) if music else None  # before the long part, in case it can't be had
    exe = ".exe" if os.name == "nt" else ""
    cmake = tools["cmake"] / "bin" / f"cmake{exe}"
    folder = OUT / (kind.lower() + ("-crash-test" if crash_test else "") + ("-train" if train else ""))
    if crash_test:  # CMake takes this in when it makes the folder, and this folder is for nothing else
        os.environ["CXXFLAGS"] = "-DGXB_CRASH_TEST=1"

    os.environ["GXB_TRAIN"] = "1" if train else ""  # read from the environment on every run

    # First, so a failed build can't leave an old XBE that looks new.
    for name in RESULTS:
        (OUT / name).unlink(missing_ok=True)
    if clean:
        setup.remove_tree(folder)

    # Configuring again is quick, and keeps the folder right when a pin or an option changes.
    settings = {
        "CMAKE_BUILD_TYPE": kind,
        "CMAKE_TOOLCHAIN_FILE": (REPO / "cmake" / "rxdk.cmake").as_posix(),
        "CMAKE_MAKE_PROGRAM": (tools["ninja"] / f"ninja{exe}").as_posix(),
        **{f"GXB_{name.upper()}": tools[name].as_posix() for name in ("llvm", "rxdk", "dotnet", "sdk")},
    }
    configure = [cmake, "-S", REPO, "-B", folder, "-G", "Ninja", *(f"-D{k}={v}" for k, v in settings.items())]
    # CMake can't change the compiler of an existing folder, so a new pin starts a new one.
    stamp = folder / "tools.txt"
    wanted = "\n".join(f"{k}={v}" for k, v in settings.items())
    if folder.exists() and (not stamp.exists() or stamp.read_text(encoding="utf-8") != wanted):
        setup.remove_tree(folder)
    folder.mkdir(parents=True, exist_ok=True)
    stamp.write_text(wanted, encoding="utf-8")
    run([*configure, *([] if verbose else ["--log-level=WARNING"])])
    run([cmake, "--build", folder, *(["--parallel", str(jobs)] if jobs else []), *(["--verbose"] if verbose else [])])

    for name in RESULTS:
        shutil.copyfile(folder / name, OUT / name)
    beside = OUT / pins["music"]["file"]
    if music:
        shutil.copyfile(song, beside)
    elif not beside.exists():
        print("no music for the loading screen, so it is silent. --music gets it")
    data = (OUT / "default.xbe").read_bytes()
    # Bytes of RAM the kernel loads the program into, from the XBE header.
    image = int.from_bytes(data[0x10C:0x110], "little")
    print(f"{OUT / 'default.xbe'} ({folder.name}): {len(data)} bytes, {image} in memory, "
          f"SHA-256 {hashlib.sha256(data).hexdigest()}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Build build-xbox/default.xbe.")
    parser.add_argument("--debug", action="store_true", help="less optimization, no LTO")
    parser.add_argument("--clean", action="store_true", help="rebuild everything")
    parser.add_argument("--crash-test", action="store_true", help="buttons that crash on purpose; never release it")
    parser.add_argument("--train", action="store_true", help="count what runs, for the profile")
    parser.add_argument("--music", action="store_true", help="with the loading screen's music beside it: for a build to play")
    parser.add_argument("-j", "--jobs", type=int, help="how many compilers at once")
    parser.add_argument("-v", "--verbose", action="store_true", help="show every command")
    args = parser.parse_args()
    try:
        build("Debug" if args.debug else "Release", args.clean, args.jobs, args.verbose, args.crash_test, args.music, args.train)
    except (setup.SetupError, OSError) as error:
        sys.exit(f"build failed: {error}")
