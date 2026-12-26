"""Run with: python3 -m unittest discover -s tests/tools"""

import re
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import make_art  # noqa: E402


class MakeArt(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.files = make_art.make_all()
        cls.w, cls.h, cls.atlas = cls.files["prompts.png"]
        cls.rects = {m[0]: tuple(map(int, m[1:])) for m in
                     re.findall(r"P\((\w+), (\d+), (\d+), (\d+), (\d+)\)", cls.files["prompts.h"])}

    def test_committed_files_match(self):
        self.assertEqual(make_art.check(self.files, make_art.ASSETS), [])

    def test_check_notices_changes(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            w, h, px = self.files["save_image.png"]
            want = {"save_image.png": (w, h, px)}
            self.assertEqual(make_art.check(want, tmp), ["save_image.png"])
            (tmp / "save_image.png").write_bytes(make_art.png_encode(w, h, px))
            self.assertEqual(make_art.check(want, tmp), [])
            (tmp / "save_image.png").write_bytes(make_art.png_encode(w, h, bytes([px[0] ^ 1]) + px[1:]))
            self.assertEqual(make_art.check(want, tmp), ["save_image.png"])
            (tmp / "save_image.png").write_bytes(b"\x89PNG\r\n\x1a\nbroken")
            self.assertEqual(make_art.check(want, tmp), ["save_image.png"])

    def test_no_platform_maths(self):
        """The C library's sin, exp and pow differ between systems in the last bit."""
        code = (ROOT / "tools" / "make_art.py").read_text(encoding="utf-8").split('"""', 2)[2]
        self.assertEqual(set(re.findall(r"math\.(\w+)", code)), {"sqrt"})
        self.assertNotRegex(code, r"\*\* ?[\d.(a-z]|\bpow\(|import random")

    def test_portable_maths(self):
        for deg, s, c in ((0, 0, 1), (30, 0.5, 0.75 ** 0.5), (90, 1, 0), (180, 0, -1), (270, -1, 0), (-90, -1, 0), (720, 0, 1)):
            got = make_art.sincos(make_art.PI * deg / 180)
            self.assertAlmostEqual(got[0], s, places=9)
            self.assertAlmostEqual(got[1], c, places=9)
        self.assertAlmostEqual(make_art.ln(10), 2.302585092994046, places=12)
        self.assertAlmostEqual(make_art.ln(0.01), -4.605170185988091, places=12)

    def test_icons(self):
        for name, size in (("title_image.png", 128), ("save_image.png", 64)):
            w, h, px = self.files[name]
            self.assertEqual((w, h), (size, size))
            self.assertEqual(set(px[3::4]), {255})

    def test_atlas(self):
        for n in (self.w, self.h):
            self.assertEqual(n & (n - 1), 0)
        colours = {self.atlas[i:i + 4] for i in range(0, len(self.atlas), 4)}
        self.assertLessEqual(len(colours), 256)

    def test_every_prompt_is_there(self):
        self.assertEqual(set(self.rects), set(
            "A B X Y BLACK WHITE START BACK LTRIGGER RTRIGGER LSTICK RSTICK LSTICK_CLICK RSTICK_CLICK "
            "DPAD DPAD_UP DPAD_DOWN DPAD_LEFT DPAD_RIGHT".split()))

    def test_prompts_fit(self):
        alpha, used = self.atlas[3::4], set()
        for name, (x0, y0, x1, y1) in self.rects.items():
            with self.subTest(name):
                self.assertTrue(all(v % 4 == 0 for v in (x0, y0, x1, y1)), "DXT blocks are 4x4")
                l, r, t, b = min(x0, x1), max(x0, x1), min(y0, y1), max(y0, y1)
                self.assertTrue(0 <= l < r <= self.w and 0 <= t < b <= self.h)
                self.assertTrue(any(alpha[y * self.w + x] for y in range(t, b) for x in range(l, r)))
                self.assertFalse(any(alpha[y * self.w + r - 1] for y in range(t, b)), "last column must be clear")
                self.assertFalse(any(alpha[(b - 1) * self.w + x] for x in range(l, r)), "last row must be clear")
                if x0 < x1 and y0 < y1:
                    box = {(x, y) for x in range(l, r) for y in range(t, b)}
                    self.assertFalse(box & used, "overlaps another prompt")
                    used |= box


if __name__ == "__main__":
    unittest.main()
