"""Tests of tools/owner/roam.py: what it makes of the log and the pictures of a run. That it finds a crash, a hang and a leak in the game is
tested in tests/console/run.py, step "roam"."""
import sys
import types
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools" / "owner")]
import roam  # noqa: E402


def report(step, free, stage="AGalaxy:1"):
    return f"[roam] step {step} in {stage}: at 1 2 3, to thing 4, way 5, free 356 0 0 0 {free} 1000"


def run(log=(), pictures=(), late=()):
    return types.SimpleNamespace(log=list(log), pictures=list(pictures), late=list(late))


class Case(unittest.TestCase):
    def test_a_leak(self):
        kilobytes = [1000, 980, 960, 940]
        found = roam.losses([report(600 * i, n * 1024) for i, n in enumerate(kilobytes, 1)])
        self.assertEqual(found, [(2400, "scene.napa gets fuller and fuller: 61,440 bytes in 3 reports")])

    def test_no_leak(self):
        for name, log in (("given back in between", [report(i, n * 1024) for i, n in enumerate((1000, 960, 990, 950, 980, 940))]),
                          ("another scene", [report(1, 900 << 10), report(2, 880 << 10), "[roam] step 3: now in AGalaxy:1", report(4, 860 << 10), report(5, 840 << 10)]),
                          ("little", [report(i, 100000 - i * 100) for i in range(9)]),
                          ("one large piece", [report(1, 900 << 10), report(2, 500 << 10), report(3, 500 << 10), report(4, 500 << 10)])):
            with self.subTest(name):
                self.assertEqual(roam.losses(log), [])

    def test_a_picture_that_stays(self):
        watch, black = roam.Watch(None), bytes(12)
        others = [bytes([100 + i]) * 12 for i in range(3)]
        for number, data in enumerate([others[0], others[1], *[others[2]] * 9, *[black] * 5, others[0]]):
            watch.image(number, 2, 2, data)
        at = [(number, number * 2.0) for number in range(20)]
        self.assertEqual(list(watch.stays(at)), [(4.0, "the picture stays the same for 16 s"), (22.0, "the picture stays black for 8 s")])

    def test_notes(self):
        log = ["[load] /A/B.arc: 10 bytes in 1 files", "[roam] step 60 in AGalaxy:1: x", "[bind] Kuribo, 00000001: velocity 1.0", "[bind] Kuribo, 000000ff: velocity 2.5",
               "[bind] the most steps so far: 12, movement 1.0", "gx: a thing 12 nobody knows", "gx: copy_filter: the copy filter is ignored", "words: 12 messages speak of the pad"]
        found = roam.findings(run(log), roam.Watch(None))
        self.assertEqual([(place, words) for place, words, _ in found],
                         [("step 60", "[bind] Kuribo, 00000001: velocity 1.0 (2 times)"), ("step 60", "gx: a thing 12 nobody knows")])

    def test_a_full_heap(self):
        """Only what a stationed heap is asked for itself: one that lies in it has its memory already."""
        found = roam.findings(run(late=[("stationed.napa/inner", 24, 1, "clone"), ("system.game_heap", 24, 1, "count"), ("stationed.gddr", 416, 1, "Pool::take")]), roam.Watch(None))
        self.assertEqual([words for _, words, _ in found], ["stationed.gddr was asked for 416 bytes after the start, when it has no more than it holds: Pool::take"])

    def test_the_way(self):
        log = ["[roam] step 0: now in AstroDome:1", "[roam] step 135: menu 17", "[roam] step 197: menu 16", "[roam] step 5: menu 6", "[roam] step 854: now in AGalaxy:2",
               "[roam] step 900: set down at 1 2 3", "[options] open", "[roam] step 950: a miss"]
        self.assertEqual(roam.way_of(log), ["AstroDome:1", "(galaxies)", "(stars)", "AGalaxy:2", "(options)", "miss"])

    def test_names(self):
        lines = ["AGalaxy-1-3: audio: /AudioRes/SMR.szs isn't there, in B::one(int), called by AGalaxy:1, \u30de\u30ea\u30aa", "way-1: AstroDome:1 > (stars)", "Tico.arc/tico.bdl, byte 4"]
        text = "\n".join(roam.without_names(lines, {"AGalaxy"}))
        for name in ("AGalaxy", "SMR", "Audio", "tico", "Tico", "\u30de"):
            self.assertNotIn(name, text)
        for kept in ("B::one(int)", "way-1: dome:1 > (stars)", "byte 4", "stage-"):
            self.assertIn(kept, text)

    def test_the_script(self):
        options = types.SimpleNamespace(warps=True, luigi=False, line=[])
        self.assertTrue(roam.Piece("way", 11, options).script.endswith("stage AstroDome 1\nstage+1 roam 11 warps\n"))
        piece = roam.Piece("AGalaxy:2", 3, options)
        self.assertEqual(piece.name, "AGalaxy-2-3")
        self.assertTrue(piece.script.endswith("stage AGalaxy 2\nstage+1 roam 3 warps home\n"))


if __name__ == "__main__":
    unittest.main()
