"""Tests of tools/prof.py: the format of prof.bin, what is counted for whom, and that a wrong map is refused."""
import contextlib
import io
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import prof  # noqa: E402

BUILD = "1.2.3 0123456789 release"
MAP = """Address  Size     Align Out     In      Symbol
00001000 00003000  4096 .text
00001000 00000100    16         game.dir/default.exe.lto.Mario.cpp.obj:(.text$walk)
00001000 00000000     0                 _walk
00001100 00000100    16         game.dir/default.exe.lto.Coin.cpp.obj:(.text$spin)
00001100 00000000     0                 _spin
00002000 00000010    16         hw.dir/log.cpp.obj:(.text$gxb_log)
00002000 00000000     0                 _gxb_log
00002010 00000010    16         hw.dir/crash.cpp.obj:(.text$gxb_crash_guard)
00002010 00000000     0                 _gxb_crash_guard
00002020 00000010    16         hw.dir/crash.cpp.obj:(.text$gxb_fatal)
00002020 00000000     0                 _gxb_fatal
00003000 00000000     1                 gxb_build_id=""" + BUILD + "\n"
WALK, SPIN = 0x11000, 0x11100
MAIN, AUDIO = 0, 5


def special(what, number=0):
    return 3 << 30 | what << 24 | number


def name(slot, text):
    return [special(prof.NAME, slot), *struct.unpack("<4I", text.encode().ljust(16, b"\0"))]


def sample(slot, address, kernel=False):
    return kernel << 29 | slot << 24 | address


def file(words, build=BUILD):
    head = prof.MAGIC + f"build {build}, image 00010000-00700000, marks 00012000 00012010 00012020".encode()
    return head.ljust(prof.HEAD, b"\0") + struct.pack(f"<{len(words)}I", *words)


NAMES = [*name(MAIN, "main"), *name(AUDIO, "audio")]
END = [special(prof.END), 100, 104, 100, 0, 4, 0, 1040]


class Prof(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        (self.folder / "default.map").write_text(MAP, encoding="utf-8")

    def run_it(self, data, *options):
        (self.folder / "prof.bin").write_bytes(data)
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = prof.main([str(self.folder / "prof.bin"), "--map", str(self.folder / "default.map"), *options])
        return code, out.getvalue(), err.getvalue()

    WORDS = [*NAMES, *[sample(MAIN, WALK + i) for i in range(60)], special(prof.LATE, 4), *[sample(MAIN, SPIN, True)] * 20,
             *[sample(AUDIO, SPIN + 0x20)] * 8, sample(MAIN, 0, True), special(prof.UNREADABLE, AUDIO), *[special(prof.NOBODY)] * 10]

    def test_shares(self):
        code, out, err = self.run_it(file([*self.WORDS, *END]))
        self.assertEqual((code, err), (0, ""))
        self.assertIn("0.1 s, a sample every 1 ms: the game's own thread 77.9%, other threads 8.7%, nobody 9.6%, not seen 3.8%", out)
        self.assertIn("Not seen: 4 ms", out)
        own, others = out.split("The game's own thread (main), 81 samples")[1].split("All other threads: audio 8.7%, 9 samples")
        self.assertRegex(own, r"74\.1% +9\.7 +576\.9  walk  \(Mario\.cpp\)")
        self.assertRegex(own, r"24\.7% .* kernel, for spin  \(Coin\.cpp\)")
        self.assertIn("kernel, for (caller not found)", own)
        self.assertRegex(others, r"88\.9% .* spin  \(Coin\.cpp\)")
        self.assertIn("(place not readable)", others)

    def test_options(self):
        data = file([*self.WORDS, *END])
        self.assertIn("1 more", self.run_it(data, "--top", "2")[1])
        self.assertIn("Thread audio, 9 samples", self.run_it(data, "--threads")[1])
        _, out, _ = self.run_it(data, "--inside", "walk")
        self.assertRegex(out, r"walk: 60 samples\n +26\.7%  \+0x0 .*\n +26\.7%  \+0x10 ")
        self.assertEqual(self.run_it(data, "--inside", "nothing")[0], 1)
        out = self.run_it(data, "--from", "0.064", "--to", "0.084")[1]  # the late ticks count, so this is all in the kernel
        self.assertIn("(main), 20 samples", out)
        self.assertRegex(out, r"100\.0% +0\.0 1000\.0  kernel, for spin")

    def test_what_a_console_may_leave(self):
        self.assertIn("has no end", self.run_it(file(self.WORDS)[:-6])[1])  # turned off in the middle of a write
        self.assertIn("has no end", self.run_it(file(self.WORDS) + bytes(4) + struct.pack("<I", END[0]))[1])
        self.assertIn("LOST: 7", self.run_it(file([*self.WORDS, special(prof.END), 100, 104, 100, 0, 4, 7, 1040]))[1])
        self.assertIn("DOUBT", self.run_it(file([*self.WORDS, special(prof.END), 100, 104, 0, 0, 4, 0, 1040]))[1])
        self.assertIn("For 3 samples", self.run_it(file([*self.WORDS, special(prof.END), 100, 104, 100, 3, 4, 0, 1040]))[1])
        self.assertEqual(self.run_it(file([1 << 30]))[0], 1)
        self.assertEqual(self.run_it(b"something else")[0], 1)
        self.assertEqual(self.run_it(file([]))[0], 0)

    def test_jumps_to_the_kernel(self):
        """Behind the last function of .text, where the map has no line. Elsewhere a place without a function stays one."""
        data = file([*NAMES, *[sample(MAIN, 0x13FFA)] * 3, sample(MAIN, 0x15000), *END])
        out = self.run_it(data)[1]
        self.assertRegex(out, r"75\.0% .*  \(on the way into the kernel\)")
        self.assertRegex(out, r"25\.0% .*  \(not in the map\)")

    def test_wrong_map(self):
        data = file([*self.WORDS, *END], build="1.2.2 0123456789 release")
        code, out, err = self.run_it(data)
        self.assertEqual((code, out), (3, ""))
        self.assertIn("from build", err)
        self.assertEqual(self.run_it(data, "--force")[0], 0)


if __name__ == "__main__":
    unittest.main()
