"""Tests for tools/setup.py. No network: a local server stands in for GitHub.

    python3 -m unittest discover -s tests/tools
"""
import contextlib
import hashlib
import http.server
import io
import json
import os
import re
import stat
import sys
import tarfile
import tempfile
import threading
import unittest
import zipfile
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import setup  # noqa: E402

TOKEN = "secret-token-value"


def make_zip(entries, modes=None):
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w") as z:
        for name, content in entries.items():
            info = zipfile.ZipInfo(name)
            info.external_attr = (modes or {}).get(name, 0) << 16
            z.writestr(info, content)
    return data.getvalue()


class Server:
    """Serves {path: bytes, or a URL to redirect to} and remembers each request."""

    def __init__(self, routes):
        self.routes, self.seen = routes, []
        owner = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                owner.seen.append((self.path, self.headers.get("Authorization")))
                body = owner.routes.get(self.path)
                if isinstance(body, str):
                    self.send_response(302)
                    self.send_header("Location", body)
                    body = b""
                else:
                    self.send_response(404 if body is None else 200)
                    body = body or b""
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *args):
                pass

        self.http = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.url = f"http://127.0.0.1:{self.http.server_port}"
        threading.Thread(target=self.http.serve_forever, daemon=True).start()

    def close(self):
        self.http.shutdown()
        self.http.server_close()


class SetupTest(unittest.TestCase):
    archive = make_zip({"top/bin/tool": b"#!tool", "top/readme": b"text", "other/file": b"x"})

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.cache = Path(folder.name).resolve() / "cache"
        env = {k: v for k, v in os.environ.items() if k not in ("GH_TOKEN", "GITHUB_TOKEN")}
        env.update(GXB_CACHE=str(self.cache), no_proxy="127.0.0.1")
        for patch in (mock.patch.dict(os.environ, env, clear=True),
                      mock.patch.object(setup.shutil, "which", return_value=None)):  # hide a real gh
            patch.start()
            self.addCleanup(patch.stop)

    def server(self, routes):
        server = Server(routes)
        self.addCleanup(server.close)
        return server

    def pins(self, upstream="http://127.0.0.1:9/none", sha256=None):
        asset = {"file": "tool.zip", "sha256": sha256 or hashlib.sha256(self.archive).hexdigest(),
                 "size": len(self.archive), "upstream": upstream, "root": "top"}
        return {"mirror": {"repo": "o/r", "tag": "t-1"}, "sdk": {"commit": "0" * 40},
                "tools": {"tool": {"assets": {host: asset for host in setup.HOSTS}}}}

    def run_main(self, pins, *args):
        path = self.cache.parent / "pins.json"
        path.write_text(json.dumps(pins))
        output = io.StringIO()
        with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
            code = setup.main(["--pins", str(path), "--only", "tool", *args])
        return code, output.getvalue()

    def assert_nothing_left(self, pins):
        self.assertFalse(setup.tool_dir(pins, "tool").exists())
        self.assertEqual(list((self.cache / "tmp").iterdir()), [])

    def test_installs_from_upstream_without_a_token(self):
        server = self.server({"/tool.zip": self.archive})
        pins = self.pins(server.url + "/tool.zip")
        code, output = self.run_main(pins)
        self.assertEqual(code, 0, output)
        tool = setup.tool_dir(pins, "tool")
        self.assertEqual(sorted(p.name for p in tool.rglob("*")), ["bin", "readme", "tool"])
        if os.name != "nt":
            self.assertTrue((tool / "bin/tool").stat().st_mode & stat.S_IXUSR)
            self.assertFalse((tool / "readme").stat().st_mode & stat.S_IXUSR)
        self.assertEqual(self.run_main(pins)[0], 0)
        self.assertEqual(len(server.seen), 1, "the second run must not download")

    def test_changed_hash_fails(self):
        server = self.server({"/tool.zip": self.archive})
        pins = self.pins(server.url + "/tool.zip", sha256="0" * 64)
        code, output = self.run_main(pins)
        self.assertEqual(code, 3)
        self.assertIn("HASH MISMATCH", output)
        self.assert_nothing_left(pins)

    def test_changed_hash_fails_when_the_real_tool_is_installed(self):
        server = self.server({"/tool.zip": self.archive})
        self.assertEqual(self.run_main(self.pins(server.url + "/tool.zip"))[0], 0)
        self.assertEqual(self.run_main(self.pins(server.url + "/tool.zip", sha256="0" * 64))[0], 3)

    def mirror(self, content):
        storage = self.server({"/signed": content})
        api = self.server({
            "/repos/o/r/releases/tags/t-1": json.dumps({"assets": [{"id": 7, "name": "tool.zip"}]}).encode(),
            "/repos/o/r/releases/assets/7": storage.url + "/signed"})
        patch = mock.patch.object(setup, "API", api.url)
        patch.start()
        self.addCleanup(patch.stop)
        os.environ["GH_TOKEN"] = TOKEN
        return api, storage

    def test_mirror_is_first_and_the_token_stays_with_the_api(self):
        api, storage = self.mirror(self.archive)
        upstream = self.server({"/tool.zip": self.archive})
        code, output = self.run_main(self.pins(upstream.url + "/tool.zip"))
        self.assertEqual(code, 0, output)
        self.assertEqual({auth for _, auth in api.seen}, {"Bearer " + TOKEN})
        self.assertEqual(storage.seen, [("/signed", None)])
        self.assertEqual(upstream.seen, [])
        self.assertNotIn(TOKEN, output)

    def test_changed_file_on_the_mirror_fails(self):
        self.mirror(self.archive + b"changed")
        upstream = self.server({"/tool.zip": self.archive})
        self.assertEqual(self.run_main(self.pins(upstream.url + "/tool.zip"))[0], 3)

    def test_music_is_only_on_the_mirror_and_not_needed(self):
        song = b"a tone"
        pins = {**self.pins(), "music": {"file": "tool.zip", "sha256": hashlib.sha256(song).hexdigest(), "size": len(song)}}
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertIsNone(setup.install_music(pins))  # nobody to ask
            self.mirror(song + b"changed")
            self.assertRaises(setup.HashMismatch, setup.install_music, pins)
            api, _ = self.mirror(song)
            self.assertEqual(setup.install_music(pins).read_bytes(), song)
            asked = len(api.seen)
            self.assertEqual(setup.install_music(pins), setup.music_path(pins))
        self.assertEqual(len(api.seen), asked, "the second time must not download")
        self.assertEqual(list((self.cache / "tmp").iterdir()), [])

    def test_the_mirror_has_the_music_too(self):
        upstream = self.server({"/tool.zip": self.archive})
        pins = {**self.pins(upstream.url + "/tool.zip"), "licenses": [],
                "music": {"file": "song", "sha256": hashlib.sha256(b"a tone").hexdigest(), "size": 6}}
        pins["tools"]["tool"].update(version="1", source="somewhere")
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertRaisesRegex(setup.SetupError, "put song into", setup.make_mirror, pins)
            (setup.mirror_dir(pins) / "song").write_bytes(b"another")
            self.assertRaises(setup.HashMismatch, setup.make_mirror, pins)
            (setup.mirror_dir(pins) / "song").write_bytes(b"a tone")
            setup.make_mirror(pins)
        self.assertIn("  song\n", (setup.mirror_dir(pins) / "SHA256SUMS").read_text())

    def test_falls_back_to_upstream_unless_mirror_only(self):
        upstream = self.server({"/tool.zip": self.archive})
        api = self.server({})
        os.environ["GITHUB_TOKEN"] = TOKEN
        pins = self.pins(upstream.url + "/tool.zip")
        with mock.patch.object(setup, "API", api.url):
            code, output = self.run_main(pins, "--mirror-only")
            self.assertEqual((code, upstream.seen), (1, []))
            self.assertNotIn(TOKEN, output)
            self.assert_nothing_left(pins)
            self.assertEqual(self.run_main(pins)[0], 0)

    def test_two_setups_at_once(self):
        server = self.server({"/tool.zip": self.archive})
        pins = self.pins(server.url + "/tool.zip")
        errors = []
        start = threading.Barrier(6)

        def install():
            try:
                start.wait()
                setup.install_tool(pins, "tool", "linux-x64")
            except Exception as error:
                errors.append(error)

        with contextlib.redirect_stdout(io.StringIO()):
            threads = [threading.Thread(target=install) for _ in range(6)]
            for thread in threads:
                thread.start()
            for thread in threads:
                thread.join()
        self.assertEqual(errors, [])
        self.assertEqual((setup.tool_dir(pins, "tool", "linux-x64") / "readme").read_bytes(), b"text")
        self.assertEqual(list((self.cache / "tmp").iterdir()), [])

    def extract(self, name, data):
        self.cache.mkdir(parents=True, exist_ok=True)
        archive, target = self.cache / name, self.cache / "target"
        archive.write_bytes(data)
        target.mkdir(exist_ok=True)
        setup.extract(archive, target)

    def test_refuses_paths_outside_the_target(self):
        for name in ("../evil", "a/../../evil", "/evil", "C:/evil", "C:evil", "..\\evil", "\\evil"):
            with self.subTest(name), self.assertRaisesRegex(setup.SetupError, "unsafe path"):
                self.extract("bad.zip", make_zip({name: b"x"}))
        self.assertFalse((self.cache / "evil").exists())

    def test_refuses_links(self):
        with self.assertRaisesRegex(setup.SetupError, "link"):
            self.extract("bad.zip", make_zip({"link": b"/etc"}, {"link": stat.S_IFLNK | 0o777}))
        data = io.BytesIO()
        with tarfile.open(fileobj=data, mode="w:gz") as t:
            link = tarfile.TarInfo("link")
            link.type, link.linkname = tarfile.SYMTYPE, "/etc"
            t.addfile(link)
        with self.assertRaisesRegex(setup.SetupError, "link"):
            self.extract("bad.tar.gz", data.getvalue())

    def test_hosts(self):
        for system, machine, host in (("Windows", "AMD64", "windows-x64"), ("Windows", "ARM64", "windows-x64"),
                                      ("Darwin", "arm64", "macos-arm64"), ("Darwin", "x86_64", "macos-x64"),
                                      ("Linux", "x86_64", "linux-x64")):
            with mock.patch("platform.system", return_value=system), mock.patch("platform.machine", return_value=machine):
                self.assertEqual(setup.host_name(), host)
        with mock.patch("platform.system", return_value="Linux"), mock.patch("platform.machine", return_value="aarch64"):
            self.assertRaises(setup.SetupError, setup.host_name)

    def test_real_pins_are_complete(self):
        pins = setup.load_pins()
        self.assertRegex(pins["sdk"]["commit"], r"^[0-9a-f]{40}$")
        self.assertEqual(set(pins["tools"]), {"llvm", "rxdk", "dotnet", "cmake", "ninja"})
        hashes = {}
        for tool in pins["tools"].values():
            self.assertEqual(set(tool["assets"]), set(setup.HOSTS))
            for asset in tool["assets"].values():
                self.assertTrue(re.fullmatch(r"[0-9a-f]{64}", asset["sha256"]))
                self.assertTrue(asset["upstream"].startswith("https://"))
                self.assertEqual(hashes.setdefault(asset["file"], asset["sha256"]), asset["sha256"])


if __name__ == "__main__":
    unittest.main()
