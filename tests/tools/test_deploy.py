"""Tests of tools/deploy.py against a small FTP server on this computer: what is written, what never is, and connections that break."""
import contextlib
import io
import os
import socket
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(Path(__file__).resolve().parent)]
import deploy  # noqa: E402
from small_ftp import SmallFtp  # noqa: E402

DELETES = {"DELE", "RMD", "XRMD", "RNFR", "RNTO"}


class Case(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="gxb é ü ")  # spaces and other letters
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)
        self.root = self.folder / "console"
        (self.root / "E" / "Apps").mkdir(parents=True)
        self.source = self.folder / "to send"
        self.source.mkdir()
        (self.source / "default.xbe").write_bytes(b"XBEH" + bytes(range(256)) * 1000)
        self.said, self.slept = [], []

    def server(self, **options):
        server = SmallFtp(self.root, **options)
        self.addCleanup(lambda: self.assertFalse(server.verbs() & DELETES, "something was deleted or renamed"))
        self.enterContextCompat(server)
        return server

    def enterContextCompat(self, context):  # enterContext() came with Python 3.11
        context.__enter__()
        self.addCleanup(context.__exit__, None, None, None)

    def xbox(self, server, **settings):
        xbox = deploy.Xbox(deploy.Settings("127.0.0.1", port=server.port, **settings), 5, self.slept.append, self.said.append)
        self.addCleanup(xbox.close)
        return xbox

    def send(self, xbox, answers=(), sure=False):
        with mock.patch("builtins.input", side_effect=list(answers)):
            return deploy.send(xbox, deploy.files_in(self.source), sure, self.said.append)

    def home(self):
        return self.root / "E" / "Apps" / "Galaxy-Box"


class Sending(Case):
    def test_every_kind_of_server(self):
        (self.source / "more").mkdir()
        (self.source / "more" / "a file.txt").write_text("hello")
        (self.source / ".DS_Store").write_text("no")
        for number, options in enumerate(({}, {"listing": "dos"}, {"drives": "/E:"}, {"size": False}, {"listing": "dos", "size": False, "drives": "/E:"})):
            with self.subTest(options):
                (self.root / "E" / f"Apps{number}").mkdir()
                self.assertTrue(self.send(self.xbox(self.server(**options), folder=f"E:\\Apps{number}"), ["y"]))
                home = self.root / "E" / f"Apps{number}" / "Galaxy-Box"
                self.assertEqual((home / "default.xbe").read_bytes(), (self.source / "default.xbe").read_bytes())
                self.assertEqual(sorted(p.name for p in home.rglob("*")), ["a file.txt", "default.xbe", "more"])

    def test_the_program_goes_last(self):
        (self.source / "zzz.txt").write_text("x")
        self.assertEqual([parts[-1] for _, parts in deploy.files_in(self.source)], ["zzz.txt", "default.xbe"])

    def test_says_what_it_replaces_and_asks(self):
        self.home().mkdir()
        (self.home() / "DEFAULT.XBE").write_bytes(b"old")
        (self.home() / "other.txt").write_text("stays")
        xbox = self.xbox(self.server())
        self.assertFalse(self.send(xbox, ["n"]))
        self.assertIn("REPLACES the one there (3 bytes)", "\n".join(self.said))
        self.assertEqual((self.home() / "DEFAULT.XBE").read_bytes(), b"old")
        self.assertTrue(self.send(xbox, ["y"]))
        self.assertEqual((self.home() / "DEFAULT.XBE").stat().st_size, (self.source / "default.xbe").stat().st_size)
        self.assertEqual((self.home() / "other.txt").read_text(), "stays")

    def test_the_real_game_is_safe(self):
        self.home().mkdir()
        (self.home() / "GALAXY.GXP").write_bytes(b"real " * 100)
        (self.source / "GALAXY.GXP").write_bytes(b"made up")
        xbox = self.xbox(self.server())
        for answers, sure in ((["y"], False), ([""], False), ([], True)):
            with self.subTest(answers), self.assertRaisesRegex(deploy.DeployError, "Nothing was copied"):
                self.send(xbox, answers, sure)
        self.assertEqual((self.home() / "GALAXY.GXP").read_bytes(), b"real " * 100)
        self.assertFalse((self.home() / "default.xbe").exists())
        self.assertTrue(self.send(xbox, ["galaxy.gxp"]))
        self.assertEqual((self.home() / "GALAXY.GXP").read_bytes(), b"made up")

    def test_only_in_its_own_folder(self):
        xbox = self.xbox(self.server())
        for parts in (("..", "x"), ("a/b",), ("a\\b",), (".",), ("",)):
            with self.subTest(parts), self.assertRaises(deploy.DeployError):
                xbox.own_path(parts)
        with self.assertRaisesRegex(deploy.DeployError, "has no folder E:"):
            self.send(self.xbox(self.server(), folder="E:\\Games"), ["y"])
        self.assertFalse((self.root / "E" / "Games").exists())
        server = self.server()
        self.send(self.xbox(server), ["y"])
        written = [rest for verb, rest in server.commands if verb in ("STOR", "MKD")]
        self.assertTrue(written and all(rest.startswith("/E/Apps/Galaxy-Box") for rest in written), written)

    def test_names_the_xbox_cannot_have(self):
        for name in ("x" * 43, "größe.txt"):
            path = self.source / name
            path.write_text("x")
            with self.subTest(name), self.assertRaisesRegex(deploy.DeployError, "can't be a file name"):
                deploy.files_in(self.source)
            path.unlink()

    def test_a_connection_that_drops(self):
        server = self.server()
        server.drop_after = [1000, 100000]
        self.assertTrue(self.send(self.xbox(server), ["y"]))
        self.assertEqual((self.home() / "default.xbe").read_bytes(), (self.source / "default.xbe").read_bytes())
        self.assertEqual(self.slept, list(deploy.PAUSES))
        server.drop_after = [10] * 3
        with self.assertRaisesRegex(deploy.DeployError, "broke off three times"):
            self.send(self.xbox(server), ["y"])

    def test_a_copy_that_is_too_short(self):
        server = self.server()
        server.short = [5000]
        self.assertTrue(self.send(self.xbox(server), ["y"]))
        self.assertEqual((self.home() / "default.xbe").stat().st_size, (self.source / "default.xbe").stat().st_size)

    def test_switched_off(self):
        with socket.create_server(("127.0.0.1", 0)) as taken:
            port = taken.getsockname()[1]
        xbox = deploy.Xbox(deploy.Settings("127.0.0.1", port=port), 2, self.slept.append, self.said.append)
        with self.assertRaisesRegex(deploy.DeployError, "doesn't answer. Is it on"):
            self.send(xbox, ["y"])
        self.assertEqual(len(self.slept), 2)

    def test_wrong_password_is_not_tried_again(self):
        server = self.server(password="secret")
        with self.assertRaisesRegex(deploy.DeployError, "name or the password") as caught:
            self.send(self.xbox(server), ["y"])
        self.assertEqual([verb for verb, _ in server.commands].count("PASS"), 1)
        self.assertNotIn("secret", str(caught.exception))


class Fetching(Case):
    def setUp(self):
        super().setUp()
        self.logs = self.root / "E" / "UDATA" / "47580001"
        (self.logs / "42E8D9C1B38C" / "1").mkdir(parents=True)
        (self.logs / "boot.log").write_bytes(b"line\r\n" * 5000)
        (self.logs / "42E8D9C1B38C" / "1" / "GameData.bin").write_bytes(b"save")

    def test_logs_and_no_saves(self):
        server = self.server()
        server.drop_after = [100]
        target = self.folder / "logs here"
        deploy.fetch(self.xbox(server), target, say=self.said.append)
        self.assertEqual([p.name for p in target.rglob("*")], ["boot.log"])
        self.assertEqual((target / "boot.log").read_bytes(), (self.logs / "boot.log").read_bytes())
        self.assertFalse(server.verbs() & {"STOR", "MKD"})
        with self.assertRaisesRegex(deploy.DeployError, "is there already"):
            deploy.fetch(self.xbox(server), target, say=self.said.append)

    def test_saves_when_asked(self):
        target = self.folder / "all"
        deploy.fetch(self.xbox(self.server(listing="dos")), target, lambda parts: True, self.said.append)
        self.assertEqual((target / "42E8D9C1B38C" / "1" / "GameData.bin").read_bytes(), b"save")

    def test_log_beside_the_program(self):
        (self.logs / "boot.log").unlink()
        self.home().mkdir()
        with self.assertRaisesRegex(deploy.DeployError, "no logs"):
            deploy.fetch(self.xbox(self.server()), self.folder / "a", say=self.said.append)
        (self.home() / "boot.log").write_text("here")
        deploy.fetch(self.xbox(self.server()), self.folder / "b", say=self.said.append)
        self.assertEqual((self.folder / "b" / "boot.log").read_text(), "here")

    def test_names_from_the_other_side(self):
        rows = ["-rwxrwxrwx 1 x x 5 Jan 1 12:34 ../../evil", "-rwxrwxrwx 1 x x 5 Jan 1 12:34 C:\\evil", "drwxrwxrwx 1 x x 0 Jan 1 12:34 ..", "total 5", ""]
        xbox = mock.Mock()
        xbox.list.side_effect = lambda folder: deploy.parse_list(rows) if folder == deploy.LOGS else {}
        with self.assertRaisesRegex(deploy.DeployError, "no logs"):
            deploy.fetch(xbox, self.folder / "c", say=self.said.append)
        xbox.get.assert_not_called()


class Settings(Case):
    def test_folders(self):
        for text, right in (("E:\\Apps", "E:\\Apps"), ("/e/Apps/", "E:\\Apps"), ("E:/Apps/Galaxy-Box", "E:\\Apps"), ('"F:\\My Games"', "F:\\My Games"), ("G:", "G:\\")):
            self.assertEqual(deploy.check_folder(text), right)
        for text in ("", "Apps", "C:\\Apps", "E:\\..\\C", "E:\\a\nb", "Z"):
            with self.subTest(text), self.assertRaises(deploy.DeployError):
                deploy.check_folder(text) if text != "Z" else deploy.check_folder("E:\\é")

    def test_kept_and_private(self):
        path = self.folder / "build-owner" / "xbox.ini"
        deploy.save_settings(deploy.Settings("10.0.0.9", "me", "p%w=;d ", "F:\\Games", 2121), path)
        old = deploy.load_settings(path)
        self.assertEqual((old.address, old.user, old.folder, old.port), ("10.0.0.9", "me", "F:\\Games", 2121))
        self.assertEqual(old.password, "p%w=;d")  # ends of lines aren't kept; no server has a password that ends in a space
        if os.name != "nt":
            self.assertEqual(path.stat().st_mode & 0o777, 0o600)
        path.write_text("nonsense")
        with self.assertRaisesRegex(deploy.DeployError, "can't be read"):
            deploy.load_settings(path)

    def test_git_ignores_it(self):
        self.assertIn("/build*/", (ROOT / ".gitignore").read_text(encoding="utf-8").split())
        self.assertEqual(deploy.SETTINGS.parent.name, "build-owner")

    def test_no_password_on_the_command_line(self):
        said = io.StringIO()
        with contextlib.redirect_stdout(said), self.assertRaises(SystemExit):
            deploy.main(["--help"])
        self.assertNotIn("--pass", said.getvalue())

    def test_whole_command(self):
        server, path, said = self.server(), self.folder / "xbox.ini", io.StringIO()
        deploy.save_settings(deploy.Settings("127.0.0.1", port=server.port), path)
        with contextlib.redirect_stdout(said), contextlib.redirect_stderr(said):
            self.assertEqual(deploy.main([str(self.source), "--yes"], path), 0, said.getvalue())
            self.assertEqual(deploy.main([str(self.folder / "nothing")], path), 1)
            self.assertEqual(deploy.main(["--fetch", str(self.folder / "x")], path), 1)
        self.assertTrue((self.home() / "default.xbe").exists())
        self.assertNotIn("Traceback", said.getvalue())


if __name__ == "__main__":
    unittest.main()
