"""tools/package.py and tools/notices.py: made-up packages, each with one thing wrong. Needs no toolchain."""
import base64
import gzip
import hashlib
import io
import json
import sys
import tempfile
import unittest
import zipfile
from collections import namedtuple
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(REPO / "tools"), str(REPO / "tools" / "checks"), str(REPO / "tests" / "tools")]
import notices  # noqa: E402
import package  # noqa: E402
import xbe_header  # noqa: E402
from test_xbe_header import WHEN, built  # noqa: E402

COMMIT = "0123456789"
WORDS = {"/srv/work/galaxy-box", "somebody", "Some Body"}
LONG = "Permission is hereby granted, free of charge, to any person who reads this test. " * 4


def xbe(**what):
    return xbe_header.plain(built(**what), WHEN)


def page(carries, test_dol=b"null", wasm=b"\0asm" + bytes(400)):
    names = ["default.xbe"] + sorted(set(package.OWN) - {"default.xbe"})
    own = b"".join(b'<script type="text/plain" data-own="%s">%s</script>\n' % (n.encode(), base64.b64encode(carries[package.OWN[n]])) for n in names)
    return b'<!DOCTYPE html><script id="test-dol">' + test_dol + b"</script>" + own + b'<script id="wasm">' + base64.b64encode(wasm) + b"</script>"


def texts():
    return notices.write([notices.Part("alpha 1.0.0", "MIT", "the prep page", [("LICENSE", LONG + "A")]),
                          notices.Part("LLVM", "Apache-2.0", "libc.lib", [("LICENSE.TXT", LONG + "B")])])


def files(test_page={}, **changes):
    made = {"README.txt": b"read me", package.PAGE: b"", package.XBE: xbe(), package.MUSIC: b"a made-up song",
            package.ICON: b"\x89PNG\r\n\x1a\n", "LICENSE.txt": b"the license", "NOTICE.txt": b"the notice", "LICENSES.txt": texts().encode()}
    made.update(changes)
    return {**made, package.PAGE: changes.get(package.PAGE) or page(made, **test_page)}


def problems(data, names=("alpha 1.0.0", "LLVM")):
    return package.problems_of(data, "1.2.3", COMMIT, WHEN, hashlib.sha256(b"a made-up song").hexdigest(), WORDS, names)


class Looking(unittest.TestCase):
    def one(self, words, **changes):
        found = problems(package.make_zip(files(**changes)))
        # What is wrong with a file is wrong with the page that carries it.
        found = [line for line in found if not (line.startswith(package.PAGE + " has a name or a folder") and len(found) == 2)] or found
        self.assertEqual(len(found), 1, found)
        self.assertIn(words, found[0])

    def test_a_good_one(self):
        self.assertEqual(problems(package.make_zip(files())), [])

    def test_the_same_files_give_the_same_bytes(self):
        backwards = dict(reversed(files().items()))
        self.assertEqual(package.make_zip(files()), package.make_zip(backwards))
        # Written down, so that another Python or system that makes other bytes is noticed.
        self.assertEqual(hashlib.sha256(package.make_zip({name: name.encode() for name in package.FILES})).hexdigest(), GOLDEN)

    def test_another_file(self):
        out = io.BytesIO(package.make_zip(files()))
        with zipfile.ZipFile(out, "a") as z:
            z.writestr("Galaxy-Box/GALAXY.GXP", b"GXBPACK\0")
        self.assertIn("it should hold", problems(out.getvalue())[0])

    def test_another_date(self):
        changed = bytearray(package.make_zip(files()))
        changed[12] ^= 1  # of the first file, in front of it
        self.assertIn("isn't put together", problems(bytes(changed))[0])

    def test_not_a_package(self):
        self.assertIn("can't be read", problems(b"nothing")[0])

    def test_game_data(self):
        self.one("looks like a", **{"README.txt": b"GXBPACK\0" + bytes(5000)})
        self.one("looks like a", **{package.ICON: b"J3D2bdl4" + bytes(100)})

    def test_a_key(self):
        self.one("16 bytes of hex", **{"README.txt": b"the common key: " + hashlib.md5(b"made up").hexdigest().encode()})
        self.one("the size of a key", **{package.ICON: hashlib.md5(b"made up").digest()})

    def test_names_and_folders(self):
        for text in (b"/Users/anybody/x", b"/home/anybody/x", b"C:\\Users\\anybody\\x", b"by somebody.", b"by Some Body", b"/srv/work/galaxy-box/src/a.cpp"):
            with self.subTest(text):
                self.one("a name or a folder of this computer", **{"README.txt": b"it was " + text})
                self.one("a name or a folder of this computer", **{package.XBE: xbe(more=b"starting the game\0" + text)})
                # In the page's WebAssembly, which is written in base64 there.
                self.one("a name or a folder of this computer", test_page={"wasm": b"\0asm" + bytes(301) + text})
        self.assertEqual(problems(package.make_zip(files(**{"README.txt": b"somebodyelse, Users/ and /home/ alone"}))), [])

    def test_other_programs(self):
        self.one("not an XBE", **{package.XBE: b"MZ" + bytes(2000)})
        self.one("another build: 1.2.3 0123456789+ release", **{package.XBE: xbe(name=b"1.2.3 0123456789+ release")})
        self.one("another build: 1.2.3 aaaaaaaaaa release", **{package.XBE: xbe(name=b"1.2.3 aaaaaaaaaa release")})
        self.one("another build: 1.2.3 0123456789 debug", **{package.XBE: xbe(name=b"1.2.3 0123456789 debug")})
        self.one("never starts the game", **{package.XBE: xbe(more=b"")})
        self.one("developer build: it has prof.bin", **{package.XBE: xbe(more=b"starting the game\0D:\\prof.bin")})
        self.one("title ID 47580002", **{package.XBE: xbe(title=0x47580002)})
        # Straight from imagebld: its path, its signature, its picture and another time, all at once.
        found = problems(package.make_zip(files(**{package.XBE: built()})))
        self.assertEqual((len(found), len([f for f in found if "isn't fit to be given away" in f])), (4, 4), found)

    def test_the_song_and_the_page(self):
        self.one("isn't the song", **{package.MUSIC: b"another song"})
        self.one("one for tests", test_page={"test_dol": b'"00"'})

    def test_what_the_page_carries(self):
        good = files()
        self.assertEqual(list(package.OWN), ["about/README.txt", "default.xbe", "LOADING.GXM", "default.tbn", "about/LICENSE.txt", "about/NOTICE.txt", "about/LICENSES.txt"])
        self.one("carries another default.xbe than the package", **{package.PAGE: page({**good, package.XBE: xbe() + b"x"})})
        self.one("and carries nothing", **{package.PAGE: b'<script id="test-dol">null</script>'})

    def test_the_website(self):
        good = files()
        names = ["default.xbe"] + sorted(set(package.OWN) - {"default.xbe"})

        def site(change=lambda listed, beside: None, test_dol="null", more=""):
            contents = {name: good[package.OWN[name]] for name in names}
            listed = [{"name": n, "at": f"files/{i}.gz", "sha256": hashlib.sha256(c).hexdigest()} for i, (n, c) in enumerate(contents.items())]
            beside = {one["at"]: gzip.compress(contents[one["name"]]) for one in listed}
            change(listed, beside)
            page = f'<script id="test-dol">{test_dol}</script><script id="own-list">{json.dumps(listed)}</script>{more}'
            return package.site_problems({"index.html": page.encode(), **beside}, good, {"somebodyelse"})

        self.assertEqual(site(), [])
        for words, how in (
            ("has another default.xbe", {"change": lambda listed, beside: beside.update({"files/0.gz": gzip.compress(b"x")})}),
            ("has another default.xbe", {"change": lambda listed, beside: listed[0].update(sha256="0" * 64)}),
            ("lists other files", {"change": lambda listed, beside: beside.pop(listed.pop()["at"])}),
            ("other files than its page lists", {"change": lambda listed, beside: beside.update({"files/more.gz": b""})}),
            ("no list", {"change": lambda listed, beside: listed.clear()}),
            ("one for tests", {"test_dol": '"00"'}),
            ("a name or a folder", {"more": "/home/somebodyelse/x"}),
        ):
            found = site(**how)
            self.assertEqual(len(found), 1, (words, found))
            self.assertIn(words, found[0])

    def test_a_license_is_missing(self):
        data = package.make_zip(files())
        self.assertEqual(problems(data, ("alpha 1.0.0", "LLVM", "beta 2.0.0")), ["LICENSES.txt has nothing for beta 2.0.0"])
        empty = notices.write([notices.Part("alpha 1.0.0", "MIT", "the page", [("LICENSE", "MIT OR Apache-2.0")])])
        self.assertEqual(notices.missing(empty, ["alpha 1.0.0"]), ["alpha 1.0.0"])


class Making(unittest.TestCase):
    def test_tags(self):
        self.assertEqual(package.release_name(None, "0.2.0"), "0.2.0")
        self.assertEqual(package.release_name("v0.2.0", "0.2.0"), "0.2.0")
        self.assertEqual(package.release_name("v0.2.0-rc1", "0.2.0"), "0.2.0-rc1")
        for tag in ("0.2.0", "v0.2.1", "v0.2.0rc1", "v0.2", "v0.2.0-../x", "v0.2.0-"):
            with self.subTest(tag), self.assertRaises(package.PackageError):
                package.release_name(tag, "0.2.0")

    def test_environment(self):
        made = package.build_environment({"PATH": "/bin", "GXB_DEVELOPER": "1", "GXB_GFX_TEST": "1", "CXXFLAGS": "-DX", "GXB_CACHE": "/cache", "GXB_START_GAME": "0"})
        self.assertEqual(made, {"PATH": "/bin", "GXB_CACHE": "/cache", "GXB_START_GAME": "1"})

    def test_every_place_in_the_players_text_is_filled(self):
        text = (REPO / "tools" / "player_readme.txt").read_text(encoding="utf-8")
        self.assertEqual({part.split("}}")[0] for part in text.split("{{")[1:]}, {"VERSION", "SOURCE"})
        self.assertTrue(text.isascii())  # opens right in every editor


def crate(name, kinds=(None,), source="registry"):
    return {"id": name, "name": name, "version": "1.0.0", "source": source, "license": "MIT", "manifest_path": ""}, kinds


class Notices(unittest.TestCase):
    def test_which_crates(self):
        dep = lambda name, *kinds: {"pkg": name, "dep_kinds": [{"kind": kind} for kind in kinds]}
        metadata = {"packages": [crate("gxprep-web", source=None)[0], crate("core", source=None)[0], *(crate(n)[0] for n in ("a", "b", "script", "test", "only-tests"))],
                    "resolve": {"nodes": [{"id": "gxprep-web", "deps": [dep("core", None), dep("test", "dev")]},
                                          {"id": "core", "deps": [dep("a", None), dep("script", "build")]}, {"id": "a", "deps": [dep("b", None, "dev")]},
                                          {"id": "b", "deps": []}, {"id": "script", "deps": []}, {"id": "test", "deps": [dep("only-tests", None)]}, {"id": "only-tests", "deps": []}]}}
        self.assertEqual([p["name"] for p in notices.linked_crates(metadata)], ["a", "b"])

    def test_a_crate_without_a_text(self):
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            (folder / "crate").mkdir(), (folder / "ours").mkdir()
            package_ = {**crate("a")[0], "manifest_path": str(folder / "crate" / "Cargo.toml")}
            for text in (None, "MIT OR Apache-2.0"):
                if text:
                    (folder / "crate" / "LICENSE").write_text(text)
                with self.assertRaisesRegex(notices.NoticeError, "a 1.0.0 has no license text"):
                    notices.crate_part(package_, folder / "ours")
            # For another version it doesn't count.
            (folder / "ours" / "a-0.9.0.txt").write_text(LONG)
            with self.assertRaises(notices.NoticeError):
                notices.crate_part(package_, folder / "ours")
            (folder / "ours" / "a-1.0.0.txt").write_text(LONG)
            self.assertEqual(notices.crate_part(package_, folder / "ours").texts[-1], ("LICENSE", LONG))

    def test_libraries(self):
        Piece = namedtuple("Piece", "file size")
        members = {"memcpy.o": "libc.lib", "net.o": "libxnet.lib"}
        pieces = [Piece("CMakeFiles/x.obj", 9), Piece("memcpy.o", 9), Piece("net.o", 0)]
        self.assertEqual(notices.linked_libraries(pieces, members), ["libc.lib"])
        with self.assertRaisesRegex(notices.NoticeError, "nobody knows"):
            notices.linked_libraries([*pieces, Piece("other.o", 1)], members)
        with self.assertRaisesRegex(notices.NoticeError, "libxnet.lib"):
            notices.library_parts(["libxnet.lib"], None, "")
        with tempfile.TemporaryDirectory() as folder:
            sdk, ours = Path(folder) / "sdk", Path(folder) / "ours"
            (sdk / "include").mkdir(parents=True), ours.mkdir()
            (sdk / "VERSION").write_text("9.9\n")
            (sdk / "LICENSE.md").write_text("RXDK\nCopyright (C) somebody\n\n   GNU GENERAL PUBLIC LICENSE\nthe rest\n")
            (sdk / "include" / "picolibc.h").write_text('#define __PICOLIBC_VERSION__ "8.8"\n')
            with self.assertRaisesRegex(notices.NoticeError, "picolibc 8.8"):
                notices.library_parts(["libc.lib"], sdk, LONG, ours)
            (ours / "picolibc-8.8.txt").write_text(LONG)
            parts = notices.library_parts(["libc.lib", "libxapi.lib"], sdk, LONG, ours)
            self.assertEqual([(p.name, p.where) for p in parts], [("RXDK-SDK 9.9", "libc.lib, libxapi.lib"), ("picolibc 8.8", "libc.lib"), ("LLVM", "headers of libc++")])

    def test_projects(self):
        notice = (REPO / "NOTICE").read_text(encoding="utf-8")
        known = dict(notices.PROJECTS, Petari=REPO / "LICENSE")  # Petari itself is fetched, and may not be here
        self.assertEqual([p.name for p in notices.project_parts(notice, known)], ["Petari", "OpenCrossing-Xbox"])
        with self.assertRaisesRegex(notices.NoticeError, "NOTICE names New-X"):
            notices.project_parts(notice.replace("  RXDK (", "  New-X (somebody), MIT: x\n  RXDK ("), known)
        with self.assertRaisesRegex(notices.NoticeError, "RXDK is under MIT"):
            notices.project_parts(notice.replace("(Team Resurgent), GPL-3.0: compiler", "(Team Resurgent), MIT: compiler"), known)
        with self.assertRaisesRegex(notices.NoticeError, "PrometheOS"):
            notices.project_parts(notice.replace("PrometheOS (", "Another ("), {**known, "Another": None})

    def test_the_song_is_credited_without_a_name(self):
        notice = " ".join((REPO / "NOTICE").read_text(encoding="utf-8").split())
        song = notice.split("Loading screen music")[1].split("tools/loading_music.py")[0]
        self.assertIn("generated with Suno, an AI music service", song)
        self.assertNotRegex(song, r"\bby [A-Z]|TechPro")

    def test_a_text_of_two_is_there_once(self):
        text = notices.write([notices.Part("a 1", "MIT", "x", [("LICENSE", LONG)]), notices.Part("b 1", "MIT", "x", [("LICENSE", LONG.replace(" ", "\n"))])])
        self.assertEqual(text.count("free"), 4)
        self.assertEqual(notices.missing(text, ["a 1", "b 1"]), [])


GOLDEN = "ce22f8727535947107ab6f142ae7cbc411fef721a0d5609306f7b240c55388bf"


if __name__ == "__main__":
    unittest.main()
