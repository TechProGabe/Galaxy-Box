#!/usr/bin/env python3
"""Compile Petari's game code with the pinned clang and say what fails.

    python3 tools/parse_petari.py                      parse everything we want from Petari (USA version)
    python3 tools/parse_petari.py --emit               also generate code and write objects to build-petari/
    python3 tools/parse_petari.py src/Game/Map         one folder, or a file, or several of either
    python3 tools/parse_petari.py --report             parse and emit everything, then write docs/parse-status.md
    python3 tools/parse_petari.py --print-flags        the compiler flags, one per line, for CMake (add --c for C files)
    python3 tools/parse_petari.py --print-sources      the wanted files in link order, one per line, relative to third_party/petari

This file is the one place that knows which files we build from Petari and with which flags. Needs
tools/setup.py and tools/petari.py sync first.
"""
import argparse
import collections
import concurrent.futures
import os
import re
import subprocess
import sys
import types
from pathlib import Path

import setup

REPO = Path(__file__).resolve().parent.parent
PETARI = REPO / "third_party" / "petari"
OUT = REPO / "build-petari"
ABI_FLAGS = REPO / "cmake" / "abi_flags.txt"
REPORT = REPO / "docs" / "parse-status.md"
VERSIONS = {"RMGJ01": 0, "RMGE01": 1, "RMGP01": 2, "RMGK01": 3, "SHIELD": 4}
VERSION = "RMGE01"

# Libraries in Petari's configure.py, by its progress category. The rest is the Wii's own system
# software, which src/sdk/ replaces, and Metrowerks' C library, which RXDK's replaces.
WANTED_CATEGORIES = {"game", "jsys", "nw4r"}

# Same order as Petari's cflags_game. RXDK's headers are left out on purpose: see docs/toolchain.md.
INCLUDES = [
    "src", "include", "libs/JSystem/include", "libs/MSL_C++/include", "libs/MSL_C/include",
    "libs/RVLFaceLib/include", "libs/RVL_SDK/include", "libs/Runtime/include", "libs/nw4r/include",
]


def abi_flags(c_file=False):
    """The flags the game shares with the rest of the XBE, from the file CMake reads too."""
    flags = {"target": [], "all": [], "c++": []}
    for number, line in enumerate(ABI_FLAGS.read_text(encoding="utf-8").splitlines(), 1):
        line = line.strip()
        if line and not line.startswith("#"):
            where, _, flag = line.partition(" ")
            if where not in flags or not flag.strip():
                sys.exit(f"{relative(ABI_FLAGS)}:{number}: expected target, all or c++, then a flag")
            flags[where].append(flag.strip())
    return flags["target"] + flags["all"] + ([] if c_file else flags["c++"])


# Old code gives thousands of warnings, but a function that forgets its return value is a bug here. Not -w: it would
# silence that one too, whatever comes after it.
QUIET = ("-Wno-everything", "-Werror=return-type")


def flags_for(c_file=False, warnings=QUIET):
    clang_include = setup.tool_dir(setup.load_pins(), "llvm") / "lib" / "clang" / "24" / "include"
    flags = abi_flags(c_file) + (["-std=gnu11"] if c_file else CXX_FLAGS)
    flags += [*SAFE_FLAGS, *warnings]
    flags += [f"-D{name}={number}" for name, number in VERSIONS.items()] + [f"-DVERSION={VERSIONS[VERSION]}"]
    flags += ["-Dswprintf=gxb_swprintf"]  # src/sdk/clib.cpp
    flags += ["-include", (REPO / "include/gxb/compat.h").as_posix(), "-I" + (REPO / "include").as_posix()]
    flags += ["-I" + (PETARI / path).as_posix() for path in INCLUDES]
    # The define keeps clang's SSE headers from asking for RXDK's stdlib.h.
    return flags + ["-D__MM_MALLOC_H", "-isystem", clang_include.as_posix()]


# No static destructors: the game never exits, and each one would register itself with the C library at start.
CXX_FLAGS = ["-std=c++17", "-Wno-register", "-fno-c++-static-destructors"]
# Decompiled code leans on things C++ leaves undefined but Metrowerks' compiler did in the plain way.
SAFE_FLAGS = [
    "-fno-strict-aliasing",             # floats read as integers, Vec cast to TVec3f
    "-fwrapv",                          # signed overflow wraps, in timers and hashes
    "-fno-delete-null-pointer-checks",  # "this" and references are compared with null
    "-fno-strict-return",               # a missing return falls out of the function instead of crashing
    "-fno-finite-loops",                # an empty endless loop stays a loop
    "-fno-strict-bool",                 # any non-zero byte in a bool counts as true, as on the Wii
]


# On the list, but the game doesn't contain them: the linker of the original dropped every function, and Petari has bodies
# for only some. {path: reason}
NOT_IN_GAME = {
    "src/nw4r/ut/ut_RomFont.cpp": "nothing makes a RomFont, and the disc has none of its functions; most have no body in Petari",
}


def link_order():
    """{path: position} of every file in the original program, from the addresses Petari splits it by."""
    order = {}
    for line in (PETARI / "config" / VERSION / "splits.txt").read_text(encoding="utf-8").splitlines():
        if line.endswith(":") and not line[0].isspace() and line != "Sections:":
            order.setdefault("src/" + line[:-1], len(order))
    return order


def in_link_order(found):
    """configure.py groups files by library; constructors that run before main need the order of the original link. A file
    that the original doesn't have stays behind the one before it on the list."""
    order, position, keyed = link_order(), -1, []
    for index, (lib, path) in enumerate(found):
        position = order.get(path, position)
        keyed.append((position, index, lib, path))
    return [(lib, path) for _, _, lib, path in sorted(keyed)]


def wanted_sources(categories=WANTED_CATEGORIES):
    """[(library, path below third_party/petari)] in link order, from running Petari's configure.py with its build writer
    replaced."""
    captured = {}
    stub = types.ModuleType("tools.project")
    stub.Object = lambda matching, path, **options: path
    stub.ProgressCategory = lambda *args: args
    stub.ProjectConfig = lambda: types.SimpleNamespace(non_matching=False)
    stub.calculate_progress = lambda config: None
    stub.generate_build = lambda config: captured.update(libs=config.libs)
    stub.is_windows = lambda: os.name == "nt"
    package = types.ModuleType("tools")
    package.project = stub
    script = PETARI / "configure.py"
    if not script.exists():
        sys.exit("third_party/petari is missing. Run tools/petari.py sync first.")
    saved = sys.argv, {name: sys.modules.get(name) for name in ("tools", "tools.project")}
    sys.argv = ["configure.py", "configure", "--version", VERSION]
    sys.modules.update({"tools": package, "tools.project": stub})
    try:
        exec(compile(script.read_text(encoding="utf-8"), str(script), "exec"), {"__name__": "configure", "__file__": str(script)})
    finally:
        sys.argv = saved[0]
        for name, module in saved[1].items():
            if module is None:
                del sys.modules[name]
            else:
                sys.modules[name] = module
    found = []
    for lib in captured["libs"]:
        if lib["progress_category"] in categories:
            found += [(lib["lib"], "src/" + path) for path in lib["objects"] if "src/" + path not in NOT_IN_GAME]
    return in_link_order(found)


ERROR = re.compile(r"^(?P<file>.*?):(?P<line>\d+):\d+: (?:fatal )?error: (?P<text>.*)$", re.MULTILINE)

WARNING = re.compile(r"^(?P<file>.*?):(?P<line>\d+):\d+: warning: (?P<text>.*) \[(?P<flag>-W[^\]]+)\]$", re.MULTILINE)


def relative(path):
    path = Path(path)
    for root in (PETARI, REPO):
        if path.is_absolute() and path.is_relative_to(root):
            return path.relative_to(root).as_posix()
    return path.as_posix()


def compile_one(clang, source, emit, warnings):
    """(None or (where, message) of the first error, the warnings, all output)"""
    c_file = source.endswith(".c")
    command = [str(clang), "-x", "c" if c_file else "c++", *flags_for(c_file, warnings), "-ferror-limit=20", "-fno-color-diagnostics"]
    if emit:
        target = (OUT / source).with_suffix(".o")
        target.parent.mkdir(parents=True, exist_ok=True)
        command += ["-O2", "-c", "-o", str(target)]
    else:
        command += ["-fsyntax-only"]
    result = subprocess.run([*command, str(PETARI / source)], capture_output=True, encoding="utf-8", errors="replace")
    found = {(match["flag"], f"{relative(match['file'])}:{match['line']}", match["text"]) for match in WARNING.finditer(result.stderr)}
    if result.returncode == 0:
        return None, found, result.stderr
    match = ERROR.search(result.stderr)
    if match:
        return (f"{relative(match['file'])}:{match['line']}", match["text"]), found, result.stderr
    lines = result.stderr.strip().splitlines() or ["no output"]
    return ("compiler", f"exit code {result.returncode}: {lines[0]}"), found, result.stderr


def compile_all(sources, emit, jobs, warnings=QUIET):
    exe = ".exe" if os.name == "nt" else ""
    clang = setup.tool_dir(setup.load_pins(), "llvm") / "bin" / f"clang++{exe}"
    if not clang.exists():
        sys.exit("clang is missing. Run tools/setup.py first.")
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        return dict(zip(sources, pool.map(lambda source: compile_one(clang, source, emit, warnings), sources)))


def select(sources, paths):
    """The wanted files below the given files or folders. A file that is not on the list may still be named."""
    if not paths:
        return sources
    chosen = []
    for path in paths:
        full = Path(path).resolve()
        if not full.exists():
            full = PETARI / path
        name = relative(full)
        found = [source for source in sources if source == name or source.startswith(name.rstrip("/") + "/")]
        if not found and full.is_file():
            found = [name]
        if not found:
            sys.exit(f"no wanted file at {path}")
        chosen += found
    return list(dict.fromkeys(chosen))


def failures(results):
    return {source: result[0] for source, result in results.items() if result[0]}


def warning_places(results):
    return sorted(set().union(*(found for _, found, _ in results.values())))


# Why a file on the list still fails. A failure with no entry here is a new problem.
REASONS = {
    "src/Game/System/StoryProgressTable.cpp": "table comes from the disc's main.dol; needs P05 and D06",
    "src/Game/System/PowerStarNumTable.cpp": "table comes from the disc's main.dol; needs P05 and D06",
    "src/Game/System/ErrorMessageArchive.cpp": "table comes from the disc's main.dol; needs P05 and D06",
}


# Checked by hand: doing nothing is right here.
HARMLESS_BLOCKS = {
    "libs/RVL_SDK/include/revolution/os/OSFastCast.h",               # sets up the Wii's fast casts
    "src/JSystem/J3DGraphBase/J3DSys.cpp",                           # the same setup again
    "libs/JSystem/include/JSystem/J3DGraphBase/J3DTransform.hpp",    # the compiler's own operator= does the same
    "src/nw4r/db/db_assert.cpp",                                     # prints a PowerPC stack trace
}


def silent_blocks():
    """Places where Metrowerks gets assembly and every other compiler gets nothing: it builds and does nothing."""
    found = []
    for folder in ("src/Game", "src/JSystem", "src/nw4r", "include", "libs/JSystem", "libs/nw4r", "libs/RVL_SDK/include/revolution"):
        for path in sorted((PETARI / folder).rglob("*")):
            if path.suffix not in (".cpp", ".c", ".hpp", ".h") or relative(path) in HARMLESS_BLOCKS:
                continue
            stack = []
            for number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
                line = line.strip()
                if re.match(r"#\s*if", line):
                    stack.append([number, re.match(r"#\s*if(def)?\b.*__MWERKS__", line) and "!" not in line, False, False])
                elif re.match(r"#\s*el", line) and stack:
                    stack[-1][3] = True
                elif re.match(r"#\s*endif", line) and stack:
                    start, metrowerks, assembly, other = stack.pop()
                    if metrowerks and assembly and not other:
                        found.append(f"{relative(path)}:{start}")
                elif stack and re.search(r"\b(__)?asm\b|\bps_|\bpsq_", line):
                    stack[-1][2] = True
    return found


def write_report(sources, jobs):
    parsed = compile_all(sources, False, jobs)
    built = compile_all(sources, True, jobs)
    cannot_parse, cannot_build = failures(parsed), failures(built)
    areas = collections.OrderedDict((area, [s for s in sources if s.startswith(f"src/{area}/")]) for area in ("Game", "JSystem", "nw4r"))
    lines = [
        "# Parse status", "",
        "Written by `python3 tools/parse_petari.py --report`. Don't edit by hand; notes belong in [toolchain.md](toolchain.md).", "",
        f"Petari's {VERSION} file list from its `configure.py`, compiled with the pinned RXDK clang. \"Builds\" means an object file came out,",
        "at `-O2` without LTO. How they link is in [toolchain.md](toolchain.md#the-game-in-the-build).", "",
        "| part | files | parse | build |", "|---|---|---|---|",
    ]
    for area, files in [*areas.items(), ("**total**", sources)]:
        lines.append(f"| {area} | {len(files)} | {len(files) - len(cannot_parse.keys() & set(files))} | {len(files) - len(cannot_build.keys() & set(files))} |")
    lines += ["", "## Files that fail", "", "| file | parses | first error | why |", "|---|---|---|---|"]
    for source in sources:
        if source in cannot_build:
            where, text = cannot_build[source]
            lines.append(f"| `{source}` | {'no' if source in cannot_parse else 'yes'} | `{where.rpartition(':')[2]}`: {text} | "
                         f"{REASONS.get(source, '**new, not looked at**')} |")
    lines += ["", "## Left out", "", *(f"- `{path}`: {why}" for path, why in NOT_IN_GAME.items())]
    unfinished = silent_blocks()
    if unfinished:
        lines += ["", "## Files that build but are not finished", "",
                  "These hold Metrowerks assembly with no `#else`, so with clang they compile to nothing:", "",
                  *(f"- `{place}`" for place in unfinished)]
    lines.append("")
    REPORT.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    print(f"{len(sources)} files, {len(sources) - len(cannot_parse)} parsed, {len(sources) - len(cannot_build)} built. Wrote {relative(REPORT)}")
    unexplained = [source for source in cannot_build if source not in REASONS]
    if unexplained:
        print("without a reason: " + ", ".join(unexplained))
    return 1 if unexplained else 0


def print_groups(failed, limit):
    groups = collections.defaultdict(list)
    for source, (where, text) in failed.items():
        groups[where, text].append(source)
    for (where, text), files in sorted(groups.items(), key=lambda item: -len(item[1]))[:limit]:
        print(f"{len(files):5}  {where}: {text}\n         first: {files[0]}")
    if len(groups) > limit:
        print(f"       ... and {len(groups) - limit} more groups (--limit)")


def main(argv=None):
    parser = argparse.ArgumentParser(description="Compile Petari's game code with the pinned clang and say what fails.")
    parser.add_argument("paths", nargs="*", help="files or folders, relative to here or to third_party/petari")
    parser.add_argument("--emit", action="store_true", help="generate code too; objects go to build-petari/")
    parser.add_argument("--report", action="store_true", help="parse and emit everything, then write docs/parse-status.md")
    parser.add_argument("-j", "--jobs", type=int, default=max(1, (os.cpu_count() or 4) - 2))
    parser.add_argument("--limit", type=int, default=20, help="how many groups of errors to show")
    parser.add_argument("--full", action="store_true", help="show the compiler's whole output")
    parser.add_argument("--warn", action="append", default=[], metavar="NAME", help="list the places that give one warning, such as return-type")
    parser.add_argument("--print-flags", action="store_true")
    parser.add_argument("--print-sources", action="store_true")
    parser.add_argument("--c", action="store_true", help="with --print-flags: the flags for C files")
    args = parser.parse_args(argv)

    if args.print_flags:
        print("\n".join(flags_for(args.c)))
        return 0
    sources = [path for _, path in wanted_sources()]
    if args.print_sources:
        print("\n".join(sources))
        return 0
    if args.report:
        return write_report(sources, args.jobs)

    chosen = select(sources, args.paths)
    warnings = ["-Wno-everything", *(f"-W{name}" for name in args.warn)] if args.warn else QUIET
    results = compile_all(chosen, args.emit, args.jobs, warnings)
    failed = failures(results)
    if args.full:
        for source in chosen:
            print(results[source][2], end="")
    print_groups(failed, args.limit)
    if args.warn:
        for flag, where, text in warning_places(results):
            print(f"{flag}  {where}: {text}")
    print(f"{len(chosen)} files, {len(chosen) - len(failed)} {'built' if args.emit else 'parsed'}, {len(failed)} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except setup.SetupError as error:
        sys.exit(f"parse_petari: {error}")
