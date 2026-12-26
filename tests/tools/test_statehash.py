"""tools/statehash.py on made-up runs. The hash itself is tested on the made-up console: tests/console/run.py."""
import contextlib
import io
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import statehash

HEAD = struct.pack("<4s3I", b"GXSH", 1, 8, 44)


def start(number, name):
    return struct.pack("<3I32s", number, statehash.START, 0, name)


def run(scenes, change=None):
    """scenes: (name, steps). change: (scene, step, part) from where on that part is another"""
    data = HEAD
    for number, (name, steps) in enumerate(scenes, 1):
        data += start(number, name)
        for step in range(steps):
            parts = [step * 8 + part for part in range(8)]
            if change and change[0] == number and step >= change[1]:
                parts[change[2]] += 1000
            data += struct.pack("<11I", number, step, 5, *parts)
    return data


class StateHash(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)

    def main(self, *runs):
        for name, data in zip("ab", runs):
            (self.folder / name).mkdir(exist_ok=True)
            (self.folder / name / "state.bin").write_bytes(data)
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = statehash.main([str(self.folder / name) for name, _ in zip("ab", runs)])
        return code, out.getvalue()

    def test_the_same(self):
        scenes = [(b"Logo", 5), (b"FileSelect", 9)]
        self.assertEqual(self.main(run(scenes), run(scenes)), (0, "the same: 14 steps in 2 scenes\n"))
        code, words = self.main(run(scenes), run([(b"Logo", 5), (b"FileSelect", 7)]) + b"half a record")
        self.assertEqual((code, words.splitlines()[0]), (0, "the same: 12 steps in 2 scenes"))
        self.assertIn("one goes on for 2 more steps", words)

    def test_first_step_and_part(self):
        scenes = [(b"Logo", 5), (b"SomeGalaxy", 9)]
        code, words = self.main(run(scenes), run(scenes, (2, 3, 4)))
        self.assertEqual((code, words.splitlines()[0]), (1, "different from step 3 of scene 2, SomeGalaxy, on: places"))
        self.assertIn("SomeGalaxy+3f state", words)

    def test_other_scenes(self):
        first = run([(b"Logo", 5), (b"A", 3)])
        self.assertEqual(self.main(first, run([(b"Logo", 5), (b"B", 3)])), (1, "different: scene 2 is A in the first and B in the second\n"))
        code, words = self.main(first, run([(b"Logo", 4), (b"A", 3)]))
        self.assertEqual((code, "has 5 steps in the first and 4 in the second" in words), (1, True))

    def test_nothing_to_compare_is_no_success(self):
        good = run([(b"Logo", 5)])
        for bad in (HEAD, b"", b"GXSH" + bytes(60), run([(b"Logo", 0)]), good + good[16:], HEAD + good[60:]):
            self.assertEqual(self.main(good, bad)[0], 2, bad[:20])
        self.assertEqual(statehash.main([str(self.folder / "nowhere")]), 2)

    def test_actors(self):
        name = "マリオ".encode("cp932").hex()
        line = "2 3 {} {}- 00 1 0 7 " + " ".join(["3f800000"] * 14) + " {}\n"
        a = statehash.actors(line.format(4, name, "00000000") + line.format(5, "", "00000000"))
        b = statehash.actors(line.format(4, name, "80000000") + line.format(6, "", "00000000"))
        self.assertEqual(statehash.compare_actors(a, a), [])
        self.assertEqual(statehash.compare_actors(a, b), ["scene 2 step 3, actor 4 マリオ: gravity z 0 / -0", "scene 2 step 3, actor 5 : lives only in the first",
                                                          "scene 2 step 3, actor 6 : lives only in the second"])


if __name__ == "__main__":
    unittest.main()
