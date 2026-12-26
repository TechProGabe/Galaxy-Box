"""tools/xbe_header.py: made-up headers laid out as imagebld does it. Needs no toolchain."""
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools"))
import xbe_header as header  # noqa: E402

OTHER = header.encode([(x // 9 + x // 100) % 5 for x in range(header.WIDE * header.HIGH)])  # a picture that isn't ours
WHEN = 1700000000


def built(folder=b"/srv/somewhere/build-xbox/", name=b"1.2.3 0123456789 release", more=b"starting the game", title=0x47580001, when=1234567890,
          picture=OTHER):
    """An XBE as imagebld lays it out: header, certificate, one section's entry, its name and counters, a library, the EXE's name, its
    path, the picture; then the section."""
    data = bytearray(0x1000)
    data[:4] = b"XBEH"
    data[4:0x104] = bytes(range(1, 256)) + b"\1"
    path = 0x400
    text = folder + b"default.exe\0"
    at = (path + len(text) + 3) & ~3
    body = name + b"\0" + more + b"\0"
    data[path:path + len(text)] = text
    data[at:at + len(picture)] = picture
    put = lambda where, *values: struct.pack_into(f"<{len(values)}I", data, where, *values)
    put(0x104, 0x10000, (at + len(picture) + 3) & ~3, 0x3000, 0x178, when, 0x10178, 1, 0x10350, 4)
    put(0x14C, 0x10000 + path, 0x10000 + path + len(folder), 0x103A8)
    put(0x160, 1, 0x10398, 0, 0x10398, 0x10000 + at, len(picture))
    put(0x178, 0x1D0, when, title)
    put(0x350, 6, 0x11000, len(body), 0x1000, len(body), 0x10388, 0, 0x10390, 0x10392)
    data[0x388:0x38E] = b".text\0"
    data[0x398:0x3A0] = b"XAPILIB\0"
    data[0x3A8:0x3A8 + 24] = "default.exe\0".encode("utf-16-le")
    return bytes(data) + body


def changed(data, *words, at=None, byte=1):
    data = bytearray(data)
    for where, value in words:
        struct.pack_into("<I", data, where, value)
    if at is not None:
        data[at] = byte
    return bytes(data)


class Picture(unittest.TestCase):
    def test_ours(self):
        coded = header.picture()
        self.assertLessEqual(len(coded), 690)  # what imagebld's takes
        self.assertEqual(header.decode(coded), header.pixels())
        rows = ["".join("#" if v else "." for v in header.pixels()[y * 100:y * 100 + 100]) for y in range(17)]
        # Its G: the loading screen's, with the columns 2, 1, 2, 1 and 2 wide and every row twice.
        self.assertEqual([row[1:9] for row in rows[1:15:2]], ["..####..", "##....##", "##......", "##.#####", "##....##", "##....##", "..######"])
        self.assertEqual({row[0] + row[99] for row in rows}, {".."})
        self.assertEqual({rows[0], rows[15], rows[16]}, {"." * 100})

    def test_code(self):
        values = [0] * 1500 + [15] * 7 + [3] * 8 + [9] + [0] * 184
        coded = header.encode(values)
        self.assertEqual(coded[:4], struct.pack("<HH", 2 | 1023 << 2, 2 | 477 << 2))
        self.assertEqual(coded[4:8], bytes([1 | 7 << 1 | 15 << 4]) + struct.pack("<H", 2 | 8 << 2 | 3 << 12) + bytes([1 | 1 << 1 | 9 << 4]))
        self.assertEqual(header.decode(coded), values)
        self.assertIsNone(header.decode(coded[:-2]))
        self.assertIsNone(header.decode(b"\0" + coded))
        self.assertIsNone(header.decode(coded[:-1]))

    def test_the_letters_are_read_or_it_stops(self):
        self.assertEqual(header.letters()["L"], [16] * 6 + [31])
        with self.assertRaisesRegex(header.HeaderError, "aren't written as they were"):
            header.letters("const uint8_t kFont[95][8] = {\n    {0x00},\n};")


class Header(unittest.TestCase):
    def test_the_folder_and_the_time_dont_change_the_program(self):
        here, there = built(), built(folder=b"C:\\Users\\anybody\\a much longer folder\\", when=99, picture=header.encode([4] * 1700))
        plain = header.plain(here, WHEN)
        self.assertEqual(plain, header.plain(there, WHEN))
        self.assertEqual(plain, header.plain(plain, WHEN))
        self.assertNotEqual(plain, header.plain(here, WHEN + 1))
        self.assertEqual((len(plain), plain[0x1000:]), (len(here), here[0x1000:]))
        self.assertNotIn(b"/srv", plain)
        self.assertNotIn(OTHER[:40], plain)
        self.assertFalse(any(plain[4:0x104]))
        path, file = struct.unpack_from("<2I", plain, 0x14C)
        at, size = struct.unpack_from("<2I", plain, 0x170)
        self.assertEqual((plain[path - 0x10000:][:12], file), (b"default.exe\0", path))
        self.assertEqual(plain[at - 0x10000:][:size], header.picture())
        self.assertEqual({struct.unpack_from("<I", plain, where)[0] for where in (0x114, 0x17C)}, {WHEN})
        # All the rest of the header is as it was.
        for where in range(0x104, 0x400, 4):
            if where not in (0x108, 0x114, 0x150, 0x170, 0x174, 0x17C):
                self.assertEqual(plain[where:where + 4], here[where:where + 4], hex(where))

    def test_what_is_found(self):
        plain = header.plain(built(), WHEN)
        self.assertEqual(header.faults(plain, WHEN), [])
        self.assertEqual(header.faults(plain), [])
        self.assertEqual(len(header.faults(built(when=WHEN), WHEN)), 3)
        at = struct.unpack_from("<I", plain, 0x170)[0] - 0x10000
        gray = plain[at] ^ 0x10 if plain[at] & 1 else plain[at + 1] ^ 0x10
        for fault, bad in (("signature", changed(plain, at=0x80)), ("the picture", changed(plain, at=at if plain[at] & 1 else at + 1, byte=gray)),
                           ("the time", changed(plain, (0x114, 5))), ("the time", changed(plain, (0x114, 5), (0x17C, 5))),
                           ("behind the picture", changed(plain, at=0xF00))):
            with self.subTest(fault):
                found = header.faults(bad, WHEN)
                self.assertEqual(len(found), 1, found)
                self.assertIn(fault, found[0])
        only_path = bytearray(built(when=WHEN, picture=header.picture()))
        only_path[4:0x104] = bytes(256)
        self.assertEqual(header.faults(bytes(only_path), WHEN), ["the full path of the EXE is in the header"])

    def test_any_other_layout_stops(self):
        good = built()
        at, size = struct.unpack_from("<2I", good, 0x170)
        cases = {
            "not an XBE": b"MZ" + good[2:],
            "short": good[:0x900],
            "a longer fixed part": changed(good, (0x110, 0x17C)),
            "no sections": changed(good, (0x11C, 0)),
            "too many sections": changed(good, (0x11C, 60)),
            "sections outside": changed(good, (0x120, 0xFFFFFF00)),
            "no section with contents": changed(good, (0x360, 0)),
            "the certificate behind the path": changed(good, (0x118, 0x10500)),
            "a section's name behind the path": changed(good, (0x364, 0x10500)),
            "a counter behind the path": changed(good, (0x36C, 0x10500)),
            "a library behind the path": changed(good, (0x164, 0x10500)),
            "the wide name behind the path": changed(good, (0x154, 0x10500)),
            "no path": changed(good, (0x14C, 0)),
            "another EXE": good.replace(b"default.exe", b"another.exe"),
            "the name isn't the path's end": changed(good, (0x150, 0x10404)),
            "the picture before the path": changed(good, (0x170, 0x10200)),
            "the picture further back": changed(good, (0x170, at + 8)),
            "no picture": changed(good, (0x170, 0), (0x174, 0)),
            "another kind of picture": changed(good, at=at - 0x10000, byte=0),
            "a longer picture": changed(good, (0x174, size + 40)),
            "something behind it": changed(good, at=0xF00),
        }
        for name, bad in cases.items():
            with self.subTest(name), self.assertRaisesRegex(header.HeaderError, "isn't laid out"):
                header.plain(bad, WHEN)
            with self.subTest(name):
                self.assertEqual(len(header.faults(bad)), 1)

    def test_files(self):
        with tempfile.TemporaryDirectory() as folder:
            source, target = Path(folder) / "imagebld.xbe", Path(folder) / "default.xbe"
            run = lambda: subprocess.run([sys.executable, str(REPO / "tools" / "xbe_header.py"), str(source), str(target)], capture_output=True, text=True)
            source.write_bytes(built())
            done = run()
            self.assertEqual((done.returncode, done.stderr), (0, ""))
            self.assertEqual(target.read_bytes(), header.plain(built(), header.commit_time()))
            self.assertEqual([p.name for p in Path(folder).iterdir()], ["default.xbe"])
            # A header it doesn't know: a message, and no file at all, not even the one from before.
            source.write_bytes(changed(built(), at=0xF00))
            done = run()
            self.assertEqual(done.returncode, 1)
            self.assertIn("xbe_header.py: the XBE's header isn't laid out", done.stderr)
            self.assertEqual(list(Path(folder).iterdir()), [])

    def test_the_commits_time(self):
        with tempfile.TemporaryDirectory() as folder:
            self.assertEqual(header.commit_time(folder), 0)


if __name__ == "__main__":
    unittest.main()
