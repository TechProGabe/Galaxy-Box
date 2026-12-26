"""tools/stage_parts.py on made-up lists. The tables of the game are read from its source, so this needs `petari.py sync`."""
import io
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import stage_files  # noqa: E402
import stage_parts  # noqa: E402

PARTS = """# made up
in StageData/AGalaxy.arc
cpu 100 90 80 600 1 .
cpu 640 320 200 600 2 jmp/Placement/Common/ObjInfo
in ObjectData/TicoComet.arc
cpu 33 40 40 600 3 .
cpu 1000 400 300 600 4 Run.bck
cpu 3000 500 400 600 5 Walk.bck
cpu 1000 400 300 600 4 Again.bck
cpu 2000 1000 900 600 6 TicoComet.kcl
kcl 360 300 480 240 0 640 520 TicoComet.kcl
less normals 2000 1880 1600 TicoComet.kcl
less keys 1000 900 800 Run.bck
less keys 3000 2000 1000 Walk.bck
gpu 1000 7 TicoComet.bdl/pixels
picture 512 8 TicoComet.bdl/pixels
picture 488 9 TicoComet.bdl/pixels
in ObjectData/Mario.arc
cpu 64 64 64 600 10 .
gpu 1024 11 Mario.bdl/pixels
picture 512 8 Mario.bdl/pixels
picture 512 8 Mario.bdl/pixels
"""
LOADED = """# made up
0 740 0 StageData/AGalaxy.arc
0 7033 1024 ObjectData/TicoComet.arc
0 64 1024 ObjectData/Mario.arc
"""
PLACED = """# made up
scenario agalaxy 1 AGalaxy=1
scenario agalaxy 2 AGalaxy=3
placed agalaxy 1 TicoComet - - 1
"""


class Sums(unittest.TestCase):
    def test_a_stage(self):
        parts = stage_parts.Parts(PARTS)
        paths = {"stagedata/agalaxy.arc", "objectdata/ticocomet.arc"}
        t = stage_parts.Total(parts, paths, {"objectdata/mario.arc"})
        self.assertEqual(t.kinds["joint animations"], [3, 1024 + 3008 + 1024, 416 + 512 + 416, 320 + 416 + 320, 3 * 608, 1024])
        self.assertEqual(t.kinds["tables"], [1, 640, 320, 224, 608, 0])
        self.assertEqual(t.kinds["lists of archives"], [2, 128 + 64, 96 + 64, 96 + 64, 128 + 64, 0])  # the one that LZ4 makes bigger stays
        self.assertEqual(t.gpu, 1024)
        self.assertEqual(t.shared["picture"], (2, 1000, 0, 512))    # one is Mario's, which is always there
        self.assertEqual(t.kcl, [360, 300, 480, 240, 0, 640, 520])
        self.assertEqual(t.less, {"normals": [2016, 1888, 1600], "keys": [4032, 2944, 1824], "columns": [0, 0, 0]})
        self.assertEqual(t.moving, [(5056, 1344, 1056, 1824, 3008, 3, "objectdata/ticocomet.arc")])
        self.assertEqual(stage_parts.Total(parts, {"objectdata/mario.arc"}).shared["picture"], (2, 1024, 512, 512))


@unittest.skipUnless(stage_files.GAME.is_dir(), "needs the game's source")
class Whole(unittest.TestCase):
    def test_every_way(self):
        with tempfile.TemporaryDirectory() as folder:
            report = Path(folder) / "census.md"
            for name, text in (("loaded", LOADED), ("placed", PLACED), ("parts", PARTS)):
                report.with_suffix(f".{name}.txt").write_text(text, encoding="utf-8")
            texts = []
            for more in ([], ["--stage", "AGalaxy"], ["--all"]):
                out = io.StringIO()
                stage_parts.main([str(report), *more], out)
                texts.append(out.getvalue())
        self.assertIn("== always loaded: 64 for the CPU, 1024 for the GPU", texts[0])
        self.assertIn("== agalaxy 2: ", texts[0])
        self.assertNotIn("== agalaxy 1: ", texts[0])
        self.assertIn("== agalaxy 1: 768 for the CPU, 0 for the GPU", texts[1])
        self.assertEqual([line.split("\t")[:2] for line in texts[2].splitlines()[1:]], [["always", "0"], ["agalaxy", "2"], ["agalaxy", "1"]])


if __name__ == "__main__":
    unittest.main()
