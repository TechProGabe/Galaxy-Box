# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/owner/stage_needs.py with made-up numbers."""
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "owner"))
import stage_needs  # noqa: E402

HEAD = "target,more_room,scene,kind,name,has,peak,peak_files,used,largest_free,count\n"
BUDGET = {"stationed.napa": 5000, "stationed.gddr": 7000, "scene.napa": 3000, "scene.files": 8000, "scene.gddr": 1000}


class Needs(unittest.TestCase):
    def read(self, *texts):
        with tempfile.TemporaryDirectory() as folder:
            paths = [Path(folder) / f"{i}.csv" for i in range(len(texts))]
            for path, rows in zip(paths, texts):
                path.write_text(HEAD + rows, encoding="utf-8")
            return stage_needs.needs(paths, BUDGET)

    def test_over(self):
        row = "BigGalaxy:2,1,{},heap,{},1,{},0,{},0,1\n".format
        found = self.read("title,1,now,heap,scene.napa,1,99999,0,0,0,1\n" +
                          row("FileSelect", "scene.napa", 99999, 0) +  # before the stage
                          row("now", "stationed.napa", 5000, 4000) +   # leaves 1,000
                          row("now", "stationed.gddr", 7000, 6800) +   # leaves 200
                          row("now", "scene.napa", 6049, 0) + row("BigGalaxy", "scene.napa", 10, 0) +
                          row("now", "scene.files", 8030, 0) + row("now", "scene.gddr", 1180, 0) +
                          "BigGalaxy:2,1,now,pool,actors,10,20,,,,1\n"
                          "SmallGalaxy:1,1,now,heap,stationed.napa,1,5000,0,4000,0,1\n"
                          "SmallGalaxy:1,1,now,heap,scene.napa,1,4300,0,0,0,1\n"     # 300 of it go to scene.gddr
                          "SmallGalaxy:1,1,now,heap,scene.files,1,8700,0,0,0,1\n")   # and 700 of this
        self.assertEqual(found, {("BigGalaxy", 2): 2049 + 30 - 20, ("SmallGalaxy", 1): 0})
        self.assertEqual(stage_needs.text(found), stage_needs.HEAD + '{"BigGalaxy", 2, 3},\n')

    def test_later_file(self):
        row = "BigGalaxy:1,1,now,heap,scene.napa,1000,{},0,0,0,1\n"
        self.assertEqual(self.read(row.format(9000), row.format(900)), {("BigGalaxy", 1): 0})


if __name__ == "__main__":
    unittest.main()
