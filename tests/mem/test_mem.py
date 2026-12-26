#!/usr/bin/env python3
"""Tests for the memory card (S03).

    python3 tests/mem/test_mem.py

The bookkeeping and the 64 MB hold run on a model of the Xbox's memory, with this computer's C++ compiler (set CXX to
choose). The game's own heaps, Petari's code, run on the arenas in a 32-bit Linux program: built everywhere, and run by
Linux itself or, on a Mac, by run32.cpp, which is slower and has a C library of its own. What can't run here says NOT RUN.
"""
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(Path(__file__).resolve().parent)]
import ledger  # noqa: E402

OUT = ROOT / "build" / "mem"
WARNINGS = ["-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wshadow", "-Wconversion", "-Wsign-conversion"]
RUNS_HERE = platform.system() == "Linux" and platform.machine() in ("x86_64", "i686", "AMD64")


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
        cls.command = [cls.built]
        cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++")
        if not RUNS_HERE and os.name != "nt" and cxx:
            runner = OUT / "run32"
            subprocess.run([cxx, "-std=c++20", "-O2", "-g", "-Wall", "-Wextra", "-Werror", ROOT / "tests" / "mem" / "run32.cpp",
                            ROOT / "tests" / "console" / "xbox" / "cpu.cpp", "-o", runner], check=True)
            cls.command = [runner, cls.built]

    def run_heaps(self, code, *arguments):
        if not RUNS_HERE and len(self.command) == 1:
            self.skipTest(f"NOT RUN: {self.built.name} is a 32-bit Linux program. It was built")
        result = subprocess.run([*self.command, *arguments], capture_output=True, text=True, timeout=600)
        output = result.stdout + result.stderr
        if result.returncode != code:
            # What is wrong comes first: thousands of lines about scenes follow it, and a CI log shows only a part
            wrong = [line for line in output.splitlines() if re.search(r"FAIL|panic|out of memory", line)]
            self.fail("\n".join([f"exit code {result.returncode} instead of {code}", *(wrong[:40] or ["no line says what is wrong"]),
                                 "", "The end of the output:", output[-3000:]]))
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
    unittest.main()
