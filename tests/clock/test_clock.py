#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests the clock, the display check and the code repair (card S02).

    python3 tests/clock/test_clock.py                 needs clang++ (or CXX=...)
    python3 tests/clock/test_clock.py --need-build    parts 2 and 3 fail instead of being skipped

1. src/hw/clock.cpp and code_repair.cpp on a made-up console, with address and undefined-behavior checks: timer wraps, 30 days
   of exact ticks, several threads, interrupts, CPUs and timers 20% off, displays that can't be trusted, patched code.
2. With the pinned compiler: what may run in an interrupt has no x87, MMX or SSE instruction, nor do the functions it calls.
3. With build-xbox/ (tools/build.py): Direct3D's call to the Windows time function lands in ours, RXDK's version isn't in the
   program, and the repair works on the real default.xbe.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BUILD = ROOT / "build-xbox"
sys.path.insert(0, str(ROOT / "tools"))
import parse_petari  # noqa: E402
import setup  # noqa: E402

COUNTER, RATE = "_QueryPerformanceCounter@4", "_QueryPerformanceFrequency@4"
INTERRUPT_SAFE = ["_gxb_time_ns", "_gxb_clock_vblank", COUNTER, RATE]
MAY_CALL = {"_KeQueryPerformanceCounter@0", "_KeQueryPerformanceFrequency@0", "___udivdi3", "___umoddi3"}
FLOATING = re.compile(r"%[xyz]?mm\d|%st\b|^(f[a-z]|ldmxcsr|stmxcsr|emms|wait)")


def run(command, **options):
    result = subprocess.run([str(part) for part in command], capture_output=True, encoding="utf-8", errors="replace", **options)
    if result.returncode:
        sys.exit(f"{command[0]} failed:\n{result.stdout[-6000:]}{result.stderr[-6000:]}")
    return result.stdout


def tool(name):
    path = setup.tool_dir(setup.load_pins(), "llvm") / "bin" / (name + (".exe" if os.name == "nt" else ""))
    return path if path.exists() else None


def functions(objdump, *files):
    """{function: [instruction or relocation]}"""
    out, name = {}, None
    for line in run([objdump, "-dr", "--no-show-raw-insn", *files]).splitlines():
        head = re.match(r"[0-9a-f]+ <(.+)>:$", line)
        if head:
            name = head[1]
            out[name] = []
        elif name and re.match(r"\s+[0-9a-f]+:", line):
            out[name].append(line.split(":", 1)[1].strip().replace("\t", " "))
    return out


def simulated(folder):
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    xbe = BUILD / "default.xbe"
    for name in ("clock", "code_repair"):
        program = Path(folder) / name
        run([cxx, "-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
             "-pthread", "-I", ROOT / "include", HERE / f"test_{name}.cpp", "-o", program])
        print(run([program, *([xbe] if name == "code_repair" and xbe.exists() else [])]), end="")


def no_floating_point(folder):
    clang, objdump = tool("clang++"), tool("llvm-objdump")
    sdk = setup.tool_dir(setup.load_pins(), "sdk")
    if not clang or not objdump or not sdk.exists():
        return "the pinned tools aren't installed (tools/setup.py)"
    clang_lib = clang.parent.parent / "lib" / "clang" / "24"
    for level in ("-O1", "-O2", "-O3"):
        obj = Path(folder) / "clock.obj"
        run([clang, *parse_petari.abi_flags(), level, "-std=c++17", "-include", "picolibc.h", "-isystem", sdk / "include",
             "-isystem", clang_lib / "include", "-D_XBOX", "-DXBOX", "-DGXB_DEBUG=0", "-Wall", "-Wextra", "-Werror", "-I", ROOT / "include",
             "-c", ROOT / "src/hw/clock.cpp", "-o", obj])
        code = functions(objdump, obj)
        code |= functions(objdump, clang_lib / "lib/windows/libclang_rt.builtins-i386.a")
        todo, done = list(INTERRUPT_SAFE), set()
        while todo:
            name = todo.pop()
            if name in done or name.startswith("_KeQuery"):
                continue
            done.add(name)
            for line in code[name]:
                if FLOATING.search(line):
                    sys.exit(f"{level}: {name} may run in an interrupt but has '{line}'")
                called = re.search(r"IMAGE_REL_I386_REL32 (\S+)", line)
                if called:
                    called = called[1].removeprefix("__imp_")
                    if called not in MAY_CALL and called not in INTERRUPT_SAFE and called not in code:
                        sys.exit(f"{level}: {name} may run in an interrupt but calls {called}")
                    todo.append(called)
    print(f"interrupts: no floating point in {', '.join(sorted(done))}")
    return None


def linked():
    exe, map_file, objdump = BUILD / "default.exe", BUILD / "default.map", tool("llvm-objdump")
    if not exe.exists() or not map_file.exists() or not objdump:
        return "no build-xbox/default.exe and default.map (tools/build.py)"
    owner, found, callers = "", {}, []
    for line in map_file.read_text(encoding="utf-8", errors="replace").splitlines():
        row = re.match(r"([0-9a-f]{8}) ([0-9a-f]{8}) +\d+ (.*)", line)
        if not row:
            continue
        text = row[3].strip()
        if ":(" in text:
            owner = text
            if "perfctr" in text:
                sys.exit(f"RXDK's version is linked: {text}")
        elif text in (COUNTER, RATE):
            found[text] = (int(row[1], 16), owner)
        elif "HandleMovieCapture" in text:
            callers.append(int(row[1], 16))
    for name in (COUNTER, RATE):
        if name not in found or "clock.cpp" not in found[name][1]:
            sys.exit(f"{name} doesn't come from src/hw/clock.cpp: {found.get(name)}")
    base = 0x10000
    targets = {base + address: name for name, (address, _) in found.items()}
    calls = [line.split() for line in run([objdump, "-d", "--no-show-raw-insn", exe]).splitlines() if re.search(r"\b(calll?|jmpl?)\s+0x", line)]
    hits = {}
    for words in calls:
        target = int(re.search(r"0x([0-9a-f]+)", " ".join(words))[1], 16)
        if target in targets:
            hits.setdefault(targets[target], []).append(words[0].rstrip(":"))
    for name, (address, source) in sorted(found.items()):
        print(f"link: {name} at {base + address:08x} is ours ({source.split('/')[-1]}), called from {', '.join(hits.get(name, ['nowhere']))}")
    if callers:
        print(f"link: Direct3D's HandleMovieCapture, the caller in the libraries, is at {base + callers[0]:08x}")
    return None


def main():
    need = "--need-build" in sys.argv[1:]
    with tempfile.TemporaryDirectory() as folder:
        simulated(folder)
        skipped = [why for why in (no_floating_point(folder), linked()) if why]
    for why in skipped:
        print(f"NOT RUN: {why}")
    return 1 if skipped and need else 0


if __name__ == "__main__":
    sys.exit(main())
