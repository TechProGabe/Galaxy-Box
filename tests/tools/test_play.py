#!/usr/bin/env python3
"""Tests of tools/play.py and tools/owner/check_heap.py when the player dies: python3 -m unittest tests/tools/test_play.py.

The player here is Python with a few lines of text. SPDX-License-Identifier: GPL-3.0-or-later
"""
import contextlib
import io
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools" / "owner")]
import check_heap  # noqa: E402
import play  # noqa: E402

PICTURES = "".join(f"log line {n}\npicture {n} {n / 30} 2 100 5 300 0 1\n" for n in range(1, 8))


class WithFolder(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="gxb-play-")
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name).resolve()


class Cut(WithFolder):
    def played(self, says, end):
        player = self.folder / "player.py"
        player.write_text(f"import os, signal, sys\nsys.stdout.buffer.write({says.encode()!r})\nsys.stdout.flush()\n{end}\n", encoding="utf-8")
        return play.play(sys.executable, player, "pack", "stage+1", 0, "")

    def test_in_a_line(self):
        run = self.played(PICTURES + "picture 8 0.2", "os._exit(3)")
        self.assertIn("the player ended with 3 after 7 pictures, 0.2 s, in the middle of a line", run.failed)
        self.assertIn("line 7", run.failed)
        self.assertEqual((run.broken, len(run.pictures)), (3, 7))

    def test_in_the_states(self):
        run = self.played(PICTURES + "states 100\nabc", "os._exit(0)")
        self.assertIn("in the middle of", run.failed)

    @unittest.skipIf(os.name == "nt", "there are no such signals")
    def test_signal(self):
        run = self.played(PICTURES, "os.kill(os.getpid(), signal.SIGKILL)")
        self.assertIn("signal 9 (SIGKILL)", run.failed)

    def test_whole(self):
        run = self.played(PICTURES + "states 3\nabcend 1.5 7\n", "")
        self.assertEqual((run.failed, run.states, run.end), ("", b"abc", 1.5))

    def test_what_the_game_says_stays(self):
        self.assertEqual(self.played("failed 1.0 s: no memory|at main\n", "os._exit(1)").failed, "1.0 s: no memory\nat main")


class Heap(WithFolder):
    """check_heap.py with one of its three runs dead: it says which, and the others are compared, and not played again."""

    def test_one_dies(self):
        folder = self.folder
        (folder / "default.xbe").write_bytes(b"program")
        (folder / "GALAXY.GXP").write_bytes(b"pack")
        played = []

        def fake(exe, build, pack, until, every, script, image, more):
            fresh = next(word for word in more if word.startswith("fresh=")).removeprefix("fresh=")
            played.append(fresh)
            run = play.Played()
            run.log = ["[fresh] 12 blocks"]
            if fresh == "42c80000" and played.count(fresh) == 1:
                run.failed = play.how_it_ended(-11) + "\nthe last words"
            return run

        def check():
            said = io.StringIO()
            with (mock.patch.object(play, "play", fake), mock.patch.object(play, "program", lambda folder: "player"),
                  mock.patch.object(play, "check_build", lambda build: True),
                  mock.patch.object(check_heap.statehash, "read"), mock.patch.object(check_heap.statehash, "compare", lambda a, b: None),
                  contextlib.redirect_stdout(said)):
                code = check_heap.main(["--pack", str(folder / "GALAXY.GXP"), "--build", str(folder), "--stage", "EggStarGalaxy:1", "--out", str(folder / "out")])
            return code, said.getvalue()

        code, said = check()
        self.assertEqual(code, 1)
        self.assertIn("-- 100.0: stopped: ", said)
        self.assertIn("the last words", said)
        self.assertIn("== 0: the same", said)
        self.assertEqual(sorted(played), ["00000000", "42c80000", "dddddddd"])
        self.assertIn("the last words", (folder / "out" / "100.0" / "boot.log").read_text(encoding="utf-8"))
        code, said = check()
        self.assertEqual((code, played[3:]), (0, ["42c80000"]))  # only the one that hadn't ended is played again


if __name__ == "__main__":
    unittest.main()
