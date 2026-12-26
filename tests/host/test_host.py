#!/usr/bin/env python3
"""Builds the host program and runs it: it starts, logs, reads a made-up file, keeps to its budgets, ends with a code.

    python3 tests/host/test_host.py

Needs tools/setup.py and tools/petari.py sync. Only x86 Linux can run the program. Elsewhere it is built, the tests that run it are skipped, and
the end says so. GXB_HOST_RUNNER is put in front of the program, for a machine that has an emulator.
"""
import os
import platform
import re
import shlex
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import build_host  # noqa: E402
import ledger  # noqa: E402
import parse_petari  # noqa: E402

RUNNER = shlex.split(os.environ.get("GXB_HOST_RUNNER", ""))
CAN_RUN = bool(RUNNER) or (platform.system() == "Linux" and platform.machine().lower() in ("x86_64", "amd64", "i686"))
BUDGET = {line["id"]: line.budget for line in ledger.load(ROOT / "port" / "ledger.toml")}
LOG = "E/UDATA/47580001/boot.log"
OUT_OF_MEMORY = 70


def fnv1a(data):
    value = 2166136261
    for byte in data:
        value = (value ^ byte) * 16777619 & 0xFFFFFFFF
    return value


class Build(unittest.TestCase):
    def test_flags_differ_only_where_said(self):
        for c_file in (False, True):
            xbox, host = parse_petari.abi_flags(c_file), build_host.host_flags(parse_petari.abi_flags(c_file), c_file)
            extra = build_host.HOST_FLAGS + ([] if c_file else build_host.HOST_CXX_FLAGS)
            self.assertEqual(set(host) - set(xbox), {build_host.TARGET, *extra})
            self.assertEqual(set(xbox) - set(host), {"--target=i686-pc-windows-gnu"})

    def test_budget_table(self):
        lines = ledger.parse('version = 1\n' + "".join(
            f'[[line]]\nid = "{name}"\nowner = "H01"\nkind = "{kind}"\nbudget_kib = {kib}\nbasis = "fixed"\nwhat = "x"\n'
            for name, kind, kib in (("a", "group", 8), ("b", "pool", 4), ("a.c", "pool", 4))))
        self.assertEqual(build_host.budget_table(lines).splitlines()[1:], [
            'GXB_HOST_BUDGET("a", "group", 8u * 1024u, -1)', 'GXB_HOST_BUDGET("b", "pool", 4u * 1024u, -1)',
            'GXB_HOST_BUDGET("a.c", "pool", 4u * 1024u, 0)'])

    def test_wide_functions_are_recognized(self):
        for name in ("wcslen", "wcscpy", "swprintf", "vswprintf", "wmemcpy", "mbstowcs", "wcstombs", "fgetws"):
            self.assertRegex(name, build_host.WIDE)
        for name in ("snprintf", "vsnprintf", "strlen", "memcpy", "sscanf", "write"):
            self.assertNotRegex(name, build_host.WIDE)


class Program(unittest.TestCase):
    asan = False

    @classmethod
    def setUpClass(cls):
        cls.program = build_host.build(asan=cls.asan)

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def start(self, *options):
        if not CAN_RUN:
            self.skipTest("this machine can't run a 32-bit Linux program")
        symbolizer = build_host.find_tools()["llvm"] / "bin" / "llvm-symbolizer"
        result = subprocess.run([*RUNNER, str(self.program), "--root", str(self.root), *map(str, options)], capture_output=True, text=True,
                                timeout=120, env={**os.environ, "ASAN_SYMBOLIZER_PATH": str(symbolizer)})
        return result.returncode, result.stdout + result.stderr

    def expect(self, code, *options):
        returned, output = self.start(*options)
        self.assertEqual(returned, code, output)
        return output


class Release(Program):
    def test_starts_and_logs(self):
        output = self.expect(0)
        for text in ("Galaxy-Box 0.1.0 ", "title 47580001", "fpu: x87 027f, mxcsr 1f80", "16-bit text works", "math works",
                     "307200 of 307200 pixels drawn", "quit: 0"):
            self.assertIn(text, output)
        log = (self.root / LOG).read_bytes()
        self.assertTrue(log.endswith(b"quit: 0\r\n"), log)
        self.assertRegex(log.decode(), r"^ +\d+\.\d{3} Galaxy-Box ")
        self.expect(5, "--exit", 5)
        self.assertEqual((self.root / LOG).with_name("boot_prev.log").read_bytes(), log)

    def test_exit_code(self):
        self.expect(7, "--exit", 7)
        self.expect(2, "--no-such-option")

    def test_reads_a_file(self):
        data = bytes(i * 7 % 251 for i in range(150_000))  # more than two reads
        (self.root / "D" / "Pack").mkdir(parents=True)
        (self.root / "D" / "Pack" / "Made-Up.dat").write_bytes(data)
        for path in ("D:\\Pack\\Made-Up.dat", "d:\\pack\\MADE-UP.DAT"):
            self.assertIn(f"{len(data)} bytes, hash {fnv1a(data):08x}", self.expect(0, "--read", path))

    def test_missing_files(self):
        (self.root / "D").mkdir()
        for path in ("D:\\none.dat", "D:\\", "D:\\..\\D"):
            self.assertIn("no file", self.expect(3, "--read", path))

    def test_pool_limit(self):
        budget = BUDGET["audio"]
        self.assertIn(f"pool audio: {budget} of {budget} bytes used", self.expect(0, "--take", "audio", budget))
        for sizes in ((budget + 1,), (budget, 1), (budget - 4096, 4097), (0xFFFFFFFF,)):
            output = self.expect(OUT_OF_MEMORY, *(word for size in sizes for word in ("--take", "audio", size)))
            self.assertRegex(output, r"out of memory: pool audio, asked %d bytes, \d+ of %d free" % (sizes[-1], budget))

    def test_only_pools_can_be_taken_from(self):
        self.assertIn("its kind in port/ledger.toml is system", self.expect(1, "--take", "kernel", 1))
        self.assertIn("not in port/ledger.toml", self.expect(1, "--take", "nonsense", 1))

    def test_stack_limit(self):
        budget = BUDGET["system.stack_main"]
        self.assertIn("stack: used", self.expect(0, "--use-stack", budget - 16384))
        self.assertIn("out of memory: stack system.stack_main", self.expect(OUT_OF_MEMORY, "--use-stack", budget))


class Asan(Program):
    asan = True

    def test_clean_run(self):
        (self.root / "D").mkdir()
        (self.root / "D" / "a.dat").write_bytes(b"made up")
        output = self.expect(0, "--read", "D:\\a.dat")
        self.assertNotIn("Sanitizer", output)
        self.assertNotIn("runtime error", output)

    def test_catches_a_write_past_a_block(self):
        code, output = self.start("--overrun", "files")
        self.assertNotEqual(code, 0)
        self.assertIn("heap-buffer-overflow", output)
        self.assertNotIn("was not caught", output)


del Program  # only the two kinds of it are tests

if __name__ == "__main__":
    result = unittest.main(exit=False).result
    if result.skipped:
        print(f"NOT RUN: {len(result.skipped)} tests need x86 Linux. The program was built, not started.")
    sys.exit(not result.wasSuccessful())
