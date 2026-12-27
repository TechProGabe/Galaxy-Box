"""Tests of tools/costs.py: whose counts are whose, and what two runs differ in."""
import contextlib
import io
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import costs  # noqa: E402

SYMBOLS = types.SimpleNamespace(find=lambda at: (0, "walk") if at < 0x100 else (0, "spin(int)") if at < 0x200 else None)


def played(more=0):
    return types.SimpleNamespace(counted=(10, 20), under={0x10: 0.75}, costs=[(0x10, 100 + more, 0, 5, 1), (0x20, 100, 10, 0, 0), (0x110, 50, 0, 0, 0), (0x900, 10, 0, 0, 0)])


def said(*arguments):
    out = io.StringIO()
    with mock.patch.object(sys, "argv", ["costs.py", *map(str, arguments)]), contextlib.redirect_stdout(out):
        code = costs.main()
    return code, out.getvalue()


class Test(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.a, self.b = Path(folder.name) / "a", Path(folder.name) / "b"
        for where, more in ((self.a, 0), (self.b, 30)):
            where.mkdir()
            (where / "costs.txt").write_text(costs.by_function(played(more), SYMBOLS), encoding="utf-8")

    def test_whose(self):
        read = costs.Costs(self.a)
        self.assertEqual((read.pictures, read.steps), (10, 20))
        self.assertEqual(read.functions["walk"], [20, 1, 0.5, 0.1, 0.75])
        self.assertEqual(read.functions["spin(int)"], [5, 0, 0, 0, 0])
        self.assertEqual(read.functions["(elsewhere)"], [1, 0, 0, 0, 0])

    def test_one(self):
        code, text = said(self.a)
        self.assertEqual(code, 0)
        self.assertIn("10 pictures, 2.00 steps each. A picture: 26 instructions, 1 divisions", text)
        self.assertLess(text.index("walk"), text.index("spin(int)"))

    def test_two(self):
        text = said(self.a, self.b / "costs.txt", "--top", "1")[1]
        self.assertRegex(text, r"\+3 +\+3 +\+0  walk\n$")


if __name__ == "__main__":
    unittest.main()
