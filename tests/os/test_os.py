#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Tests the game's threads (card S04): src/sdk/os/ as a program for this computer.

    python3 tests/os/test_os.py                     about 40 seconds; needs clang++ (or CXX=...) and tools/petari.py sync
    python3 tests/os/test_os.py --seeds 200         more random runs
    python3 tests/os/test_os.py --seed 7 --keep     one run, and keep both logs

1. script.cpp: ten threads do random things: create, end, cancel, join, suspend, resume, sleep, wake, priorities, mutexes,
   messages, the scheduler's off switch, and interrupts at random places. The same script runs on the Wii's own scheduler, as
   Petari decompiled it, and both write down every step with every thread's state. The two files must be the same.
   In three ways, because this computer can't stand in for the Xbox's kernel (src/sdk/os/kernel_posix.cpp):
   normal, forced (a signal stops the interrupted thread) and loose (it runs on until its next OS call).
2. test_os.cpp: alarms and sleeping while the low half of the clock wraps, inheritance, interrupts from other threads, and the calendar
   against the Wii's.
A shaken build pauses at random before the scheduler reads or writes a shared word (kernel.h, seam), so that a gap of two
instructions is found on any computer, busy or not.
Thread sanitizer checks normal and loose, address and undefined-behavior sanitizers the first.
"""
import argparse
import filecmp
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PETARI = ROOT / "third_party" / "petari"
SDK = PETARI / "libs" / "RVL_SDK" / "include"
WII = PETARI / "src" / "RVL_SDK" / "os"
OURS = [ROOT / "src" / "sdk" / "os" / f"{name}.cpp" for name in ("sched", "sync", "alarm", "time", "kernel_posix")]
CXX = os.environ.get("CXX", "clang++")
CC = os.environ.get("CC", "clang")
SANITIZERS = {"": [], "threads": ["-fsanitize=thread"],
              "shaken": ["-DGXB_OS_SHAKE"],
              "memory": ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]}


# Finding names for a report hangs on macOS when it happens while other threads wait: `atos -o PROGRAM ADDRESS` gives them.
NAMES = ":symbolize=0" if sys.platform == "darwin" else ""
ENVIRONMENT = dict(os.environ, TSAN_OPTIONS="halt_on_error=1" + NAMES, ASAN_OPTIONS="detect_leaks=0" + NAMES,
                   UBSAN_OPTIONS="print_stacktrace=0" + NAMES)


def run(command, **options):
    return subprocess.run([str(part) for part in command], capture_output=True, encoding="utf-8", errors="replace",
                          env=ENVIRONMENT, **options)


def build(command):
    result = run(command)
    if result.returncode:
        sys.exit(f"{command[0]} failed:\n{result.stderr[-6000:]}")


def calendar_source(folder):
    """The Wii's OSTicksToCalendarTime, without the functions in PowerPC assembly around it."""
    text = (WII / "OSTime.c").read_text(encoding="utf-8")
    tables = "\n".join(re.findall(r"^static int \w*YearDays\[\].*$", text, re.M))
    path = folder / "wii_calendar.c"
    path.write_text('#include "revolution/os.h"\n' + tables + "\n" + text[text.index("static BOOL IsLeapYear"):], encoding="utf-8")
    return path


def programs(folder):
    wii_flags = ["-std=gnu2x", "-w", "-O1", "-g", f"-I{HERE / 'wii'}", f"-I{SDK}"]
    objects = []
    for name in ("OSThread", "OSMutex", "OSMessage"):
        objects.append(folder / f"{name}.o")
        build([CC, *wii_flags, "-D__cntlzw=wii_cntlzw", "-c", WII / f"{name}.c", "-o", objects[-1]])
    build([CXX, "-std=c++17", "-w", "-O1", "-g", f"-I{HERE / 'wii'}", f"-I{HERE}", f"-I{SDK}", HERE / "wii.cpp",
           HERE / "script.cpp", *objects, "-pthread", "-o", folder / "wii"])
    build([CC, *wii_flags, "-DOSTicksToCalendarTime=wii_calendar", "-c", calendar_source(folder), "-o", folder / "calendar.o"])
    flags = ["-std=c++17", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-DGXB_HOST=1", f"-I{ROOT / 'include'}", f"-I{ROOT / 'src'}",
             f"-I{HERE}", f"--system-header-prefix=revolution/", f"-I{SDK}", "-pthread"]
    for kind, extra in SANITIZERS.items():
        build([CXX, *flags, *extra, HERE / "ours.cpp", HERE / "script.cpp", *OURS, "-o", folder / f"ours{kind}"])
        build([CXX, *flags, *extra, HERE / "test_os.cpp", *OURS, folder / "calendar.o", "-o", folder / f"test{kind}"])


def compare(folder, seed, steps, mode, kind, keep):
    wii, ours = folder / f"wii-{seed}.txt", folder / f"ours-{seed}.txt"
    try:
        first = run([folder / "wii", seed, steps, wii], timeout=60)
        second = run([folder / f"ours{kind}", seed, steps, ours, mode], timeout=120)
    except subprocess.TimeoutExpired as error:
        return f"seed {seed}, {mode} {kind}: stands still ({Path(error.cmd[0]).name})", 0
    if first.returncode or second.returncode or not filecmp.cmp(wii, ours, shallow=False):
        lines = [path.read_text().splitlines() for path in (wii, ours)]
        at = next((i for i, pair in enumerate(zip(*lines)) if pair[0] != pair[1]), min(map(len, lines)))
        said = second.stderr[-3000:] + "".join(f"\n  {name}: {(text[at:] or ['ends'])[0]}" for name, text in zip(("Wii ", "ours"), lines))
        return f"seed {seed}, {mode} {kind}: differs at line {at + 1}\n{said}", 0
    text = wii.read_text()
    if "stuck" in text or "wrong thread" in text or text.count("\nS ") < steps - 1:
        return f"seed {seed}: the script itself went wrong", 0
    switches = len(re.findall(r"^S \d+ by (\d+):.*\n(?:[^S].*\n)*S \d+ by (?!\1:)", text, re.M))
    if not keep:
        wii.unlink()
        ours.unlink()
    return None, switches


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--seeds", type=int, default=12, help="random runs in each of the three ways")
    parser.add_argument("--seed", type=int, help="only this one")
    parser.add_argument("--steps", type=int, default=10000)
    parser.add_argument("--keep", action="store_true", help="keep the logs, and say where")
    args = parser.parse_args()
    if sys.platform == "win32":
        print("NOT RUN: these tests need Linux or macOS")
        return
    if not (WII / "OSThread.c").exists():
        sys.exit("Petari isn't there. Run: python3 tools/petari.py sync")
    with tempfile.TemporaryDirectory(prefix="gxb-os-") as temporary:
        folder = Path(tempfile.mkdtemp(prefix="gxb-os-keep-")) if args.keep else Path(temporary)
        programs(folder)
        failures, total, steps, switches = [], 0, 0, 0
        seeds = [args.seed] if args.seed is not None else range(1, args.seeds + 1)
        few = list(seeds)[:3]
        plan = [(mode, "", seeds, args.steps) for mode in ("normal", "forced", "loose")]
        plan += [("normal", "threads", few, args.steps // 2), ("loose", "threads", few, args.steps // 2),
                 ("normal", "memory", few, args.steps)]
        plan += [(mode, "shaken", few, args.steps // 2) for mode in ("normal", "forced", "loose")]
        for mode, kind, chosen, length in plan:
            for seed in chosen:
                problem, changed = compare(folder, seed, length, mode, kind, args.keep)
                total, steps, switches = total + 1, steps + length, switches + changed
                if problem:
                    failures.append(problem)
        print(f"{total} runs, {steps} steps, {switches} thread switches: {total - len(failures)} the same as on the Wii's scheduler")
        for mode, kind in (("normal", ""), ("forced", ""), ("loose", ""), ("normal", "threads"), ("normal", "memory"),
                           ("normal", "shaken"), ("forced", "shaken"), ("loose", "shaken")):
            try:
                result = run([folder / f"test{kind}", mode], timeout=60)
            except subprocess.TimeoutExpired as error:
                failures.append(f"test_os {mode} {kind}: stands still. {(error.stderr or b'')[-2000:]}")
                continue
            print(f"test_os {kind or 'plain'} {result.stdout.strip()}")
            if result.returncode:
                failures.append(f"test_os {mode} {kind}: {result.returncode}\n{result.stderr[-3000:]}")
        result = run([folder / "test", "normal", "wait-in-alarm"], timeout=30)
        if result.returncode != 3 or "tried to wait" not in result.stderr:
            failures.append("waiting inside an alarm isn't stopped with a message")
        if args.keep:
            print(f"logs: {folder}")
    for failure in failures:
        print(f"FAIL {failure}")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
