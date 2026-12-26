"""tools/petari.py against a tiny made-up repository. No network, no Petari code."""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / "tools" / "petari.py"
ODD = "src/日本 語 [x].cpp"
FILES = {
    "src/a.cpp": "// ゲーム\nint a;\nint b;\nint c;\n".encode(),
    "src/crlf.txt": b"one\r\ntwo\r\n",
    "src/noeol.h": b"#define X 1",
    "src/gone.cpp": b"int gone;\n",
    "src/empty.h": b"",
    "data.bin": b"\0\1\2\3" * 8,
    ODD: b"int odd;\n",
    ".gitignore": b"*.log\n",
    ".gitattributes": b"*.cpp text eol=crlf\n",
}


def run_git(cwd, *args):
    subprocess.run(["git", "-c", "core.autocrlf=false", "-c", "user.name=t", "-c", "user.email=t@t", *args],
                   cwd=cwd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def write(base, name, data):
    path = base / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


class PetariTest(unittest.TestCase):
    def setUp(self):
        self.temp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.temp, True)
        upstream = self.temp / "upstream"
        upstream.mkdir()
        run_git(upstream, "init", "-q")
        (upstream / ".git" / "info").mkdir(exist_ok=True)
        (upstream / ".git" / "info" / "attributes").write_bytes(b"* -text\n")
        for name, data in FILES.items():
            write(upstream, name, data)
        run_git(upstream, "add", "-A")
        run_git(upstream, "commit", "-qm", "base")
        pin = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=upstream).decode().strip()
        self.env = dict(os.environ, GXB_CACHE=str(self.temp / "cache"),
                        GXB_PETARI_URL=upstream.as_uri(), GXB_PETARI_PIN=pin)
        self.upstream = upstream
        self.root = self.temp / "work"
        self.root.mkdir()
        self.tree = self.root / "third_party" / "petari"
        self.patches = self.root / "port" / "patches"

    def tool(self, *args, code=0, env=None, root=None):
        done = subprocess.run([sys.executable, str(SCRIPT), *args, "--root", str(root or self.root)],
                              env=dict(self.env, **(env or {})), capture_output=True)
        out = (done.stdout + done.stderr).decode("utf-8", "replace")
        self.assertEqual(done.returncode, code, out)
        return out

    def exported(self):
        return {p.relative_to(self.patches).as_posix(): p.read_bytes()
                for p in self.patches.rglob("*") if p.is_file()}

    def edit_everything(self):
        write(self.tree, "src/a.cpp", "// ゲーム\nint a;\nint B;\nint c;\n".encode())
        write(self.tree, "src/crlf.txt", b"one\r\n2\r\n")
        write(self.tree, "src/noeol.h", b"#define X 2")
        write(self.tree, "data.bin", b"\0\9" * 9)
        write(self.tree, ODD, b"int even;\n")
        write(self.tree, "src/new dir/new.cpp", b"int n;\n")
        write(self.tree, "src/new empty.h", b"")
        (self.tree / "src/gone.cpp").unlink()
        (self.tree / "src/empty.h").unlink()

    def snapshot(self):
        return {p.relative_to(self.tree).as_posix(): p.read_bytes() for p in self.tree.rglob("*")
                if p.is_file() and ".git" not in p.relative_to(self.tree).parts}

    def test_empty_round_trip(self):
        self.tool("check")
        self.tool("sync")
        self.assertEqual(self.snapshot(), FILES)
        self.tool("export")
        self.assertEqual(self.exported(), {})
        self.tool("check")
        self.tool("sync")
        push = subprocess.check_output(["git", "remote", "get-url", "--push", "origin"], cwd=self.tree)
        self.assertIn(b"DISABLED", push)

    def test_edit_add_delete_round_trip(self):
        self.tool("sync")
        self.edit_everything()
        want = self.snapshot()
        self.tool("export")
        first = self.exported()
        self.assertEqual(sorted(first), sorted(n + ".patch" for n in (
            "src/a.cpp", "src/crlf.txt", "src/noeol.h", "data.bin", ODD, "src/new dir/new.cpp",
            "src/new empty.h", "src/gone.cpp", "src/empty.h")))
        self.assertNotIn(b"\nindex ", first["src/a.cpp.patch"])
        self.tool("check")
        self.tool("sync")
        self.assertEqual(self.snapshot(), want)
        self.tool("export")
        self.assertEqual(self.exported(), first)

    def test_reverting_removes_patch(self):
        self.tool("sync")
        write(self.tree, "src/new dir/new.cpp", b"int n;\n")
        self.tool("export")
        shutil.rmtree(self.tree / "src" / "new dir")
        self.tool("export")
        self.assertEqual(self.exported(), {})
        self.assertEqual(list(self.patches.iterdir()) if self.patches.exists() else [], [])

    def test_user_git_config_does_not_change_patches(self):
        self.tool("sync")
        self.edit_everything()
        self.tool("export")
        first = self.exported()
        config = self.temp / "gitconfig"
        config.write_text("[core]\n\tautocrlf = true\n[diff]\n\tnoprefix = true\n\texternal = false\n"
                          "\tcontext = 9\n\talgorithm = histogram\n")
        env = {"GIT_CONFIG_GLOBAL": str(config), "GIT_EXTERNAL_DIFF": "false", "GIT_DIFF_OPTS": "-u9"}
        shutil.rmtree(self.patches)
        self.tool("export", "--force", env=env)
        self.assertEqual(self.exported(), first)
        self.tool("check", env=env)

    def test_sync_refuses_unexported_edits(self):
        self.tool("sync")
        write(self.tree, "src/a.cpp", b"mine\n")
        self.assertIn("src/a.cpp", self.tool("sync", code=1))
        self.assertEqual((self.tree / "src/a.cpp").read_bytes(), b"mine\n")
        self.tool("sync", "--force")
        self.assertEqual(self.snapshot(), FILES)
        write(self.tree, "notes.log", b"ignored by upstream\n")
        self.assertIn("notes.log", self.tool("sync", code=1))

    def test_new_patches_are_taken_and_never_undone_by_export(self):
        other = self.temp / "other"
        self.tool("sync", root=other)
        write(other / "third_party" / "petari", "src/a.cpp", b"theirs\n")
        self.tool("export", root=other)
        self.tool("sync")
        shutil.copytree(other / "port", self.root / "port")  # like a git pull
        self.assertIn("src/a.cpp", self.tool("export", code=1))
        self.tool("sync")  # tree is untouched since the last sync, so no --force
        self.assertEqual((self.tree / "src/a.cpp").read_bytes(), b"theirs\n")

    def test_bad_patch(self):
        write(self.patches, "src/a.cpp.patch",
              b"diff --git a/src/a.cpp b/src/a.cpp\n--- a/src/a.cpp\n+++ b/src/a.cpp\n@@ -1 +1 @@\n-nope\n+x\n")
        self.assertIn("does not apply", self.tool("check", code=1))
        self.tool("sync", code=1)
        self.assertFalse(self.tree.exists())
        write(self.patches, "src/a.cpp.patch", b"garbage\n")
        self.assertIn("not a valid patch", self.tool("check", code=1))

    def test_wrong_path_two_files_and_strays(self):
        self.tool("sync")
        write(self.tree, "src/a.cpp", b"x\n")
        write(self.tree, "src/noeol.h", b"y\n")
        self.tool("export")
        a, b = self.patches / "src/a.cpp.patch", self.patches / "src/noeol.h.patch"
        good = a.read_bytes()
        a.write_bytes(good + b.read_bytes())
        self.assertIn("must change only", self.tool("check", code=1))
        a.write_bytes(good)
        os.replace(b, self.patches / "src/wrong.h.patch")
        self.assertIn("must change only", self.tool("check", code=1))
        (self.patches / "src/wrong.h.patch").unlink()
        a.write_bytes(good.replace(b"diff --git", b"comment\ndiff --git"))
        self.assertIn("differ from what export writes", self.tool("check", code=1))
        a.write_bytes(good)
        self.tool("check")
        write(self.patches, "src/a.cpp.orig", b"")
        self.assertIn("not a .patch file", self.tool("check", code=1))

    def test_two_syncs_at_once_and_after_interruption(self):
        partial = self.temp / "cache" / ("petari-%s.git.partial" % self.env["GXB_PETARI_PIN"][:12])
        write(partial, "junk", b"half a download")
        write(self.root / "build" / "petari-sync" / "new", "junk", b"half a tree")
        roots = [self.root, self.temp / "second"]
        procs = [subprocess.Popen([sys.executable, str(SCRIPT), "sync", "--root", str(r)], env=self.env,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE) for r in roots]
        output = b"".join(p.communicate()[1] for p in procs)
        self.assertEqual([p.returncode for p in procs], [0, 0], output)
        self.assertEqual(output.count(b"fetching"), 1, output)
        self.assertFalse(partial.exists())
        shutil.rmtree(self.upstream, onerror=lambda f, p, _: (os.chmod(p, 0o700), f(p)))
        self.tool("sync")  # a filled cache needs no network


if __name__ == "__main__":
    unittest.main()
