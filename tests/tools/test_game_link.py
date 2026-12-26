"""Tests for how the game is linked: tools/check_link.py, the order of files in tools/parse_petari.py, and tools/stubs.py.

    python3 -m unittest discover -s tests/tools
"""
import contextlib
import io
import sys
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import check_link  # noqa: E402
import parse_petari  # noqa: E402
import stubs  # noqa: E402

GAME = "CMakeFiles/gxb_game.dir/third_party/petari/src/"


def piece(file, section, size=4):
    return check_link.binary.Piece(0, size, file, section)


def constructors(*files):
    marks = ["CMakeFiles/gxb_game.dir/cmake/default.exe.lto.ctors_first.cpp.obj", "CMakeFiles/gxb_game.dir/cmake/default.exe.lto.ctors_last.cpp.obj"]
    return [piece(file, ".ctors") for file in (marks[0], *files, marks[1])]


class CheckLink(unittest.TestCase):
    def test_strings(self):
        name = check_link.NAME
        self.assertEqual(list(check_link.check_strings(b"\0" + name.encode("cp932") + b"\0")), [])
        self.assertEqual(len(list(check_link.check_strings(name.encode("cp932") + b"\0" + name.encode()))), 1)
        self.assertEqual(len(list(check_link.check_strings(b"no names"))), 1)

    def test_constructor_order(self):
        wanted = ["src/A.cpp", "src/B.cpp", "src/C.cpp"]
        a, b = GAME + "default.exe.lto.A.cpp.obj", GAME + "C.cpp.obj"  # with ThinLTO, and without
        self.assertEqual(check_link.check_order(constructors(a, a, b), wanted), ([], ["src/A.cpp", "src/C.cpp"]))
        self.assertEqual(len(check_link.check_order(constructors(b, a), wanted)[0]), 1)
        self.assertEqual(len(check_link.check_order([piece(b, ".ctors"), *constructors(a)], wanted)[0]), 1)
        self.assertEqual(len(check_link.check_order([piece(a, ".ctors")], wanted)[0]), 1)

    def test_the_games_range(self):
        game, ours = GAME + "Game/Map/default.exe.lto.OceanRing.cpp.obj", "CMakeFiles/galaxybox.dir/src/hw/default.exe.lto.crash.cpp.obj"

        def problems(marks, *files):
            return len(check_link.check_range([check_link.binary.Piece(16 * i, 4, file, marks.pop(0) if file == "mark" else ".text$f")
                                               for i, file in enumerate(files)]))
        for files, wanted in ((("mark", game, "mark", ours), 0), (("mark", game, ours, "mark"), 1), ((game, "mark", "mark"), 1),
                              ((game, ours), 1)):
            marks = [".text$gxb_game_ctors_first", ".text$gxb_game_ctors_last"]
            self.assertEqual(problems(marks, *files), wanted, files)

    def test_overwritten_functions(self):
        section = ".text$_ZN12JASInstParamC1Ev"
        ours = GAME + "Game/AudioLib/default.exe.lto.OverwriteJAudio.cpp.obj"
        theirs = GAME + "JSystem/JAudio2/default.exe.lto.JASBNKParser.cpp.obj"
        self.assertEqual(list(check_link.check_overwrites([piece(ours, section)])), [])
        self.assertEqual(len(list(check_link.check_overwrites([piece(theirs, section)]))), 1)


    def test_directsounds_own_memory(self):
        ours = "CMakeFiles/gxb_nolto.dir/src/hw/audio_memory.nolto.cpp.obj"
        there = [piece(ours, ".text$gxb_dsound_new"), piece(ours, ".text$gxb_dsound_delete"),
                 *(piece(ours, f".data$gxb_dsound_{name}") for name in ("pool", "contiguous", "connect"))]
        self.assertEqual(check_link.check_sound(there), [])
        self.assertEqual(len(check_link.check_sound(there[1:])), 1)
        self.assertEqual(len(check_link.check_sound([])), 5)


class LinkOrder(unittest.TestCase):
    def test_original_order(self):
        order = {"src/A.cpp": 0, "src/B.cpp": 1, "src/C.cpp": 2}
        # New.cpp isn't in the original: it stays behind the file before it.
        found = [("two", "src/C.cpp"), ("two", "src/New.cpp"), ("one", "src/A.cpp"), ("one", "src/B.cpp")]
        with mock.patch.object(parse_petari, "link_order", return_value=order):
            self.assertEqual([path for _, path in parse_petari.in_link_order(found)],
                             ["src/A.cpp", "src/B.cpp", "src/C.cpp", "src/New.cpp"])


class Stubs(unittest.TestCase):
    def test_files_agree(self):
        with contextlib.redirect_stdout(io.StringIO()):
            stubs.report()  # exits if they don't

    def test_function(self):
        self.assertEqual(stubs.write_function("GXFlush", "void", []), "GXB_STUB(GXFlush) void GXFlush() { said_GXFlush(); }")
        self.assertEqual(stubs.write_function("VISetPostRetraceCallback", "VIRetraceCallback", [("VIRetraceCallback", "cb")]),
                         "GXB_STUB(VISetPostRetraceCallback) VIRetraceCallback VISetPostRetraceCallback(VIRetraceCallback) "
                         "{ said_VISetPostRetraceCallback(); return nullptr; }")
        self.assertIn("(const f32 (*)[4], GXBool*)", stubs.write_function(
            "GXAny", "void", [("const f32 (*)[4]", None), ("GXBool *", None)]))
        self.assertIn("if (type) *type = WPAD_DEV_NOT_FOUND;", stubs.write_function("WPADProbe", "s32", [("s32", "chan"), ("u32 *", "type")]))


if __name__ == "__main__":
    unittest.main()
