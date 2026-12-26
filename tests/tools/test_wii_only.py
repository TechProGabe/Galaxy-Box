"""The parts of the Wii that card D09 took out must not come back: no missing symbol of theirs, no file of theirs loaded."""
import re
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
GAME = REPO / "third_party" / "petari" / "src" / "Game"
SYMBOLS = re.compile(r"^(RFL|NWC24|RSO|VFInit|SCGet|OSReturnToMenu|OSRestart|OSRebootSystem|OSShutdownSystem|OSSetPowerCallback"
                     r"|OSGetResetButtonState|DVDCheckDisk|NANDInitBanner|WPADGetInfo)")
FILES = ["HomeButton", "ModuleData/", "MiiFaceDatabase", "BatteryInfo.arc", "ErrorMessageImage", "SaveIconBanner", "WiiRemoteStrap",
         "AllCompleteImage"]
SOURCES = ["System/StationedFileInfo.cpp", "NameObj/NameObjFactory.cpp", "Scene/LogoScene.cpp", "NPC/KinopioAstro.cpp",
           "System/GameSystemErrorWatcher.cpp"]


def port_lines(text):
    """What is left of a source with GXB_PORT set. Other conditions count as true on both sides."""
    stack = []
    for line in text.splitlines():
        word = line.strip()
        if word.startswith("#if"):
            stack.append({"#ifdef GXB_PORT": True, "#ifndef GXB_PORT": False}.get(" ".join(word.split()[:2])))
        elif word.startswith("#else"):
            stack[-1] = None if stack[-1] is None else not stack[-1]
        elif word.startswith("#endif"):
            stack.pop()
        elif False not in stack:
            yield line


class WiiOnly(unittest.TestCase):
    def test_no_stub(self):
        names = (REPO / "tools" / "checks" / "stubs.txt").read_text(encoding="utf-8").split()
        self.assertEqual([name for name in names if SYMBOLS.match(name)], [])

    @unittest.skipUnless(GAME.is_dir(), "run tools/petari.py sync first")
    def test_no_file(self):
        for source in SOURCES:
            text = (GAME / source).read_text(encoding="utf-8")
            kept = "\n".join(port_lines(text))
            for name in FILES:
                self.assertNotIn(name, kept, source)
            self.assertTrue(any(name in text for name in FILES), f"{source}: nothing to look for any more")


if __name__ == "__main__":
    unittest.main()
