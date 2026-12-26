#!/usr/bin/env python3
"""Tests of S01 and S10: the log, the crash report's stack search, the watchdog's decision, tools/sym.py, and reports of the real program.

    python3 tests/crash/test_crash.py

The C++ parts run on this computer, with ASan and UBSan; needs clang++ or g++ (set CXX to choose). The stack search is also run
over real i686 code made by the pinned compiler, and over build-xbox/default.exe if there is one; both are skipped without
tools/setup.py. What needs a console is in docs/testing.md.
"""
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import setup  # noqa: E402
import sym  # noqa: E402

HERE = Path(__file__).resolve().parent
OUT = ROOT / "build" / "crash"
BASE = 0x10000
STACK = 0x0009F000  # where the made-up stack is


def run(command, **options):
    return subprocess.run([str(part) for part in command], check=True, capture_output=True, text=True, **options).stdout


def llvm(name):
    path = setup.tool_dir(setup.load_pins(), "llvm") / "bin" / (name + (".exe" if os.name == "nt" else ""))
    if not path.exists():
        raise unittest.SkipTest("the pinned compiler isn't installed: run tools/setup.py")
    return path


def harness():
    program = OUT / "crash_test"
    if not harness.built:
        OUT.mkdir(parents=True, exist_ok=True)
        cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++")
        run([cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-g", "-O1", "-pthread", "-fsanitize=address,undefined",
             "-fno-sanitize-recover=all", "-I", ROOT / "include", HERE / "crash_test.cpp", "-o", program])
        harness.built = True
    return program


harness.built = False


class Exe:
    """The code of a linked program: its bytes, and the calls in it as the disassembler sees them."""

    def __init__(self, path):
        data = path.read_bytes()
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        count, optional = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
        for i in range(count):
            row = pe + 24 + optional + 40 * i
            if data[row:row + 8].rstrip(b"\0") == b".text":
                size, at, raw, start = struct.unpack_from("<4I", data, row + 8)
                self.start, self.code = BASE + at, data[start:start + min(size, raw)].ljust(size, b"\0")
        # address of each instruction: (name of its function, text)
        self.code_rows, name = [], ""
        listing = run([llvm("llvm-objdump"), "-d", "--no-show-raw-insn", "--section=.text", path])
        for line in listing.splitlines():
            head = re.match(r"^[0-9a-f]+ <(.+)>:$", line)
            row = re.match(r"^\s*([0-9a-f]+):\s+(.*)$", line)
            if head:
                name = head[1]
            elif row:
                self.code_rows.append((int(row[1], 16), name, row[2]))
        self.returns = [(after[0], here[1], here[2]) for here, after in zip(self.code_rows, self.code_rows[1:])
                        if here[2].startswith("call")]

    def after(self, function, number=0):
        """Where the numbered call in this function returns to."""
        return [at for at, name, _ in self.returns if name == function][number]

    def scan(self, words):
        (OUT / "code.bin").write_bytes(self.code)
        (OUT / "stack.bin").write_bytes(struct.pack(f"<{len(words)}I", *words))
        return run([harness(), "scan", OUT / "code.bin", f"{self.start:x}", OUT / "stack.bin"])


class Parts(unittest.TestCase):
    def test_parts(self):
        result = subprocess.run([str(harness())], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_wrapped_file_in_order(self):
        run([harness(), "wrap", OUT / "wrapped.log"])
        data = (OUT / "wrapped.log").read_bytes()
        self.assertEqual(len(data), 512 * 1024)
        numbers = [int(n) for n in re.findall(rb"line (\d+)", sym.in_order(data))]
        self.assertGreater(len(numbers), 10000)
        self.assertEqual(numbers, sorted(numbers))
        self.assertEqual(numbers[0], 0)
        self.assertEqual(sum(b - a != 1 for a, b in zip(numbers, numbers[1:])), 1)  # one gap, where lines were overwritten


class RealCode(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        flags = [line.split(None, 1)[1] for line in (ROOT / "cmake" / "abi_flags.txt").read_text(encoding="utf-8").splitlines()
                 if line.startswith(("target ", "all "))]
        OUT.mkdir(parents=True, exist_ok=True)
        program = OUT / "calls.exe"
        stub = OUT / "imported.s"
        stub.write_text(".globl __imp__imported\n.data\n__imp__imported: .long 0\n", encoding="ascii")
        run([llvm("clang"), *flags, "-O2", "-nostdlib", f"--ld-path={llvm('ld.lld')}", "-Wl,-e,entry",
             f"-Wl,--image-base={BASE:#x}", "-Wl,-S", f"-Wl,-Map={OUT / 'calls.map'}", HERE / "calls.c", stub, "-o", program])
        cls.exe = Exe(program)
        cls.symbols = sym.Map((OUT / "calls.map").read_text(encoding="utf-8"))

    def names(self, scanned):
        return [self.symbols.find(int(address, 16))[1] for address in re.findall(r" ([0-9a-f]{8})", scanned)]

    def test_finds_every_kind_of_call(self):
        self.assertGreaterEqual(len(self.exe.returns), 11)
        forms = {re.sub(r"0x[0-9a-f]+|%\w+", "", text) for _, _, text in self.exe.returns}
        self.assertGreaterEqual(len(forms), 4, forms)
        words = [at for at, _, _ in self.exe.returns]
        found = [int(address, 16) for address in re.findall(r" ([0-9a-f]{8})", self.exe.scan(words))]
        self.assertEqual(found, words)

    def stack(self):
        """entry -> jumps -> direct -> inner, where jumps is gone, among what else is on a stack."""
        rng, stack = random.Random(1), []
        inside = [at for at, _, _ in self.exe.code_rows if at not in {r[0] for r in self.exe.returns}]

        def noise(count):
            for _ in range(count):
                stack.append(rng.choice([rng.randrange(1 << 32), rng.randrange(256), STACK + rng.randrange(4096) * 4,
                                         rng.choice(inside), 0xFFFFFFFF, 0]))
        noise(20)
        stack.append(self.exe.after("_direct"))
        noise(3)
        stack.append(self.exe.after("_unrelated"))  # left over from an earlier call
        noise(9)
        stack.append(self.exe.after("_entry", 0))
        noise(6)
        return stack

    def test_stack_between_noise(self):
        self.assertEqual(self.names(self.exe.scan(self.stack())), ["direct", "unrelated", "entry"])

    def log(self, build="1.2.3 0123456789 test", shift=0):
        fault = next(at for at, name, text in self.exe.code_rows if name == "_inner" and re.search(r"0x4$", text))
        marks = [self.symbols.places[name] + BASE + shift for name in sym.MARKS]
        return "\r\n".join([
            f"     0.000 Galaxy-Box {build}, title 47580001",
            f"     0.001 build {build}, image 00010000-00020000, marks " + " ".join(f"{mark:08x}" for mark in marks),
            "     0.900 pad: A 00012345",
            f"     1.000 [crash] access violation (c0000005) at {fault:08x}: write to 00000004",
            '     1.000 [crash] thread 80001000 "main", priority 8, level 0, stack 0009f000-000a0000, 512 bytes left',
            f"     1.000 [crash] raw 0009f000: {fault:08x} 00000000",
            self.exe.scan(self.stack()).strip(),
            "     1.000 [crash] end", ""])

    def symbolize(self, text, *options):
        (OUT / "boot.log").write_bytes(text.encode())
        result = subprocess.run([sys.executable, str(ROOT / "tools" / "sym.py"), str(OUT / "boot.log"), "--map",
                                 str(OUT / "calls.map"), *options], capture_output=True, text=True)
        return result.returncode, result.stdout, result.stderr

    def test_readable_stack(self):
        code, out, err = self.symbolize(self.log())
        self.assertEqual((code, err), (0, ""))
        added = [line.strip() for line in out.splitlines() if line.startswith(" " * 20)]
        # `unrelated` was put there as a leftover, and what `entry` called has left the stack by a jump: both in doubt.
        self.assertEqual([re.sub(r"^[0-9a-f]{8} |\+0x.*", "", line).strip() for line in added],
                         ["inner", "direct", "? unrelated", "? entry"])

    def test_division_in_the_log(self):
        place = self.exe.after("_direct")
        code, out, _ = self.symbolize(self.log() + f"     2.000 [divide] whole number divided by 0 at {place:08x}. Going on as the Wii does\r\n")
        self.assertEqual(code, 0)
        self.assertIn("direct+0x", out.split("[divide]")[1])

    def test_wrong_map_is_refused(self):
        for text, word in ((self.log("1.2.3 9999999999 test"), "from build"), (self.log(shift=16), "uncommitted"),
                           ("nothing\r\n", "doesn't say")):
            code, out, err = self.symbolize(text)
            self.assertEqual((code, out), (3, ""))
            self.assertIn(word, err)
        code, out, err = self.symbolize(self.log(shift=16), "--force")
        self.assertEqual(code, 0)
        self.assertIn("WRONG MAP", err)
        self.assertIn("inner+0x", out)

    def test_black_box_of_another_build(self):
        address = f"{self.exe.after('_direct'):08x}"
        head = self.log().split("     0.900")[0]
        crash = f"     0.010 [box] breakpoint (80000003) at {address}\r\n"
        for build, expected in (("1.2.3 0123456789 test", True), ("1.2.2 0123456789 test", False)):
            _, out, _ = self.symbolize(head + f"     0.009 [box] crashed after 9.000 s, frame 5, build {build}\r\n" + crash)
            self.assertEqual("direct+0x" in out, expected)
            self.assertEqual("that run was build" in out, not expected)

    def test_whole_program(self):
        """Every call in the last XBE build is recognized, and little else is."""
        path = ROOT / "build-xbox" / "default.exe"
        if not path.exists():
            self.skipTest("no build-xbox/default.exe")
        exe = Exe(path)
        returns = [at for at, _, _ in exe.returns]
        found = {int(a, 16) for a in re.findall(r" ([0-9a-f]{8})", exe.scan(returns))}
        # Tables between functions get disassembled as calls to nowhere; nothing else may be missed.
        missed = [row for row in exe.returns if row[0] not in found and not self.table(row[2], exe)]
        self.assertEqual(missed, [])
        others = sorted({at for at, _, _ in exe.code_rows} - set(returns))
        wrong = re.findall(r" [0-9a-f]{8}", exe.scan(others))
        print(f"\ndefault.exe: {len(returns)} calls, {len(others)} other instructions, {len(wrong)} of them taken for a return "
              "address")
        self.assertLess(len(wrong), len(others) / 200)

    @staticmethod
    def table(text, exe):
        target = re.search(r"0x([0-9a-f]+)", text)
        return not re.search(r"\*", text) and target and not exe.start <= int(target[1], 16) < exe.start + len(exe.code)


class Reports(unittest.TestCase):
    def test_reports(self):
        """The log writer, the watchdog and the answer to the graphics chip's errors in the last XBE build, on the made-up console."""
        build, console = ROOT / "build-xbox", HERE.parent / "console" / "xbox"
        if not (build / "default.xbe").exists():
            self.skipTest("no build-xbox/default.xbe")
        cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++")
        OUT.mkdir(parents=True, exist_ok=True)
        run([cxx, "-std=c++20", "-O2", "-g", "-Wall", "-Wextra", "-Werror", "-pthread", HERE / "test_reports.cpp", console / "cpu.cpp",
             console / "machine.cpp", "-o", OUT / "test_reports"])
        result = subprocess.run([OUT / "test_reports", build], capture_output=True, encoding="utf-8", errors="replace")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
