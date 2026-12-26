# SPDX-License-Identifier: GPL-3.0-or-later
"""How tests/console/run.py runs its steps, with made-up ones and no game."""
import contextlib
import importlib.util
import io
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parents[1] / "console"
sys.path.insert(0, str(HERE))
spec = importlib.util.spec_from_file_location("console_run", HERE / "run.py")
steps = importlib.util.module_from_spec(spec)
spec.loader.exec_module(steps)


class Steps(unittest.TestCase):
    def go(self, jobs, **made_up):
        class Options:
            out = None
        real, steps.STEPS = steps.STEPS, {name: (function, False) for name, function in made_up.items()}
        try:
            with contextlib.redirect_stdout(io.StringIO()) as said:
                failed = steps.go(steps.Suite(Options, None), list(made_up), jobs)
        finally:
            steps.STEPS = real
        return failed, said.getvalue()

    def test_others_go_on(self):
        def breaks(s):
            s.say("before it")
            None.nothing

        def leaves(s):
            sys.exit("no compiler")

        def wrong(s):
            s.fail("it is green")

        for jobs in 1, 3:
            failed, said = self.go(jobs, breaks=breaks, leaves=leaves, wrong=wrong, good=lambda s: s.say("I ran"))
            self.assertEqual(failed, 3)
            for words in ("before it\nFAILED: breaks: AttributeError: ", "(test_console_steps.py:", "FAILED: leaves: SystemExit: no compiler", "FAILED: wrong: it is green",
                          "I ran\n", "FAILED: 3 of 4 steps: "):
                self.assertIn(words, said)

    def test_shared(self):
        """What several steps look at is made once, and when that fails, each of them fails."""
        made = []

        def make():
            made.append(1)
            raise RuntimeError("the game stopped")

        def asks(s):
            s.suite.once("start", make)
        failed, said = self.go(2, a=asks, b=asks, c=lambda s: s.suite.once("other", lambda: made.append(2)))
        self.assertEqual((failed, sorted(made), said.count("the game stopped")), (2, [1, 2], 2))
        failed, said = self.go(1, a=lambda s: None)
        self.assertEqual(failed, 0)
        self.assertIn("all ok, 1 steps", said)


if __name__ == "__main__":
    unittest.main()
