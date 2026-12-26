# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/owner/prompts.py and tools/owner/words.py with messages that are made up here, laid out as the PC tool writes them."""
import collections
import contextlib
import io
import re
import struct
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools" / "owner")]
import prompts  # noqa: E402
import words  # noqa: E402


def utf16(text):
    """{group.number:hex} is a tag, as in tests/fixtures/gen"""
    out = b""
    for part in re.split(r"(\{[^}]*\})", text):
        tag = re.fullmatch(r"\{(\d+)\.(\d+):?([0-9a-f]*)\}", part)
        if tag:
            carried = bytes.fromhex(tag[3])
            out += struct.pack("<HBBH", 0x1A, 6 + len(carried), int(tag[1]), int(tag[2])) + carried
        else:
            out += part.encode("utf-16-le")
    return out + b"\0\0"


def bmg(texts, name=b"INF1", data=b"DAT1"):
    info, body = struct.pack("<HHI", len(texts), 12, 0), b"\0\0"
    for text in texts:
        info += struct.pack("<I8x", len(body))
        body += utf16(text)
    out = b"MESGbmg1" + struct.pack("<II", 0, 2) + bytes(16)
    for kind, block in ((name, info), (data, body)):
        block += bytes(-len(block) % 32)
        out += kind + struct.pack("<I", 8 + len(block)) + block
    return out


def ids(names):
    """A .tbl with the columns MessageId and Index"""
    rows, texts = b"", b""
    for i, name in enumerate(names):
        rows += struct.pack("<II", len(texts), i)
        texts += name.encode() + b"\0"
    fields = struct.pack("<IIHBB", 1, 0xFFFFFFFF, 0, 0, 6) + struct.pack("<IIHBB", 2, 0xFFFFFFFF, 4, 0, 0)
    return struct.pack("<4I", len(names), 2, 40, 8) + fields + rows + texts


def layout(pane, text):
    whole = utf16(text)
    body = bytes(4) + pane.encode().ljust(16, b"\0") + bytes(48)                   # up to 76
    body += struct.pack("<4H", len(whole), len(whole), 0, 0) + bytes(4) + struct.pack("<I", 92 + 24) + bytes(24) + whole
    body += bytes(-len(body) % 4)
    return b"RLYT" + struct.pack("<HHIHH", 0xFEFF, 10, 0, 16, 1) + b"txt1" + struct.pack("<I", 8 + len(body)) + body


class MadeUp:
    """As check_pack.Pack, with what is in memory"""

    def __init__(self, files):
        self.data = list(files.values())
        self.files = {path: (0, i, len(data)) for i, (path, data) in enumerate(files.items())}

    def read(self, which, size):
        return self.data[which][:size]


GAME = {
    "Hint": ("Shake the Wii Remote\nto {3.3} jump", "Secouez la t\u00e9l\u00e9commande Wii", "Sacude el mando de Wii"),
    "Door": ("The door is shut.", "La porte est ferm\u00e9e.", "La puerta est\u00e1 cerrada."),
    "Colors": ("Press the {255.0:0100}+{255.0:0000} Button.{1.2}Twi{255.0:0200}st it!", "Appuyez sur le bouton +.", "Pulsa el bot\u00f3n +."),
    "Vane": ("The vane turns.", "La girouette bouge.", "La veleta gira."),
    "Missed": ("Tilt it\nto the left", "\u00c0 gauche", "Incl\u00ednalo"),
}


def made_up():
    files = {}
    for i, folder in enumerate(("usenglish", "usfrench", "usspanish")):
        files[f"{folder}/messagedata/message.arc/message.bmg"] = bmg([GAME[name][i] for name in sorted(GAME)])
        files[f"{folder}/messagedata/message.arc/messageid.tbl"] = ids(sorted(GAME))
        files[f"programdata/errors.arc/{folder}/messagedata/system.arc/message.bmg"] = bmg(["Point at the screen", "Visez l'\u00e9cran", "Apunta a la pantalla"][i:][:1], b"1FNI", b"1TAD")
    files["layoutdata/strap.arc/blyt/strap.brlyt"] = layout("TxtStrap", "Use the wrist strap")
    files["layoutdata/other.arc/blyt/other.brlyt"] = layout("TxtOther", "ABC")
    return MadeUp(files)


class Prompts(unittest.TestCase):
    def test_pictures(self):
        data = utf16("Go {3.3} or\n{255.0:0100}{3.0}{3.15} now") + utf16("{3.9}")
        self.assertEqual(prompts.pictures_in(data, 0), ([(3, 1, 3), (0, 2, 0), (15, 2, 1)], [7, 6]))
        self.assertEqual(prompts.words_in(data, 0, [51, 63]), "Go [51.1] or / [63.1] now")

    def test_texts(self):
        uses, said = {"texts": collections.Counter()}, []
        rows = prompts.tell_texts(made_up(), uses, [51], said)
        self.assertEqual(rows, ["usenglish Hint: 51 in line 2 after 3; lines of 20/9"])
        self.assertEqual((uses["texts"], said), ({51: 1}, ["usenglish Hint: Shake the Wii Remote / to [51.1] jump"]))

    def test_messages(self):
        found = [(path.split("/")[0], name) for path, name, _, _ in prompts.messages(made_up())]
        self.assertEqual(found[:4], [("programdata", "0")] * 3 + [("usenglish", "Colors")])
        self.assertEqual(len(found), 3 + 3 * len(GAME))


class Words(unittest.TestCase):
    def kinds(self, text, language="english"):
        return words.names_in(words.Text(utf16(text), 0), language)

    def test_shape(self):
        text = words.Text(utf16("Hello {3.3} you{255.0:0100}\nred{1.2}page") + utf16("next"), 0)
        self.assertEqual(text.shape, "6{3.3}4{255.0:0100}/3|4")
        self.assertEqual((text.lines, text.pictures), (["Hello \ufffc you", "red", "page"], [3]))
        self.assertEqual(text.said, "Hello [3.3] you[255.0] / red || page")
        self.assertEqual(words.Text(utf16("")[:0], 0).shape, "")

    def test_english(self):
        for text, kinds in {
            "Swing it, then shake it!": ["shake", "swing"], "Press the B Button": ["button"], "Hold (Z) buttons": ["button"], "the HOME Button": ["home"],
            "There's no place like home": ["home?"], "Point it at the screen": ["point"], "You got 20 points": ["point?"], "Twist\nthe knob": ["twist"],
            "Turn around": ["twist?"], "the Wii system memory": ["memory", "wii"], "I have a good memory": ["memory?"], "The wiiry otter": [],
            "A bee buttoned up": [], "Use the {3.4}": ["picture of a Nunchuk?"], "the W{255.0:0100}ii": ["wii"]}.items():
            self.assertEqual(self.kinds(text), kinds, text)

    def test_french(self):
        for text, kinds in {
            "Inclinez la t\u00e9l\u00e9commande": ["remote", "tilt"], "INCLINEZ": ["tilt"], "le bouton -": ["button"], "un bouton cach\u00e9": [],
            "Pointez l\u2019\u00e9cran": ["point"], "\u00c0 la pointe": ["point?"], "la m\u00e9moire de la console": ["memory"], "la dragonne": ["part"],
            "J'ai cinq points": [], "Tournez": ["twist?"]}.items():
            self.assertEqual(self.kinds(text, "french"), kinds, text)

    def test_spanish(self):
        for text, kinds in {
            "\u00a1Ag\u00edtalo!": ["shake"], "Incl\u00ednate": ["tilt"], "la mu\u00f1equera y la correa": ["part"], "el bot\u00f3n Z": ["button"],
            "un bot\u00f3n rojo": [], "Apunta": ["point"], "Gira a la derecha": ["hold?", "twist?"], "el Nunchuk": ["nunchuk"]}.items():
            self.assertEqual(self.kinds(text, "spanish"), kinds, text)

    def test_another_language(self):
        self.assertEqual(words.language_of("a/eugerman/b.bmg"), ("eugerman", "german"))
        self.assertEqual(words.language_of("usual/b.bmg"), ("", ""))
        self.assertEqual(self.kinds("Die Wii schaukelt", "german"), ["wii"])
        texts = {"A": {"eugerman": (words.Text(utf16("Wii"), 0), ["wii"])}}
        self.assertIn("NO WORDS KNOWN for eugerman", "\n".join(words.tell(texts, [])))

    def test_width(self):
        font = types.SimpleNamespace(glyphs={65: 0, 66: 1}, other=2, default=(0, 9, 10), widths={0: (0, 5, 6), 1: (0, 7, 8)})
        self.assertEqual(words.width("AB\ufffc?", font), 24)

    def test_list(self):
        texts, layouts = words.collect(made_up())
        lines = words.tell(texts, layouts)
        self.assertEqual(lines[:2], ["6 messages in 3 languages: usenglish usfrench usspanish", "4 surely name something, 1 perhaps, 1 texts of layouts"])
        at = lines.index("Missed")
        self.assertEqual(lines[at + 1:at + 4], ["  usenglish: tilt; 7/11", "  usfrench: nothing; 8", "  usspanish: tilt; 9"])
        self.assertIn("  usenglish: button, twist; 10{255.0:0100}1{255.0:0000}8|3{255.0:0200}6", lines)
        self.assertLess(lines.index("0 (program)"), lines.index("PERHAPS"))
        self.assertLess(lines.index("PERHAPS"), lines.index("Vane"))
        self.assertEqual(lines[-1], "layoutdata/strap.arc/blyt/strap.brlyt TxtStrap: part; 19")
        self.assertNotIn("Door", lines)

    def test_files(self):
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(words, "Pack", lambda _: made_up()), contextlib.redirect_stdout(io.StringIO()) as out:
            for said in ([], ["--said"]):
                self.assertEqual(words.main(["--pack", "x", "--out", folder, *said]), 0)
                self.assertEqual((Path(folder) / "said.txt").exists(), bool(said))
            shapes, sentences = ((Path(folder) / name).read_text(encoding="utf-8") for name in ("words.txt", "said.txt"))
        for texts in GAME.values():  # nobody's sentences in the list that may be sent around, nor on the screen
            for text in texts:
                self.assertNotIn(text[:12], shapes + out.getvalue())
        self.assertIn("usfrench: remote, shake, wii: Secouez la t\u00e9l\u00e9commande Wii", sentences)


if __name__ == "__main__":
    unittest.main()
