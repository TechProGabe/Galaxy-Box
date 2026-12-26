#!/usr/bin/env python3
"""Tests for the memory card (S03).

    python3 tests/mem/test_mem.py
    python3 tests/mem/test_mem.py --write-budgets    after a change to port/ledger.toml: src/sdk/mem/budgets.inc again

The bookkeeping and the 64 MB hold run on a model of the Xbox's memory, with this computer's C++ compiler (set CXX to
choose). The game's own heaps, Petari's code, run on the arenas in a 32-bit Linux program: built everywhere, run on Linux
only. What can't run here says NOT RUN.
"""
import argparse
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(Path(__file__).resolve().parent)]
import ledger  # noqa: E402

BUDGETS = ROOT / "src" / "sdk" / "mem" / "budgets.inc"
OUT = ROOT / "build" / "mem"
WARNINGS = ["-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wshadow", "-Wconversion", "-Wsign-conversion"]
RUNS_HERE = platform.system() == "Linux" and platform.machine() in ("x86_64", "i686", "AMD64")


def budgets():
    lines = ledger.load(ROOT / "port" / "ledger.toml")
    ids = [line["id"] for line in lines]
    rows = [f'GXB_MEM_LINE("{line["id"]}", "{line["kind"]}", {line["budget_kib"]}, '
            f'{ids.index(line.parent) if line.parent else -1})' for line in lines]
    return ("// Written by `python3 tests/mem/test_mem.py --write-budgets` from port/ledger.toml: id, kind, KiB, the line it is "
            "in.\n" + "\n".join(rows) + "\n")


class Budgets(unittest.TestCase):
    def test_table_is_current(self):
        self.assertEqual(BUDGETS.read_text(encoding="utf-8"), budgets(),
                         "port/ledger.toml changed. Run: python3 tests/mem/test_mem.py --write-budgets")


class Model(unittest.TestCase):
    """src/sdk/mem/pools.cpp and src/hw/mem_hold.h on made-up consoles."""

    @classmethod
    def setUpClass(cls):
        cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++")
        if not cxx:
            raise unittest.SkipTest("no C++ compiler (set CXX)")
        OUT.mkdir(parents=True, exist_ok=True)
        cls.program = OUT / ("pools_test.exe" if os.name == "nt" else "pools_test")
        subprocess.run([cxx, *WARNINGS, "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                        "-I", ROOT / "include", "-I", ROOT / "src", ROOT / "tests" / "mem" / "pools_test.cpp",
                        ROOT / "src" / "sdk" / "mem" / "pools.cpp", "-o", cls.program], check=True)

    def run_model(self, mb, one_piece, seed=0):
        log = OUT / f"model_{mb}_{one_piece}.log"
        result = subprocess.run([self.program, str(mb), str(one_piece), str(log), str(seed)],
                                capture_output=True, text=True, timeout=300)
        self.assertEqual(result.returncode, 0, (result.stdout + result.stderr)[-3000:])
        return log

    def test_64_and_128_mb(self):
        lines = ledger.load(ROOT / "port" / "ledger.toml")
        for mb in (64, 128):
            for one_piece in (1, 0):
                with self.subTest(mb=mb, one_piece=one_piece):
                    log = ledger.load_log(self.run_model(mb, one_piece))
                    self.assertEqual(log.broken, 0)
                    # The console's report has to mean something to the ledger: no unknown lines, none over budget.
                    problems, _ = ledger.compare(lines, log)
                    self.assertEqual([p for p in problems if not p.startswith("tight")], [])

    def test_more_random_work(self):
        for seed in range(1, 6):
            self.run_model(64 if seed % 2 else 128, seed % 2, seed)


class PointerNumbers(unittest.TestCase):
    def test_every_place_is_known(self):
        import find_pointer_numbers as search
        if not search.can_run():
            self.skipTest("NOT RUN: needs tools/setup.py and tools/petari.py sync")
        self.assertEqual(search.changes(search.search()), [])


class GameHeaps(unittest.TestCase):
    """Petari's JKRHeap, JKRExpHeap, JKRSolidHeap and HeapMemoryWatcher on the arenas."""

    @classmethod
    def setUpClass(cls):
        import heaps_build
        cls.built = heaps_build.build(OUT)
        if cls.built is None:
            if os.environ.get("CI"):
                raise RuntimeError("tools, Petari or the host build's libraries are missing")
            raise unittest.SkipTest("NOT RUN: needs tools/setup.py, tools/petari.py sync and tools/build_host.py")

    def run_heaps(self, code, *arguments):
        if not RUNS_HERE:
            self.skipTest(f"NOT RUN: {self.built.name} is a 32-bit Linux program. It was built")
        result = subprocess.run([self.built, *arguments], capture_output=True, text=True, timeout=300)
        output = result.stdout + result.stderr
        self.assertEqual(result.returncode, code, output[-3000:])
        return output

    def test_heaps_on_the_arenas(self):
        output = self.run_heaps(0, "work")
        self.assertIn("game heaps: ok", output)
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "boot.log"
            path.write_text(output, encoding="utf-8")
            log = ledger.load_log(path)
        problems, _ = ledger.compare(ledger.load(ROOT / "port" / "ledger.toml"), log)
        self.assertEqual([p for p in problems if not p.startswith("tight")], [])

    def test_a_full_scene_heap_stops_with_its_name(self):
        output = self.run_heaps(70, "full")
        self.assertRegex(output, r"out of memory: heap scene\.napa, asked \d+ bytes, \d+ free, \d+ in one piece")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--write-budgets", action="store_true")
    known, rest = parser.parse_known_args()
    if known.write_budgets:
        BUDGETS.write_text(budgets(), encoding="utf-8", newline="\n")
        print(f"wrote {BUDGETS.relative_to(ROOT).as_posix()}")
    else:
        unittest.main(argv=[sys.argv[0], *rest])
