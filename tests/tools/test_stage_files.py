"""tools/stage_files.py on made-up lists: the tables of the game are read from its source, so this needs `petari.py sync`."""
import io
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import stage_files  # noqa: E402

LOADED = """# Bytes on the Wii, CPU, GPU, path
0 10 1 StageData/AGalaxy.arc
0 20 2 StageData/BZone.arc
0 100 0 ObjectData/TicoComet.arc
0 1000 0 ObjectData/AstroDomeKitchen.arc
0 5000 0 ObjectData/AstroDomeWell.arc
0 0 10000 ObjectData/MadePlanet.arc
0 0 20000 ObjectData/MadePlanetLow.arc
0 100000 0 LayoutData/MapGrandGalaxy.arc
0 200000 0 ObjectData/Rosetta.arc
0 400000 0 ObjectData/PrologueStarSteward.arc
0 800000 0 ObjectData/MercatorFixParts04.arc
"""
PLACED = """# made up
scenario agalaxy 1 AGalaxy=1 BZone=1
scenario agalaxy 2 AGalaxy=1 BZone=5
placed agalaxy 0 AstroDome - 3 1
placed agalaxy 0 ButlerMap - - 1
placed agalaxy 0 MadePlanet - - 1
placed bzone 2 MercatorFixParts 4 - 2
placed bzone 2 Rosetta - - 1
placed bzone 3 TicoComet - - 1
"""


@unittest.skipUnless(stage_files.GAME.is_dir(), "needs the game's source")
class StageFiles(unittest.TestCase):
    def run_it(self, *more):
        with tempfile.TemporaryDirectory() as folder:
            report = Path(folder) / "census.md"
            report.with_suffix(".loaded.txt").write_text(LOADED, encoding="utf-8")
            report.with_suffix(".placed.txt").write_text(PLACED, encoding="utf-8")
            out = io.StringIO()
            stage_files.main([str(report), *more], out)
            return out.getvalue()

    def test_sums(self):
        # The stage and its zone, the dome's third model, both of the planet, the map.
        first = 11 + 22 + 1000 + 30000 + 100000
        second = first + 200000 + 800000
        lines = [line.split() for line in self.run_it().splitlines()[2:]]
        self.assertEqual([line[:2] + line[4:] for line in lines],
                         [[str(second), str(second + 400000), "agalaxy", "2"], [str(first), str(first), "agalaxy", "1"]])

    def test_one_stage(self):
        text = self.run_it("--stage", "AGalaxy")
        self.assertIn("   400000 most -        objectdata/prologuestarsteward.arc", text)
        self.assertNotIn("ticocomet", text)

    def test_what_is_known(self):
        game = stage_files.Game(stage_files.GAME)
        for luigi, player in ((False, "Mario"), (True, "Luigi")):
            sure, most = game.archives("BenefitItemInvincible", None, None, lambda _: True, luigi)
            self.assertIn("Invincible" + player, sure)
            self.assertEqual({a for a in sure | most if a.startswith(("Bee", "Ice", "Teresa", "Hopper"))}, set())
        self.assertEqual(game.archives("Tico", None, None, lambda _: True)[0], {"Tico", "TicoMiddle", "TicoLow"})

    def test_every_function_is_found(self):
        game = stage_files.Game(stage_files.GAME)
        for name in game.calls:
            game.archives(name, None, 1, lambda _: True)


if __name__ == "__main__":
    unittest.main()
