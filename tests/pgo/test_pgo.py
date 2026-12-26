#!/usr/bin/env python3
"""Tests of tools/pgo.py (O13): made-up counts go in and come back out of llvm-profdata, and the compiler takes the profile.

    python3 tools/setup.py && python3 tools/pgo.py tool     once
    python3 tests/pgo/test_pgo.py

A small program is built by the pinned compiler with a training build's flags. Nothing runs it: the counters are made up here, in the
form that the console saves them. Without the tools those tests are skipped; the ones about XBE flags and refused files never are.
"""
import contextlib
import io
import os
import re
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import pgo  # noqa: E402
import setup  # noqa: E402

HERE = Path(__file__).resolve().parent
BASE = 0x10000
BUILD = "1.2.3 0123456789 release"
COMMON = ["-mllvm", "-static-func-full-module-prefix=false"]
TRAIN = ["-DTRAINING", "-fprofile-generate", "-mllvm", "-disable-vp", *COMMON]


def run(*command):
    result = subprocess.run([str(part) for part in command], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if result.returncode:
        raise AssertionError(result.stdout + result.stderr)
    return result.stdout + result.stderr


def llvm(name):
    path = setup.tool_dir(setup.load_pins(), "llvm") / "bin" / (name + (".exe" if os.name == "nt" else ""))
    if not path.exists():
        raise unittest.SkipTest("NOT RUN: the pinned compiler isn't installed: run tools/setup.py")
    return path


def build(folder, *extra):
    """The program as an EXE. The flags that matter here are those of cmake/xbe.cmake: ThinLTO, no debug data, base 0x10000."""
    flags = [line.split(None, 1)[1] for line in (ROOT / "cmake" / "abi_flags.txt").read_text(encoding="utf-8").splitlines()
             if line.startswith(("target ", "all "))]
    said, objects = "", []
    for name in ("train_a", "train_b"):
        objects.append(folder / f"{name}.o")
        said += run(llvm("clang++"), *flags, "-O2", "-flto=thin", *extra, "-c", HERE / f"{name}.cpp", "-o", objects[-1])
    said += run(llvm("clang++"), *flags, "-O2", "-flto=thin", "-nostdlib", "-nostartfiles", f"--ld-path={llvm('ld.lld')}", "-Wl,-e,entry",
                f"-Wl,--image-base={BASE:#x}", "-Wl,--gc-sections", "-Wl,-S", f"-Wl,-Map={folder / 'default.map'}", *objects,
                "-o", folder / "default.exe")
    return said


def saved(start, counters, build_id=BUILD):
    text = f"build {build_id}, image 00010000-00700000, marks 00011000 00011010 00011020, counters {start:08x}-{start + len(counters):08x}"
    return (pgo.MAGIC + text.encode()).ljust(pgo.HEAD, b"\0") + counters


def xbe(*sections):
    """An XBE's headers: (name, flags, size) for each section."""
    table, names = 0x180, 0x180 + 56 * len(sections)
    data = bytearray(names + 16 * len(sections))
    data[:4] = b"XBEH"
    struct.pack_into("<I", data, 0x104, BASE)
    struct.pack_into("<2I", data, 0x11C, len(sections), BASE + table)
    for i, (name, flags, size) in enumerate(sections):
        struct.pack_into("<6I", data, table + 56 * i, flags, 0x20000 + 0x10000 * i, size, 0, size, BASE + names + 16 * i)
        data[names + 16 * i:names + 16 * i + len(name)] = name.encode()
    return bytes(data)


class Counts(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not pgo.program(install=False).exists():
            raise unittest.SkipTest("NOT RUN: llvm-profdata isn't installed: run tools/pgo.py tool")
        folder = tempfile.TemporaryDirectory()
        cls.addClassCleanup(folder.cleanup)
        cls.folder = Path(folder.name)
        build(cls.folder, *TRAIN)
        # The marks that say which build a map is from; the small program has no such functions
        with open(cls.folder / "default.map", "a", encoding="utf-8") as f:
            for at, name in ((0x1000, "_gxb_log"), (0x1010, "_gxb_crash_guard"), (0x1020, "_gxb_fatal"), (0, f"gxb_build_id={BUILD}")):
                f.write(f"{at:08x} 00000000     0                 {name}\n")
        cls.exe = pgo.Exe((cls.folder / "default.exe").read_bytes())
        section, inside = cls.exe.section(pgo.COUNTERS)
        cls.start, cls.count = section, len(inside) // 8

    def merge(self, *files, expect=0):
        paths = []
        for i, data in enumerate(files):
            paths.append(self.folder / f"pgo{i}.bin")
            paths[-1].write_bytes(data)
        said = io.StringIO()
        with contextlib.redirect_stderr(said), contextlib.redirect_stdout(said):
            code = pgo.main(["merge", *map(str, paths), "--exe", str(self.folder / "default.exe"), "--out", str(self.folder / "out.profdata")])
        self.assertEqual(code, expect, said.getvalue())
        return said.getvalue()

    def shown(self):
        """{function: its counts}, as llvm-profdata reads the merged profile"""
        text = pgo.profdata("show", "--all-functions", "--counts", self.folder / "out.profdata")
        return {name: [int(n) for n in counts.split(", ")]
                for name, counts in re.findall(r"^  (\S.*):\n(?:    .*\n)*?    Block counts: \[(.*)\]$", text, re.M)}

    def sizes(self):
        """{function: how many counters clang gave it}, from its own listing"""
        found = {}
        for name in ("train_a", "train_b"):
            listing = run(llvm("clang++"), "--target=i686-pc-windows-gnu", "-O2", *TRAIN, "-S", "-emit-llvm", HERE / f"{name}.cpp", "-o", "-")
            for function, number in re.findall(r"^@__profc_(\S+) = .*?\[(\d+) x i64\]", listing, re.M):
                function = function.strip('"').replace(f"{name}.cpp__", "")
                found[f"{name}.cpp;{function}" if function.startswith("_ZL") else function] = int(number)
        return found

    def test_counts_come_back(self):
        numbers = [1000 + 7 * i for i in range(self.count)]
        numbers[3] = 1 << 40  # more than 32 bits
        self.merge(saved(self.start, struct.pack(f"<{self.count}Q", *numbers)))
        shown = self.shown()
        self.assertEqual(set(shown), {"_Z4loopi", "entry", "_Z4stepi", "train_a.cpp;_ZL3owni", "train_b.cpp;_ZL3owni"})
        sizes = self.sizes()
        self.assertEqual({name: len(counts) for name, counts in shown.items()}, sizes)
        self.assertEqual(len({sizes[name] for name in ("_Z4loopi", "entry", "train_a.cpp;_ZL3owni")}), 3)  # so a mix-up shows
        # Each function has its own counters, in one piece, and together they are all but the two markers
        for counts in shown.values():
            at = numbers.index(counts[0])
            self.assertEqual(counts, numbers[at:at + len(counts)])
        self.assertEqual(sorted(n for counts in shown.values() for n in counts), sorted(numbers[1:-1]))

    def test_each_function_gets_its_own(self):
        """The two files have a function of the same name. The linker puts the first file's counters first."""
        numbers = list(range(1, self.count + 1))
        self.merge(saved(self.start, struct.pack(f"<{self.count}Q", *numbers)))
        shown = self.shown()
        a = [name for name in shown if name in ("_Z4loopi", "entry", "train_a.cpp;_ZL3owni")]
        b = [name for name in shown if name not in a]
        self.assertLess(max(max(shown[name]) for name in a), min(min(shown[name]) for name in b))

    def test_two_files_add_up(self):
        one = struct.pack(f"<{self.count}Q", *range(1, self.count + 1))
        self.merge(saved(self.start, one))
        single = self.shown()
        self.merge(saved(self.start, one), saved(self.start, one))
        self.assertEqual(self.shown(), {name: [2 * n for n in counts] for name, counts in single.items()})

    def test_only_what_lies_between_the_markers(self):
        """The console may save from after the first marker to before the last."""
        numbers = range(1, self.count + 1)
        self.merge(saved(self.start, struct.pack(f"<{self.count}Q", *numbers)))
        whole = self.shown()
        self.merge(saved(self.start + 8, struct.pack(f"<{self.count - 2}Q", *numbers[1:-1])))
        self.assertEqual(self.shown(), whole)

    def test_the_compiler_takes_it(self):
        self.merge(saved(self.start, struct.pack(f"<{self.count}Q", *[5] * self.count)))
        with tempfile.TemporaryDirectory() as folder:
            said = build(Path(folder), f"-fprofile-use={self.folder / 'out.profdata'}", *COMMON, "-Wprofile-instr-missing",
                         "-Wprofile-instr-unprofiled", "-Wprofile-instr-out-of-date", "-Werror")
        self.assertEqual(said, "")

    def test_refuses(self):
        counters = struct.pack(f"<{self.count}Q", *range(1, self.count + 1))
        good = saved(self.start, counters)
        (self.folder / "out.profdata").write_bytes(b"old")
        self.assertIn("from build", self.merge(saved(self.start, counters, "1.2.3 9999999999 release"), expect=3))
        self.assertIn("turned off", self.merge(good[:-8], expect=1))
        self.assertIn("nothing was counted", self.merge(saved(self.start, bytes(len(counters))), expect=1))
        self.assertIn("aren't where", self.merge(saved(self.start + 0x1000, counters), expect=1))
        self.assertIn("outside", self.merge(saved(self.start + 64, counters[64:]), expect=1))
        self.assertIn("not a file of counters", self.merge(b"something else".ljust(400), expect=1))
        self.assertIn("turned off", self.merge(good, good[:-1], expect=1))  # one bad file stops all
        self.assertEqual((self.folder / "out.profdata").read_bytes(), b"old")


class Unload(unittest.TestCase):
    def test_names_and_records_only(self):
        before = xbe((".text", 6, 9000), (".lprfc", 7, 5000), (".lprfd", 7, 5000), (".lprfn", 6, 100), (".tls", 7, 9))
        after, freed = pgo.unload(before)
        self.assertEqual(freed, 8192 + 4096)
        self.assertEqual(after, xbe((".text", 6, 9000), (".lprfc", 7, 5000), (".lprfd", 5, 5000), (".lprfn", 4, 100), (".tls", 7, 9)))
        self.assertEqual(pgo.unload(after), (after, 0))

    def test_refuses_other_builds(self):
        for data in (xbe((".text", 6, 9000)), xbe((".lprfd", 7, 1)), b"MZ".ljust(0x400, b"\0")):
            with self.assertRaises(pgo.PgoError):
                pgo.unload(data)


if __name__ == "__main__":
    unittest.main()
