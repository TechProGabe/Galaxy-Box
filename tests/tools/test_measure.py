"""Tests of tools/owner/measure.py: what it makes of a run, for each way in which one can end. The player is a made-up one that prints
what tests/console/play.cpp would; that the numbers themselves are right is tested in tests/console/run.py."""
import contextlib
import csv
import io
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools" / "owner")]
import measure  # noqa: E402
import play  # noqa: E402

# Its arguments: build, pack, until, every, pad, options. The pack's text says how the run ends.
PLAYER = '''
import sys
sys.stdout.reconfigure(newline="\\n")  # as the real one, also where Python would end lines with \\r\\n
pack, until, pad, more = open(sys.argv[2]).read().split()[0], sys.argv[3], open(sys.argv[5]).read(), "heaps=2" in sys.argv
def heap(scene, name, has, peak):
    print(f"heap {scene} {name} has={has} size={has} peak={peak} peak_files=100 used={peak} files=100 free=5 piece=5 blocks=3")
if pack == "killed": sys.exit(3)
if pack == "narrow" and not more:
    print("failed 1.0 s: OUT OF MEMORY, heap stationed.gddr, FOR alignment 32, ASKED 64 BYTES, 10 free, 10 in one piece, SCENE boot")
    sys.exit(1)
print("log [load] /A.arc: 10 bytes in 1 files, 0 disk reads, 0 ms")
print("log [script] place logo")
print("point 0.500 logo")
for name, byte in (("picture 1", b"\\1\\2\\3"), ("picture 2", b"\\0\\0\\0")):
    print(name, "0.6 1 4 5 6 0 1")
    print("image 2 2", flush=True)
    sys.stdout.buffer.write(byte * 3 + b"\\0\\0\\0")
    sys.stdout.flush()
for i in range(20): print(f"log [load] /ObjectData/{i}.arc: 10 bytes in 1 files, 0 disk reads, 0 ms")
print("log [mem] id=scene.napa owner=x")
print("log [mem] id=free owner=x")
heap("-", "stationed.gddr", 1000, 900)
print("stage 2 AGalaxy"), print("stage 0 BGalaxy"), print("stage 0 FileSelect")
print("note 3 a method nobody knows")
print("by - stationed.napa made 5000 3 Fonts::init(int, int)"), print("by - scene.napa made 7 1 Early::init()")
print("by now stationed.napa made 5001 4 Late::init()"), print("by now scene.napa asked 1234 2 operator new(unsigned int)")
print("by now scene.napa made 2345 6 Kuribo::init(JMapInfoIter const&)")
print("pool now size=20 peak=7 count=2 full_size=10 full_peak=6 name=hit sensors")
def failed(text):
    print("failed 1.234 s: " + text.replace("\\n", "|"))
    sys.exit(1)
if pack == "memory" and "stage" in pad and not more:
    heap("now", "scene.gddr", 1000, 990)
    failed("OUT OF MEMORY, heap scene.gddr, FOR alignment 32, ASKED 64 BYTES, 10 free, 10 in one piece, SCENE AGalaxy\\n    00012345 _gxb_fatal+0\\n"
           "    _gxb_mem_heap_full+1\\n    JKRExpHeap::do_alloc(unsigned long, int)+2\\n    operator new(unsigned int)+19\\n    Kuribo::init(JMapInfoIter const&)+1a8\\n    main+1")
heap("now", "scene.gddr", 1000, 1500 if more else 800)
threads = "\\n  thread 00000001 main, priority 16, running\\n    00012345 Tico::exeWait()+7\\n    Tico::control()+9\\n  thread 00000002 other, priority 1, ready\\n    Wrong::one()+0"
if pack == "null": failed("no memory at 0000000c, used from Tico::exeWait()+7" + threads)
if pack == "hang": failed("nothing new for too long" + threads)
if pack == "boot": failed("boot: GALAXY.GXP is damaged.\\nCopy it again.\\nCode P11")
if pack == "font":
    print("log [load] /Font.arc needs 4000 bytes, its heap has 10")
    failed("OUT OF MEMORY, heap scene.gddr, FOR alignment 32, ASKED 4000 BYTES, 10 free, 10 in one piece, SCENE boot\\n    _gxb_fatal+0\\n    start(int)+4")
if pack == "refused":
    print("near /A.arc/a.bdl, byte 12"), print("near /A.arc, its list")
    failed("a model is damaged: byte 12\\n    00012345 _gxb_fatal+0\\n    gxb::model::check_model(void const*)+3")
print("log [script] place title"), print("point 5.500 title")
if "stage" in pad: print("point 6.000 stage"), print("point 6.000 AGalaxy")
'''


class Case(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="gxb é ü ")
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)
        self.out = self.folder / "the reports"
        (self.folder / "default.xbe").write_bytes(b"XBEH")
        self.player = self.folder / "player.py"
        self.player.write_text(textwrap.dedent(PLAYER), encoding="utf-8")

    def measure(self, pack, *arguments):
        """The exit code and what was printed."""
        # The root hash of a pack is at 0x24
        (self.folder / "GALAXY.GXP").write_text(pack.ljust(0x24) + pack.ljust(20, "."))
        start = play.subprocess.Popen
        self.runs = 0

        def popen(command, **options):
            self.runs += 1
            return start([sys.executable, str(self.player), *map(str, command[1:])], **options)

        printed = io.StringIO()
        with (mock.patch.object(sys, "argv", ["measure.py", "--pack", str(self.folder), "--out", str(self.out), "--build", str(self.folder), *arguments]),
              mock.patch.object(play, "program", lambda folder: "player"), mock.patch.object(play, "check_build", lambda build: True),
              mock.patch.object(play.subprocess, "Popen", popen), contextlib.redirect_stdout(printed)):
            code = measure.main()
        return code, printed.getvalue()

    def report(self, target):
        return (self.out / target / "report.txt").read_text(encoding="utf-8")

    def test_one_that_plays(self):
        code, printed = self.measure("good", "AGalaxy:2")
        self.assertEqual(code, 0)
        self.assertIn("AGalaxy:2: got to AGalaxy at 6.0 s, it plays\n", printed)
        report = self.report("AGalaxy-2")
        self.assertRegex(report, r"scene\.gddr +1,000 +800 +200 +100 +700 +800 +5  3\n")
        self.assertRegex(report, r"hit sensors +20 +7  6 of 10, one of 2\n")
        self.assertIn("3 times: a method nobody knows", report)
        self.assertNotIn("failed:", report)
        self.assertEqual(sorted(p.name for p in (self.out / "AGalaxy-2").iterdir()), ["boot.log", "callers.txt", "last-not-plain.png", "last.png", "report.txt", "result.json"])

    def test_who_has_the_memory(self):
        """The stationed heaps after the start, the others at the end of a scene or of the run."""
        self.measure("good", "AGalaxy")
        text = (self.out / "AGalaxy" / "callers.txt").read_text(encoding="utf-8")
        self.assertRegex(text, r"== stationed\.napa, after the start, by what the scene was making ==\n.*\n +5,000 +3  Fonts::init\(int, int\)\n")
        self.assertRegex(text, r"== scene\.napa, at the end of the run, by what the scene was making ==\n.*\n +2,345 +6  Kuribo::init\(JMapInfoIter const&\)\n")
        self.assertRegex(text, r"by the function that asked for the memory ==\n.*\n +1,234 +2  operator new")
        self.assertNotRegex(text, "Early|Late")

    def test_too_little_memory(self):
        code, printed = self.measure("memory", "AGalaxy")
        self.assertEqual(code, 1)
        self.assertIn("(last loaded: /ObjectData/19.arc), out of memory: heap scene.gddr, asked 64 bytes, 10 free, 10 in one piece, by Kuribo::init(JMapInfoIter const&). "
                      "with more room: got to AGalaxy at 6.0 s, it plays", printed)
        report = self.report("AGalaxy")
        self.assertRegex(report, r"scene\.gddr +1,000 +1,500 +-500 .*TOO SMALL")
        self.assertIn("WITH MORE ROOM THAN A CONSOLE HAS", report)
        self.assertIn("  [load] /ObjectData/5.arc", report)
        self.assertNotIn("  [load] /ObjectData/4.arc", report)
        self.assertIn("  [mem] id=scene.napa", report)
        self.assertTrue((self.out / "AGalaxy" / "more-room" / "last.png").exists())

    def test_other_endings(self):
        for pack, words in (("null", "crash: a null pointer, 12 bytes behind it, in Tico::exeWait(), called by Tico::control()\n"),
                            ("hang", "stands still: nothing new for too long\n"),
                            ("refused", "the program stopped itself: a model is damaged: byte 12, in gxb::model::check_model(void const*) (at /A.arc/a.bdl, byte 12)\n"),
                            ("font", "out of memory: heap scene.gddr, asked 4,000 bytes, 10 free, 10 in one piece, for /Font.arc. with more room"),
                            ("boot", "the start stopped: GALAXY.GXP is damaged. Copy it again. Code P11\n")):
            with self.subTest(pack):
                code, printed = self.measure(pack, "title")
                self.assertEqual(code, 1)
                self.assertIn(words, printed)
                self.assertEqual("WITH MORE ROOM" in self.report("title"), pack == "font")
                self.assertEqual("  /A.arc, its list\n" in self.report("title"), pack == "refused")
        self.assertIn("last place: [script] place logo", self.report("title"))

    def test_all_stages(self):
        code, printed = self.measure("memory", "all", "title", "AGalaxy:all", "--jobs", "2")
        self.assertEqual(code, 1)
        self.assertIn("4 targets\n", printed)
        overview = (self.out / "overview.txt").read_text(encoding="utf-8")
        self.assertIn("1 of 4 play with the memory of a console", overview)
        self.assertIn("3 times: out of memory: heap scene.gddr, asked N, N, N, by Kuribo::init(JMapInfoIter const&)\n  AGalaxy:1 AGalaxy:2 BGalaxy:1\n", overview)
        self.assertRegex(overview, r"scene\.gddr:\n +1,500 of +1,000\+ AGalaxy:1  TOO SMALL")
        with (self.out / "numbers.csv").open(encoding="utf-8") as file:
            rows = list(csv.DictReader(file))
        self.assertIn(("BGalaxy:1", "1", "now", "scene.gddr", "1000", "1500"),
                      [(r["target"], r["more_room"], r["scene"], r["name"], r["has"], r["peak"]) for r in rows])
        self.measure("good", "stages")
        self.assertIn("2 of 2 play", (self.out / "overview.txt").read_text(encoding="utf-8"))
        # Not even the title fits: the list is there all the same
        self.assertIn("3 targets", self.measure("narrow", "all", "--no-more-room")[1])
        with self.assertRaisesRegex(SystemExit, "no such stage. They have AGalaxy BGalaxy"):
            self.measure("good", "CGalaxy:all")

    def test_going_on_after_a_stop(self):
        def stopped(jobs):
            for i, job in enumerate(completed(jobs)):
                if i == 2:
                    raise KeyboardInterrupt
                yield job

        completed = measure.as_completed
        with mock.patch.object(measure, "as_completed", stopped), self.assertRaisesRegex(SystemExit, "stopped after 2 of 3"):
            self.measure("memory", "all")
        self.assertIn("0 of 2 play", (self.out / "overview.txt").read_text(encoding="utf-8"))
        # The list of stages, and what was done; one that nobody waited for may have been done too
        code, printed = self.measure("memory", "all")
        self.assertLessEqual(self.runs, 2)
        self.assertGreaterEqual(printed.count("[from before]"), 2)
        self.assertIn("0 of 3 play", (self.out / "overview.txt").read_text(encoding="utf-8"))
        first = (self.out / "overview.txt").read_text(encoding="utf-8"), (self.out / "numbers.csv").read_text(encoding="utf-8")
        self.assertEqual(self.measure("memory", "all")[0], 1)
        self.assertEqual(self.runs, 0)
        self.assertEqual(first, ((self.out / "overview.txt").read_text(encoding="utf-8"), (self.out / "numbers.csv").read_text(encoding="utf-8")))
        # Not with other limits, another pack or another program, and not if somebody says so
        for arguments in (("--again",), ("--patience", "50"), ()):
            with self.subTest(arguments):
                self.measure("memory", "AGalaxy:1", *arguments)
                self.assertEqual(self.runs, 2)
        self.measure("good", "AGalaxy:1")
        self.assertEqual(self.runs, 1)
        (self.folder / "default.xbe").write_bytes(b"XBEH2")
        self.measure("good", "AGalaxy:1")
        self.assertEqual(self.runs, 1)

    def test_a_run_that_was_ended_from_outside(self):
        for _ in range(2):
            self.assertIn("the player ended with 3", self.measure("killed", "title")[1])
            self.assertEqual(self.runs, 1)

    def test_without_more_room(self):
        self.assertNotIn("with more room", self.measure("memory", "AGalaxy", "--no-more-room")[1])
        self.assertEqual(self.runs, 1)
        self.measure("memory", "AGalaxy", "--no-more-room")
        self.assertEqual(self.runs, 0)
        # Then with it: the second run is still missing
        self.assertIn("with more room", self.measure("memory", "AGalaxy")[1])
        self.assertEqual(self.runs, 2)
        self.measure("memory", "AGalaxy", "--no-more-room")
        self.assertEqual(self.runs, 0)
        self.assertIn("AGalaxy: with more room: got to", self.measure("memory", "AGalaxy", "--more-room")[1])
        self.assertEqual(self.runs, 1)

    def test_what_it_refuses(self):
        for arguments in (("no name",), ("AGalaxy:12",), ("title", "--out", str(ROOT / "build-measure"))):
            with self.subTest(arguments), self.assertRaises(SystemExit):
                self.measure("good", *arguments)
        self.assertFalse((ROOT / "build-measure").exists())


if __name__ == "__main__":
    unittest.main()
