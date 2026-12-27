"""tools/owner/scenes.py on made-up runs. With the game: the step `scenes` of tests/console/run.py."""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools" / "owner"), str(Path(__file__).resolve().parent)]
import play  # noqa: E402
import scenes  # noqa: E402
from test_statehash import run as states  # noqa: E402


def name(text):
    return text.encode("cp932").hex()


def line(what, x="3f800000"):
    return f"1 4 7 {name(what)}- 00 1 0 7 " + " ".join([x] + ["3f800000"] * 14) + "\n"


def played(steps="after 40 steps in 9 ms", x="3f800000", flare="3f800000", used=5, change=None):
    result = play.Played()
    result.log = [f"[demo] {name('出現')}: fast", "[skip] Start was held", f"[demo] {name('会話')}: a talk", f"[skip] the scene is over, {steps}"]
    result.points = {"demo1": 12.5, "demo2": 14.0}
    result.states = states([(b"A", 9)], change)
    result.details = (line("マリオ", x) + line("グレア（円形）", flare).replace("1 4 7", "1 4 8")).encode()
    result.heaps = [("A", 1, {"used": 1, "blocks": 1}), ("now", 1, {"used": used, "blocks": 2})]
    return result


class Scenes(unittest.TestCase):
    def test_the_log(self):
        one, two = scenes.scenes_of(played())
        self.assertEqual((one.name, one.how, one.end, one.start), ("出現", "fast", "is over, after 40 steps in 9 ms", 12.5))
        self.assertEqual((two.name, two.how, two.end), ("会話", "a talk", ""))

    def test_the_same(self):
        self.assertEqual(scenes.differences(played(), played("after 40 steps in 700 ms", flare="40000000")), ([], 9))

    def test_each_difference(self):
        for other, words in ((dict(steps="after 41 steps in 9 ms"), "the scenes: "), (dict(x="40000000"), "the actors at the end: 1 differ"),
                             (dict(used=6), "the memory in use at the end: "), (dict(change=(1, 3, 4)), "from step 3 of A on: places from step 3")):
            wrong, _ = scenes.differences(played(), played(**other))
            self.assertEqual((len(wrong), wrong[0][:len(words)]), (1, words))

    def test_nothing_is_no_success(self):
        empty = played()
        empty.details, empty.heaps = b"", []
        self.assertEqual(len(scenes.differences(empty, empty)[0]), 2)

    def test_the_script_is_short_enough(self):
        self.assertLess(len(scenes.held(range(1, scenes.MOST + 1)).splitlines()), 100)  # of 160 lines, and 8 KB


if __name__ == "__main__":
    unittest.main()
