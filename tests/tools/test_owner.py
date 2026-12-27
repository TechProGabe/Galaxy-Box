"""Tests of tools/owner/: the list against docs/first-boot.md and src/, the whole way of a test with a made-up build and console, what
the logs are said to show, and that nothing private gets into the zip."""
import contextlib
import io
import json
import os
import re
import struct
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools" / "owner"), str(Path(__file__).resolve().parent)]
import catalog  # noqa: E402
import check_pack  # noqa: E402
import deploy  # noqa: E402
import private  # noqa: E402
from small_ftp import SmallFtp  # noqa: E402

import importlib.util  # noqa: E402
SPEC = importlib.util.spec_from_file_location("owner_test", ROOT / "tools" / "owner" / "test.py")  # `test` is also a module of Python
owner = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(owner)

BUILD = "1.2.3 0123456789 release"
MAP = f"""Address  Size     Align Out     In      Symbol
00001000 00003000  4096 .text
00001000 00000100    16         hw.dir/crash.cpp.obj:(.text$test_inner)
00001000 00000000     0                 _test_inner
00002000 00000010    16         hw.dir/log.cpp.obj:(.text$gxb_log)
00002000 00000000     0                 _gxb_log
00002010 00000010    16         hw.dir/crash.cpp.obj:(.text$gxb_crash_guard)
00002010 00000000     0                 _gxb_crash_guard
00002020 00000010    16         hw.dir/crash.cpp.obj:(.text$gxb_fatal)
00002020 00000000     0                 _gxb_fatal
00003000 00000000     1                 gxb_build_id={BUILD}
"""


def log(*rows, build=BUILD):
    head = (f"Galaxy-Box {build}, title 47580001", f"build {build}, image 00010000-00090000, marks 00012000 00012010 00012020")
    return "".join(f"[    1.000] {row}\r\n" for row in (*head, *rows)).encode()


GOOD = ("boot steps done", "video: 640x480p 60 Hz, 32-bit, mode flags 000", "clock: 600 frames in 10010 ms, slowest draw 9 us", "quit: L + R + Back + Black")


class Case(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="gxb é ü ")
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)
        self.out = self.folder / "build owner"
        self.program = self.folder / "a build"
        self.program.mkdir()
        (self.program / "default.xbe").write_bytes(b"XBEH" * 100)
        (self.program / "default.map").write_text(MAP)
        self.settings = self.folder / "xbox.ini"
        for patch in (mock.patch.object(deploy, "SETTINGS", self.settings), mock.patch.object(owner.deploy.load_settings, "__defaults__", (self.settings,))):
            patch.start()
            self.addCleanup(patch.stop)

    def run_owner(self, *arguments, answers=(), code=0):
        said = io.StringIO()
        with contextlib.redirect_stdout(said), contextlib.redirect_stderr(said), mock.patch("builtins.input", side_effect=[*answers, EOFError]):
            result = owner.main([str(a) for a in arguments], self.out)
        self.assertEqual(result, code, said.getvalue())
        self.assertNotIn("Traceback", said.getvalue())
        return said.getvalue()

    def logs(self, name="fetched", **files):
        folder = self.folder / name / "47580001"
        folder.mkdir(parents=True, exist_ok=True)
        for file, data in files.items():
            (folder / file.replace("_log", ".log").replace("_bin", ".bin")).write_bytes(data)
        return folder

    def zip_of(self, key):
        zips = sorted((self.out / key / "send").glob("*.zip"))
        with zipfile.ZipFile(zips[-1]) as archive:
            return {name.split("/", 1)[1]: archive.read(name) for name in archive.namelist()}


class List(unittest.TestCase):
    TEXT = (ROOT / "docs" / "first-boot.md").read_text(encoding="utf-8")

    def test_same_as_the_document(self):
        titles = [title for title in re.findall(r"^#{1,2} (.+)$", self.TEXT, re.M) if title.startswith(("Later:", "First boot"))]
        ours = list(dict.fromkeys(test.title for test in catalog.TESTS))
        self.assertEqual(len(ours), len(titles))
        for title, mine in zip(titles, ours):
            self.assertTrue(title.startswith(mine), (title, mine))

    def test_every_command_is_in_the_document(self):
        named = re.findall(r"`python3 tools/owner/test\.py ([a-z-]+)`", self.TEXT)
        self.assertEqual(list(dict.fromkeys(named)), [test.key for test in catalog.TESTS])
        self.assertEqual(sorted(set(re.findall(r"`py tools\\owner\\test\.py ([a-z-]+)`", self.TEXT))), sorted(set(named)))

    def test_builds_exist(self):
        cmake, build = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8"), (ROOT / "tools" / "build.py").read_text(encoding="utf-8")
        for test in catalog.TESTS:
            self.assertTrue(not test.env or f"$ENV{{{test.env}}}" in cmake, test.env)
            for option in test.options:
                self.assertIn(f'"{option}"', build)

    def test_lines_exist_in_the_source(self):
        source = "\n".join(path.read_text(encoding="utf-8", errors="replace") for path in (ROOT / "src").rglob("*.cpp"))
        source = re.sub(r'"\s*\n\s*"', "", source)
        for test in catalog.TESTS:
            for line in (*test.lines, *catalog.TROUBLE):
                re.compile(line.pattern)
                self.assertFalse(set(line.runs) - set(test.runs), test.key)
                if line.source:
                    self.assertIn(line.source, source, f"{test.key}: the program doesn't log this any more")

    def test_document_says_no_shell_only_things(self):
        for test in catalog.TESTS:
            self.assertRegex(test.key, r"^[a-z-]+$")
            self.assertTrue(test.sentence and test.steps)


class Way(Case):
    def test_list(self):
        said = self.run_owner()
        self.assertEqual(said.count("not done"), len(catalog.TESTS))
        self.assertLess(said.index("first-boot"), said.index("graphics"))

    def test_from_start_to_zip(self):
        said = self.run_owner("first-boot", "--program", self.program, answers=["n"])
        self.assertIn("On the console:", said)
        self.assertEqual((self.out / "first-boot" / "to-xbox" / "Galaxy-Box" / "default.xbe").read_bytes(), b"XBEH" * 100)
        self.assertIn("ready for the console", self.run_owner())
        fetched = self.logs(boot_log=log(*GOOD), other_bin=b"not wanted")
        said = self.run_owner("first-boot", answers=["1", f"'{fetched.parent}'", "yes", "100", "", "", "", "nothing", "y"])
        for text in ("good:", "The program got through its start steps.", "The picture was 640x480p 60 Hz.", "took 10010 ms", "Send this file back"):
            self.assertIn(text, said)
        self.assertNotRegex(said.lower(), r"\bpassed\b")
        inside = self.zip_of("first-boot")
        self.assertEqual(sorted(inside), ["answers.txt", "build.json", "default.map", "logs/boot.log", "report.txt"])
        self.assertEqual(inside["logs/boot.log"], log(*GOOD))
        self.assertEqual(inside["default.map"].decode().split(), MAP.split())
        self.assertIn("100", inside["answers.txt"].decode())
        self.assertIn("(no answer)", inside["answers.txt"].decode())
        self.assertIn("done, zip made", self.run_owner())
        # Everything is listed before the zip is written
        self.assertLess(said.index("This goes into the zip:"), said.index("Send this file back"))

    def test_no_zip_without_a_yes(self):
        self.run_owner("memory-cache", "--program", self.program, answers=["n"])
        self.run_owner("memory-cache", answers=["1", str(self.logs(boot_log=log(*GOOD))), "", "", "n"])
        self.assertFalse((self.out / "memory-cache" / "send").exists())

    def test_by_ftp(self):
        root = self.folder / "console"
        (root / "E" / "Apps").mkdir(parents=True)
        logs = root / "E" / "UDATA" / "47580001"
        with SmallFtp(root) as server:
            deploy.save_settings(deploy.Settings("127.0.0.1", port=server.port), self.settings)
            self.assertIn("It is on the Xbox", self.run_owner("clock-check", "--program", self.program, answers=["y"]))
            self.assertEqual(sorted(p.name for p in (root / "E" / "Apps" / "Galaxy-Box").iterdir()), ["clocktest.txt", "default.xbe"])
            logs.mkdir(parents=True)
            (logs / "boot.log").write_bytes(log(*GOOD, "code: TEST, changed 5 bytes", "code: TEST, changed 2 bytes"))
            (logs / "settings.ini").write_text("rumble = 50")
            said = self.run_owner("clock-check", answers=["", "", "y"])
            self.assertIn("Two places in the code were changed on purpose.", said)
            self.assertIn("MISSING: The log doesn't say that the changes were undone.", said)
            self.assertNotIn("logs/settings.ini", self.zip_of("clock-check"))
            self.assertFalse(server.verbs() & {"DELE", "RMD", "RNFR"})

    def test_console_is_off(self):
        with mock.patch.object(deploy, "PAUSES", (0, 0)), SmallFtp(self.folder) as server:
            port = server.port
        deploy.save_settings(deploy.Settings("127.0.0.1", port=port), self.settings)
        with mock.patch.object(deploy, "PAUSES", (0, 0)):
            self.assertIn("The folder is ready all the same", self.run_owner("memory", "--program", self.program))
            self.assertIn("doesn't answer", self.run_owner("memory", "--run", "64-mb", code=1))
        self.assertEqual([p for p in (self.out / "memory").rglob("*") if p.name.startswith(".")], [])

    def test_several_runs(self):
        self.run_owner("crashes", "--program", self.program, answers=["n"])
        crash = log("[crash] access violation (c0000005) at 00011010: write to 00000004", "[crash] likely 00011010")
        first = self.logs("a", boot_log=log(*GOOD), crash_log=crash)
        self.run_owner("crashes", "--run", "a", "--collect", first, answers=["", "", "n"])
        said = self.run_owner("crashes", answers=["1", "8", str(self.logs("b", boot_log=log(*GOOD), crash_log=crash)), "", "", "", "y"])
        self.assertIn("A (have it)", said)
        self.assertIn("crash.log begins as it should: access violation", said)
        self.assertIn("The report names the function test_inner.", said)
        self.assertIn("MISSING: hang.log doesn't have the freeze.", said)
        inside = self.zip_of("crashes")
        self.assertIn("test_inner", inside["A/crash-names.txt"].decode())
        self.assertIn("Down/crash.log", inside)

    def test_wrong_build(self):
        self.run_owner("video-modes", "--program", self.program, answers=["n"])
        said = self.run_owner("video-modes", "--run", "usual", "--collect", self.logs(boot_log=log(*GOOD, build="9.9.9 abcdefabcd debug")), answers=["", "", "y"])
        self.assertIn("doesn't belong to this test's build", said)
        self.assertNotIn("The picture was", said)
        self.assertNotIn("is from this test's build", said)
        # Another program of ours was started after it, and after that this one's older log is still there
        logs = self.logs("later", boot_log=log(*GOOD, build="9.9.9 abcdefabcd debug"), boot_prev_log=log(*GOOD, build="9.9.8 abcdefabcd debug"),
                         boot_3_log=log(*GOOD), boot_5_log=log(*GOOD))
        said = self.run_owner("video-modes", "--run", "usual", "--collect", logs, answers=["", "", "y"])
        self.assertIn("boot_3.log is from this test's build", said)
        self.assertIn("usual-2/boot_5.log, ", said)
        map_ = self.out / "video-modes" / "keep" / "default.map"
        map_.write_text(MAP + "more")
        self.assertIn("was changed", self.run_owner("video-modes", "--run", "usual", "--collect", self.logs(), code=1))

    def test_old_crash_and_a_log_without_a_build(self):
        self.run_owner("controllers", "--program", self.program, answers=["n"])
        old = log("[crash] stopped at 00011010: long ago", build="0.0.1 abcdefabcd release")
        said = self.run_owner("controllers", "--collect", self.logs(boot_log=log(*GOOD, "pad 1: in"), crash_log=old), answers=[""] * 6 + ["y"])
        self.assertIn("crash.log is left from an earlier build", said)
        self.assertIn("come and go 1 times", said)
        self.assertNotIn("The program crashed", said)
        self.assertNotIn("logs/crash-names.txt", self.zip_of("controllers"))
        said = self.run_owner("controllers", "--collect", self.logs("b", boot_log=b"boot steps done\r\n"), answers=[""] * 6 + ["y"])
        self.assertIn("boot.log doesn't say which build it is from", said)
        self.assertIn("The program got through its start steps.", said)

    def test_again_keeps_the_old_results(self):
        for _ in range(3):
            self.run_owner("options", "--again", "--program", self.program, answers=["n"])
        self.assertEqual(sorted(p.name for p in self.out.iterdir()), ["options", "options-old-1", "options-old-2"])

    def test_plain_sentences_for_mistakes(self):
        self.assertIn("There is no test", self.run_owner("nonsense", code=1))
        self.assertIn("no build here yet", self.run_owner("sound", "--collect", self.folder, code=1))
        self.assertIn("There is no default.xbe", self.run_owner("sound", "--program", self.folder, code=1))
        self.run_owner("sound", "--program", self.program, answers=["n"])
        self.assertIn("There are no logs in", self.run_owner("sound", "--collect", self.program, code=1))
        self.assertFalse((self.out / "sound" / "from-xbox" / "logs").exists())

    def test_saves_only_where_they_belong(self):
        fetched = self.logs(boot_log=log("[save] copies: 1 good"), GALAXY_GXP=b"game")
        (fetched / "GALAXY.GXP").write_bytes(b"game")
        (fetched / "42E8D9C1B38C" / "1").mkdir(parents=True)
        (fetched / "42E8D9C1B38C" / "1" / "GameData.bin").write_bytes(b"save")
        for key, has in (("saves", True), ("stage-twice", False)):
            self.run_owner(key, "--program", self.program, answers=["n"])
            run = ("--run", "second") if key == "stage-twice" else ()
            said = self.run_owner(key, *run, "--collect", fetched, answers=["", "", "", "", "", "y"] if has else ["", "", "", "y"])
            names = " ".join(self.zip_of(key))
            self.assertEqual("GameData.bin" in names, has)
            self.assertEqual("YOUR SAVED GAME is in it" in said, has)
            self.assertNotIn("GXP", names.upper())


class Build(Case):
    def test_environment_and_sync(self):
        calls = []
        with mock.patch.object(owner, "run", lambda words, env=None, cwd=None: calls.append(([str(w) for w in words], env))), \
                mock.patch.dict(os.environ, {"GXB_START_GAME": "1", "GXB_CACHE": "/cache", "GXB_DEVELOPER": "1"}), contextlib.redirect_stdout(io.StringIO()):
            owner.build(catalog.BY_KEY["graphics"])
            owner.build(catalog.BY_KEY["crashes"])
        env = calls[1][1]
        self.assertEqual({name: value for name, value in env.items() if name.startswith("GXB_")}, {"GXB_GFX_TEST": "1", "GXB_CACHE": "/cache"})
        self.assertTrue(calls[0][0][1].endswith("petari.py") and calls[0][0][2] == "sync")
        self.assertEqual(calls[3][0][2:], ["--crash-test"])

    def test_what_is_missing(self):
        with mock.patch.object(owner.shutil, "which", return_value=None):
            sentences = " ".join(sentence for sentence, _ in owner.missing(catalog.BY_KEY["made-up-pack"], self.folder))
        for word in ("Git is missing", "Rust is missing", "source code isn't fetched"):
            self.assertIn(word, sentences)

    def test_a_failed_build_leaves_nothing(self):
        def fail(*_):
            raise owner.Stop("no")
        with mock.patch.object(owner, "missing", return_value=[]), mock.patch.object(owner, "build", return_value=self.program), \
                mock.patch.object(owner, "made_up_pack", fail):
            self.run_owner("made-up-pack", code=1)
        self.assertEqual(list(self.out.iterdir()), [])

    def test_windows(self):
        self.assertEqual(owner.command("tools/owner/test.py graphics", True), "py tools\\owner\\test.py graphics")
        self.assertEqual(owner.command("tools/setup.py", False), "python3 tools/setup.py")
        self.assertEqual(owner.plain_path('"C:\\Users\\Jo Ann\\47580001"', True), "C:\\Users\\Jo Ann\\47580001")
        self.assertEqual(owner.plain_path("C:\\a\\b", True), "C:\\a\\b")
        self.assertEqual(owner.plain_path("/a\\ b/c\\(1\\)/ ", False), "/a b/c(1)/")
        self.assertEqual(owner.plain_path("'/a b/c'", False), "/a b/c")


class Private(Case):
    def test_names_and_homes(self):
        windows = private.Cleaner("C:\\Users\\Jo Ann", "joann", "D:\\work\\Jo Ann\\galaxy-box")
        for text, right in (("C:\\Users\\Jo Ann\\x.log", "<home>\\x.log"), ("c:/users/jo ann/x", "<home>/x"), ('"C:\\\\Users\\\\Jo Ann\\\\x"', '"<home>\\\\x"'),
                            ("made by JoAnn.", "made by <name>."), ("D:\\work\\Jo Ann\\galaxy-box\\src\\a.cpp", "<repo>\\src\\a.cpp"),
                            ("E:\\UDATA\\47580001\\boot.log", "E:\\UDATA\\47580001\\boot.log"), ("D:\\default.xbe", "D:\\default.xbe")):
            self.assertEqual(windows.text(text), right)
        mac = private.Cleaner("/Users/jörg", "jörg")
        self.assertEqual(mac.data("a /Users/jörg/b, /home/other/c, Jörg\r\n".encode() + b"\xff"), "a <home>/b, /home/<name>/c, <name>\r\n".encode() + b"\xff")
        self.assertEqual(private.Cleaner("/Users/xbox", "xbox").text("xbox at 10 ms"), "xbox at 10 ms")
        self.assertFalse(mac.clean(b"\0\1/Users/someone/x\0"))
        self.assertTrue(mac.clean(bytes(range(256)) * 10))

    def test_all_texts_of_the_zip(self):
        self.run_owner("options", "--program", self.program, answers=["n"])
        fetched = self.logs(boot_log=log(*GOOD, "file /Users/zelda9/x C:\\Users\\zelda9\\y zelda9"))
        (fetched / "settings.ini").write_text("; zelda9\r\nrumble = 50\r\n")
        real = private.Cleaner
        with mock.patch.object(private, "Cleaner", lambda repo=None: real("/Users/zelda9", "zelda9", repo)):
            said = self.run_owner("options", "--collect", fetched, answers=["I am zelda9", "", "", "", "", "y"])
        self.assertIn("is taken out", said)
        for name, data in self.zip_of("options").items():
            self.assertNotIn(b"zelda9", data.lower(), name)
            self.assertNotIn(str(self.folder).encode(), data, name)

    def test_photos(self):
        tiff = b"II*\0\x08\0\0\0\x02\0" + b"\x12\x01\x03\0\x01\0\0\0\x06\0\0\0" + b"\x25\x88\x04\0\x01\0\0\0\x99\0\0\0" + b"\0\0\0\0GPS HERE"
        exif = b"\xff\xe1" + (len(tiff) + 8).to_bytes(2, "big") + b"Exif\0\0" + tiff
        scan = b"\xff\xda\0\x04\x01\x02" + b"abc\xff\0def\xff\xd3ghi"
        photo = b"\xff\xd8" + exif + b"\xff\xfe\0\x08SECRET" + b"\xff\xdb\0\x05\x01\x02\x03" + scan + b"\xff\xc4\0\x03\x01" + scan + b"\xff\xd9"
        clean, ending = private.photo(photo + b"\xff\xd8 second picture, GPS HERE\xff\xd9")
        self.assertEqual(ending, ".jpg")
        self.assertNotIn(b"GPS", clean)
        self.assertNotIn(b"SECRET", clean)
        self.assertTrue(clean.endswith(scan + b"\xff\xc4\0\x03\x01" + scan + b"\xff\xd9"))
        self.assertEqual(private.orientation(clean[6:]), 6)
        self.assertEqual(private.photo(photo)[0], clean)
        self.assertEqual(private.photo(photo[:-20])[0], None)
        chunk = lambda kind, data: len(data).to_bytes(4, "big") + kind + data + b"crc!"  # noqa: E731
        png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", b"x") + chunk(b"tEXt", b"SECRET") + chunk(b"eXIf", b"GPS") + chunk(b"IDAT", b"y") + chunk(b"IEND", b"")
        clean, ending = private.photo(png + b"SECRET")
        self.assertEqual((ending, b"SECRET" in clean, b"GPS" in clean, b"IDAT" in clean), (".png", False, False, True))
        self.assertEqual(private.photo(b"ftypheic")[0], None)

    def test_photos_in_the_zip(self):
        self.run_owner("graphics", "--program", self.program, answers=["n"])
        shots = self.folder / "my photos"
        shots.mkdir()
        good = b"\xff\xd8\xff\xda\0\x04\x01\x02abc\xff\xd9"
        (shots / "Jo at home.JPG").write_bytes(good)
        (shots / "film.mov").write_bytes(b"x")
        (shots / "broken.jpg").write_bytes(b"x")
        said = self.run_owner("graphics", "--collect", self.logs(boot_log=log("test: page 1, A", "quit: L + R + Back + Black")), "--photos", shots, answers=[""] * 6 + ["y"])
        inside = self.zip_of("graphics")
        self.assertEqual(inside["photos/photo-01.jpg"], good)
        self.assertNotIn("home", " ".join(inside))
        self.assertIn("left out: film.mov", said)
        self.assertIn("left out: broken.jpg", said)


class CheckPack(unittest.TestCase):
    """What tools/owner/check_pack.py finds out by itself. The checks are the program's, and tests/model and others try those."""

    def test_levels(self):
        def model(*kinds):
            nodes = b"".join(struct.pack("<HH", kind, 0) for kind in kinds)
            block = struct.pack("<4s5I", b"1FNI", 24 + len(nodes), 0, 0, 0, 24) + nodes
            return bytes(32) + struct.pack("<4sI", b"1XTV", 8) + block

        self.assertEqual(check_pack.levels(model(0x10, 1, 0x11, 1, 0x12, 2, 2, 1, 2, 0)), 2)
        self.assertEqual(check_pack.levels(model(0x10, 0)), 0)
        for broken in (b"", bytes(40), model(1, 1)[:-3]):
            check_pack.levels(broken)

    def test_which_check(self):
        self.assertEqual(check_pack.which_check("objectdata/a.arc", check_pack.ARCHIVE, b"", False), check_pack.LIST)
        self.assertEqual(check_pack.which_check("audiores/smr.szs", 0, b"Yaz0", False), check_pack.SOUND)
        self.assertEqual(check_pack.which_check("a.arc/a.bdl", 0, b"2D3J", True), check_pack.MODEL)
        self.assertEqual(check_pack.which_check("a.arc/a.bti", 0, b"", True), check_pack.TEXTURES)
        self.assertIsNone(check_pack.which_check("a.arc/jmp/placement/objinfo", 0, b"", False))

    def test_report(self):
        refused = [(f"a{i}.bdl", check_pack.MODEL, f"INF1, levels ({64 + i})") for i in range(2)]
        text = "\n".join(check_pack.report(refused, {check_pack.MODEL: 5}, {".0": 2, ".1": 1, ".kcl": 2}, [(3, "a.bdl"), (7, "b.bdl")]))
        self.assertIn("refused: 2 of 5 files", text)
        self.assertIn("2 times, model: INF#, levels (#)", text)
        self.assertIn("3 numbered, 2 .kcl", text)
        self.assertLess(text.index("7 b.bdl"), text.index("3 a.bdl"))

    def test_version(self):
        """The pack's version is the same in the program, the prep tool and here, and a pack with another one is refused."""
        prep = (check_pack.ROOT / "prep/core/src/pack/format.rs").read_text(encoding="utf-8")
        self.assertIn(f"pub const FORMAT_VERSION: u32 = {check_pack.VERSION};", prep)
        with tempfile.TemporaryDirectory() as folder:
            toc = struct.pack("<2I", check_pack.VERSION, 0) + bytes(56)
            for version in (check_pack.VERSION, check_pack.VERSION - 1):
                head = b"GXBPACK\0" + struct.pack("<7I", version, 0, 1, 512, 0, len(toc), 0)
                (Path(folder) / "GALAXY.GXP").write_bytes(head.ljust(4096, b"\0") + toc.ljust(2048, b"\0"))
                if version == check_pack.VERSION:
                    self.assertEqual(check_pack.Pack(Path(folder)).files, {})
                else:
                    self.assertRaisesRegex(ValueError, "version", check_pack.Pack, Path(folder))

    def test_pictures(self):
        """Lists of one texture file and its pixels. Equal numbers have to mean equal pictures."""
        class Pack:
            def __init__(self):
                self.files, self.sectors = {}, [b""] * 0

            def add(self, name, pictures):
                """[(number, texel, nv_format, flags, same)], of 1 KB each"""
                texture = b"".join(struct.pack("<4s4B2I", b"GXBT", 1, 1, 0, 0, flags, form) + bytes(20) + struct.pack("<3I4H", 1024 * i, 1024, 0, 32, 32, 32, 32) + bytes(8)
                                   for i, (_, _, form, flags, _) in enumerate(pictures))
                pixels = b"".join(bytes([texel]) * 1024 for _, texel, *_ in pictures)
                names = b"\0a\0\0"
                row = struct.pack("<4IH2B", 1, 1, len(texture), 0, 0, 0, 0) + struct.pack("<4IH2B", 2, 1, len(pixels), 1, 0, 0, 1)
                data = struct.pack("<4s4H5I", b"GXAR", 2, 1, 1, 1, len(names), 0, 0, 0, 0) + bytes(12) + row + names + struct.pack("<4I", len(pictures), 0, 0, 0)
                data += b"".join(struct.pack("<Q3I2H", number, 1024, 0, 0, 0, same) for number, *_, same in pictures)
                self.files[name] = (check_pack.ARCHIVE, len(self.sectors), len(data))
                for one in (data, texture, pixels):
                    one += bytes(-len(one) % 2048)
                    self.sectors += [one[i:i + 2048] for i in range(0, len(one), 2048)]

            def read(self, sector, size):
                return b"".join(self.sectors[sector:sector + -(-size // 2048)])[:size]

        def look(*lists):
            pack = Pack()
            for i, pictures in enumerate(lists):
                pack.add(f"{i}.arc", pictures)
            return check_pack.look_at_pictures(pack, 1)

        one, two = (5, 1, 7, 0, 0), (6, 2, 7, 0, 0)
        self.assertEqual(look([one, two], [two, one]), ([], (4, 2, 4096, 2048)))
        self.assertEqual(look([one, one[:4] + (1,)])[0], [])
        self.assertEqual(look([one, (0, 9, 7, 0, 0)], [(0, 8, 7, 0, 0), one])[0], [])
        for other, words in (((5, 2, 7, 0, 0), "another one than in 0.arc"), ((5, 1, 8, 0, 0), "another one than in 0.arc"), ((5, 1, 7, check_pack.OFFSETS, 0), "may be rewritten")):
            (path, message), = look([one, two], [other])[0]
            self.assertEqual(path, "1.arc")
            self.assertIn(words, message)
        self.assertIn("another number", look([one, (6, 2, 7, 0, 1)])[0][0][1])
        # Rewritten, but always in one way: the number says so
        bends = check_pack.OFFSETS | check_pack.ONE_WAY
        self.assertEqual(look([(1 << 63 | 5, 1, 7, bends, 0)], [one])[0], [])
        for other in ((5, 1, 7, bends, 0), (1 << 63 | 5, 1, 7, check_pack.OFFSETS, 0), (1 << 63 | 5, 1, 7, 0, 0)):
            self.assertIn("may be rewritten", look([other])[0][0][1])


if __name__ == "__main__":
    unittest.main()
