"""Tests for the compiler flags in tools/parse_petari.py: they load, and the game and our own code share the ones that must match.

    python3 -m unittest discover -s tests/tools
"""
import contextlib
import io
import re
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import parse_petari  # noqa: E402


class Flags(unittest.TestCase):
    def test_key_flags(self):
        for c_file in (False, True):
            flags = parse_petari.flags_for(c_file)
            for flag in ("--target=i686-pc-windows-gnu", "-march=pentium3", "-nostdinc", "-mlong-double-64", "-femulated-tls",
                         "-fno-exceptions", "-fno-unwind-tables", "-ffunction-sections", "-fno-strict-aliasing", "-fwrapv",
                         "-fno-delete-null-pointer-checks", "-DVERSION=1", "-DRMGE01=1"):
                self.assertIn(flag, flags)

    def test_language(self):
        cpp, c = parse_petari.flags_for(), parse_petari.flags_for(c_file=True)
        for flag in ("-fno-rtti", "-fcheck-new", "-fno-threadsafe-statics", "-std=c++17"):
            self.assertIn(flag, cpp)
            self.assertNotIn(flag, c)
        self.assertIn("-std=gnu11", c)

    def test_game_does_not_see_rxdk(self):
        flags = parse_petari.flags_for()
        for flag in ("picolibc.h", "-D_XBOX", "-DXBOX", "-ffast-math", "-ffreestanding", "-fno-builtin"):
            self.assertNotIn(flag, flags)
        self.assertFalse([flag for flag in flags if "/sdk-" in flag])

    def test_cmake_reads_the_same_file(self):
        cmake = {name: (ROOT / name).read_text(encoding="utf-8") for name in ("CMakeLists.txt", "cmake/rxdk.cmake")}
        self.assertIn("abi_flags.txt", cmake["cmake/rxdk.cmake"])
        for where in ("target", "all", "c"):
            self.assertRegex("\n".join(cmake.values()), rf"(?m)^gxb_abi_flags\({where}\b")
        # A copy left behind in CMake could drift from the shared file.
        for name, text in cmake.items():
            code = re.sub(r"#.*", "", text)
            for flag in parse_petari.abi_flags():
                self.assertNotIn(flag, code.split(), name)

    def test_bad_line(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "abi_flags.txt"
            for text in ("-fwrapv\n", "all\n", "cxx -fno-rtti\n"):
                path.write_text(text, encoding="utf-8")
                with mock.patch.object(parse_petari, "ABI_FLAGS", path), self.assertRaises(SystemExit):
                    parse_petari.abi_flags()

    def test_print_flags(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(parse_petari.main(["--print-flags"]), 0)
        self.assertEqual(out.getvalue().splitlines(), parse_petari.flags_for())


if __name__ == "__main__":
    unittest.main()
