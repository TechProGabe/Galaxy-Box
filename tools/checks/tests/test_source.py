"""Every source check, once with something it must find and once with something it must let through.

Bad inputs are made at run time, so this file itself passes the checks.
"""
import contextlib
import io
import json
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common
import run
import source
from common import AllowList, Finding, ListError, NotRun, TrackedFile

PNG = b"\x89PNG\r\n\x1a\n" + bytes(64)
CLOCK = "rd" + "tsc"
SPEED = "7" + "33"


def file(path, data=b"text\n", mode="100644", blob="0" * 40):
    return TrackedFile(path, mode, blob, data.encode() if isinstance(data, str) else data)


class Case(unittest.TestCase):
    def rules(self, check, *files, **options):
        return [f.rule for f in check(list(files), **options)]


class Data(Case):
    def test_magic(self):
        for magic in source.MAGIC:
            self.assertEqual(self.rules(source.check_data, file("src/a.txt", magic + bytes(300))), ["magic"], magic)
        for offset, magic, _ in source.MAGIC_AT:
            self.assertEqual(self.rules(source.check_data, file("assets/a.png", bytes(offset) + magic)), ["magic"], magic)

    def test_dol(self):
        words = [0] * 57
        words[0], words[18], words[36], words[56] = 0x100, 0x80004000, 0x20, 0x80004000
        dol = struct.pack(">57I", *words) + bytes(0x100)
        self.assertEqual(self.rules(source.check_data, file("x", dol)), ["magic"])
        words[56] = 0x1234
        self.assertEqual(self.rules(source.check_data, file("x", struct.pack(">57I", *words) + bytes(0x100))), ["binary"])

    def test_extension(self):
        for path in ("a.rvz", "b/GALAXY.GXP", "GALAXY.gxp.001", "keys.txt", "c.dol", "d.xbe", "e.zip"):
            self.assertEqual(self.rules(source.check_data, file(path)), ["extension"], path)

    def test_binary_and_size(self):
        self.assertEqual(self.rules(source.check_data, file("src/x.dat", b"\0\1")), ["binary"])
        self.assertEqual(self.rules(source.check_data, file("src/x.png", PNG)), ["binary"])
        self.assertEqual(self.rules(source.check_data, file("assets/x.png", b"\0\1")), ["binary"])
        self.assertEqual(self.rules(source.check_data, file("port/patches/a.patch", "GIT binary patch\n")), ["binary"])
        self.assertEqual(self.rules(source.check_data, file("assets/x.png", PNG + bytes(source.ART_LIMIT))), ["big"])
        self.assertEqual(self.rules(source.check_data, file("a.txt", "word \n" * source.TEXT_LIMIT)), ["big"])

    def test_encoded(self):
        for text in ("QUJD" * 2000, "0x12, " * 3000, "\\x12" * 3000):
            self.assertEqual(self.rules(source.check_data, file("a.h", text)), ["encoded"])

    def test_passes(self):
        good = [file("assets/x.png", PNG), file("src/a.cpp", "int x[] = {0x12, 0x34};\n"), file("empty", b"")]
        self.assertEqual(self.rules(source.check_data, *good), [])


class Keys(Case):
    KEY = "".join(f"{n * 37 % 256:02x}" for n in range(1, 17))

    def test_finds(self):
        spaced = " ".join(self.KEY[i:i + 2] for i in range(0, 32, 2))
        array = ", ".join("0x" + self.KEY[i:i + 2] for i in range(0, 32, 2))
        for text in (f"common key: {self.KEY}", f"// Title-Key\n{{{array}}}", f"disc key\n\n{spaced}\n", f'key = "{self.KEY}"'):
            self.assertEqual(self.rules(source.check_keys, file("a.txt", text)), ["key"], text)
        self.assertEqual(self.rules(source.check_keys, file("a", bytes(range(240, 256)))), ["key"])
        self.assertEqual(self.rules(source.check_keys, file("a", "-----BEGIN RSA PRIVATE" + " KEY-----")), ["key"])

    def test_passes(self):
        for text in (f"MD5 of the page: {self.KEY}", f"common key SHA-256 {self.KEY * 2}", "common key: " + "0" * 32,
                     f"disc key commit {self.KEY}01234567", "the common key is never stored"):
            self.assertEqual(self.rules(source.check_keys, file("a.txt", text)), [], text)


class Petari(Case):
    BODY = "".join(f"    actor->mValue{n} = calcSomething({n});\n" for n in range(8))
    UPSTREAM = ({"f" * 40}, ["#include <x>\nvoid f() {\n" + BODY + "}\n"])

    def test_finds(self):
        def rules(f):
            return self.rules(source.check_petari, f, source=lambda: self.UPSTREAM)
        self.assertEqual(rules(file("src/Game/Map/A.cpp")), ["petari"])
        self.assertEqual(rules(file("libs/JSystem/a.h")), ["petari"])
        self.assertEqual(rules(file("notes.txt", blob="f" * 40)), ["petari"])
        copied = file("src/port/a.cpp", "int mine;\nvoid g() {\n" + self.BODY.replace("    ", "\t") + "}\n")
        self.assertEqual([str(f).split(":")[1] for f in source.check_petari([copied], lambda: self.UPSTREAM)], ["3"])

    def test_passes(self):
        good = [file("port/patches/src/Game/A.cpp.patch", self.BODY),
                file("src/port/a.cpp", "#include <Game/A.hpp>\n" + "\n".join(self.BODY.splitlines()[:4]))]
        self.assertEqual(self.rules(source.check_petari, *good, source=lambda: self.UPSTREAM), [])

    def test_no_clone_is_not_a_pass(self):
        with self.assertRaises(NotRun):
            list(source.check_petari([file("a.cpp")], lambda: None))


class Timing(Case):
    def test_finds(self):
        for line in (f'asm("{CLOCK}" : "=A"(t));', f"t = __{CLOCK}();", "Query" + "PerformanceCounter(&t);",
                     f"const int mhz = {SPEED};", f"x / {SPEED}333333ull", f"{SPEED}'333'333", f"{SPEED}.33f", f"{SPEED}e6",
                     "0x2bb5" + "c755", "_emit 0x0F _emit " + "0x31"):
            self.assertEqual(self.rules(source.check_timing, file("src/a.cpp", line)), ["timing"], line)
        self.assertEqual(self.rules(source.check_timing, file("CMakeLists.txt", f"add_definitions(-DMHZ={SPEED})")), ["timing"])

    def test_patches_count_only_added_lines(self):
        patch = f"--- a/x.cpp\n+++ b/x.cpp\n@@ -1,3 +1,3 @@\n /* old\n+{CLOCK} in a comment */\n-{CLOCK}();\n+{CLOCK}();\n"
        found = list(source.check_timing([file("port/patches/x.cpp.patch", patch)]))
        self.assertEqual([f.where for f in found], ["port/patches/x.cpp.patch:7"])

    def test_passes(self):
        for path, text in (("src/a.cpp", f"// {CLOCK} is banned\n/* {SPEED}\n{SPEED} */ int a = 1{SPEED}, b = 0x{SPEED}, c = 5.{SPEED};"),
                           ("docs/a.md", CLOCK), ("tools/a.py", CLOCK), ("prep/a.c", CLOCK), ("cmake/a.cmake", f"# {SPEED}")):
            self.assertEqual(self.rules(source.check_timing, file(path, text)), [], path)


class Pins(Case):
    SHA = "0123456789" * 4

    def workflow(self, text):
        return self.rules(source.check_pins, file(".github/workflows/a.yml", text))

    def test_finds(self):
        for text, rule in (("  - uses: actions/checkout@v4", "action"), ("    uses: a/b/c.yml@main", "action"),
                           ("uses: docker://alpine:3", "action"),
                           ("run: curl https://github.com/a/b/releases/latest/download/x.zip", "latest"),
                           ("run: curl https://github.com/a/b/releases/download/latest/x.zip", "latest"),
                           ("image: node:latest", "latest"), ("  version: latest", "latest"),
                           ("run: curl https://raw.githubusercontent.com/a/b/main/x", "latest"),
                           ("run: python3 tools/setup.py --only ninja", "latest")):
            self.assertEqual(self.workflow(text), [rule], text)

    def test_passes(self):
        for text in (f"- uses: actions/checkout@{self.SHA} # v7", "- uses: ./.github/actions/x", "os: [windows-latest, macos-latest]",
                     "run: python3 tools/setup.py --mirror-only", "# never use releases/latest", "git diff -- tools/setup.py x.py"):
            self.assertEqual(self.workflow(text), [], text)

    def test_pin_file(self):
        pins = {"mirror": {"tag": "toolchain-1"}, "sdk": {"commit": self.SHA},
                "tools": {"x": {"assets": {"linux-x64": {"sha256": "ab" * 32}}}}}
        def rules(value):
            return self.rules(source.check_pins, file("tools/pins.json", json.dumps(value)))
        self.assertEqual(rules(pins), [])
        self.assertEqual(rules({**pins, "mirror": {"tag": "latest"}}), ["pin"])
        self.assertEqual(rules({**pins, "sdk": {"commit": "main"}}), ["pin"])
        self.assertEqual(rules({**pins, "tools": {"x": {"assets": {"linux-x64": {}}}}}), ["pin"])
        self.assertEqual(rules({}), ["pin"])


class Files(Case):
    def test_finds(self):
        for f, rule in ((file("a", "target", mode="120000"), "symlink"), (file("d/" * 60 + "a"), "path"), (file("a/con.txt"), "path"),
                        (file("a:b"), "path"), (file("build.sh"), "shell"), (file("Makefile"), "shell"), (file("a.ps1"), "shell"),
                        (file("run", "#!/usr/bin/env bash\n"), "shell"), (file("a.txt", "a\r\n"), "crlf"),
                        (file("a.patch", "--- a/x\r\n"), "crlf")):
            self.assertEqual(self.rules(source.check_files, f), [rule], f.path)
        self.assertEqual(self.rules(source.check_files, file("Src/a.c"), file("src/b.c")), ["case"])

    def test_passes(self):
        good = [file("src/a.c"), file("src/b.c"), file("a.py", "#!/usr/bin/env python3\n"), file("a.patch", "--- a/x\n+text\r\n")]
        self.assertEqual(self.rules(source.check_files, *good), [])


class LinkFlags(Case):
    def test_both(self):
        for flag in ("-Wl,--unresolved-symbols=ignore-all", "-Wl,--warn-unresolved-symbols", "-Xlink=/force:unresolved"):
            self.assertEqual(self.rules(source.check_linkflags, file("cmake/a.cmake", f"link({flag})")), ["linkflags"], flag)
        self.assertEqual(self.rules(source.check_linkflags, file("cmake/a.cmake", "x(--gc-sections FORCE) # /force")), [])


class Lists(Case):
    def test_allow_list(self):
        finding = Finding("big", "a/b.txt:1", "", "", "a/b.txt")
        self.assertTrue(AllowList("big a/*.txt # why").covers(finding))
        self.assertFalse(AllowList("encoded a/*.txt # why").covers(finding))
        self.assertTrue(AllowList("big a/b.txt until=x # why", exists=lambda p: False).covers(finding))
        self.assertFalse(AllowList("big a/b.txt until=x # why", exists=lambda p: True).covers(finding))
        for bad in ("big a/b.txt", "big # why", "magic a.arc # why"):
            with self.assertRaises(ListError):
                AllowList(bad)

    def test_committed_lists_are_valid(self):
        import binary
        AllowList.load()
        binary.read_stubs(common.STUBS.read_text("utf-8"))


class Running(Case):
    def test_reads_what_git_has_staged(self):
        with tempfile.TemporaryDirectory() as folder:
            def git(*args):
                subprocess.run(["git", *args], cwd=folder, check=True, capture_output=True)
            git("init")
            Path(folder, "a.txt").write_bytes(b"staged\n")
            Path(folder, "empty").write_bytes(b"")
            git("add", ".")
            Path(folder, "a.txt").write_bytes(b"later\n")
            Path(folder, "new.txt").write_bytes(b"x")
            self.assertEqual([(f.path, f.data) for f in common.tracked_files(folder)], [("a.txt", b"staged\n"), ("empty", b"")])

    def run_it(self, args, tracked, ci=""):
        with mock.patch.object(common, "tracked_files", lambda: tracked), mock.patch.dict("os.environ", CI=ci), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            return run.main(args), out.getvalue()

    def test_exit_codes(self):
        self.assertEqual(self.run_it(["data"], [file("a.txt")])[0], 0)
        code, out = self.run_it(["data"], [file("a.rvz")])
        self.assertEqual(code, 1)
        self.assertIn("a.rvz: [extension]", out)

    def test_not_run_fails_in_ci_or_when_asked_for(self):
        with tempfile.TemporaryDirectory() as empty, mock.patch.object(source, "CHECKS", {}):
            nothing = ["--build", empty]
            code, out = self.run_it(nothing, [])
            self.assertEqual(code, 0)
            self.assertIn("NOT RUN size", out)
            self.assertEqual(self.run_it(nothing, [], ci="true")[0], 1)
            self.assertEqual(self.run_it(["size", *nothing], [])[0], 1)


if __name__ == "__main__":
    unittest.main()
