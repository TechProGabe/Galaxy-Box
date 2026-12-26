#!/usr/bin/env python3
"""Fetch Petari at the pinned commit and keep our changes to it as one patch per file.

  sync    third_party/petari = pinned commit + port/patches
  export  port/patches = what third_party/petari changes
  check   the patches apply and export gives the same bytes back (CI)

Petari is only ever fetched from. Pushing is disabled in every clone made here.
"""
import argparse
import contextlib
import hashlib
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import time
from pathlib import Path

URL = "https://github.com/SMGCommunity/Petari"
PIN = "91e1a3a725698bf1663a33256ec521911d29f303"
NO_PUSH = "DISABLED-never-push-to-petari"


class Error(Exception):
    pass


# --- git ---------------------------------------------------------------------

def git(*args, gitdir=None, tree=None, index=None, stdin=None, network=False, ok=True):
    """Run git and return the completed process. Output is bytes: Petari has Japanese text.

    Everything local ignores the user's and system's config, so patch bytes do not depend on the
    computer. Network fetches keep it, for proxies and certificates.
    """
    drop = ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_OBJECT_DIRECTORY", "GIT_COMMON_DIR",
            "GIT_NAMESPACE", "GIT_DIFF_OPTS", "GIT_EXTERNAL_DIFF", "GIT_CONFIG_PARAMETERS",
            "GIT_CONFIG_COUNT")
    env = {k: v for k, v in os.environ.items() if k not in drop}
    env["GIT_TERMINAL_PROMPT"] = "0"
    if not network:
        env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull, GIT_ATTR_NOSYSTEM="1")
    cmd = ["git"]
    for setting in ("core.autocrlf=false", "core.eol=lf", "core.safecrlf=false", "core.longpaths=true",
                    "core.quotePath=true", "core.attributesFile=" + os.devnull,
                    "core.excludesFile=" + os.devnull, "core.hooksPath=" + os.devnull, "gc.auto=0"):
        cmd += ["-c", setting]
    if gitdir:
        cmd.append("--git-dir=" + str(gitdir))
    if tree:
        cmd.append("--work-tree=" + str(tree))
        env_cwd = str(tree)
    else:
        env_cwd = None
    if index:
        env["GIT_INDEX_FILE"] = str(index)
    try:
        done = subprocess.run(cmd + [str(a) for a in args], cwd=env_cwd, env=env, input=stdin,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    except FileNotFoundError:
        raise Error("git was not found; install Git and try again")
    if ok and done.returncode:
        raise Error("git %s failed:\n%s" % (args[0], done.stderr.decode("utf-8", "replace").strip()))
    return done


def in_tree(tree, *args, **kw):
    # Explicit --git-dir: without it a broken tree would make git act on the Galaxy-Box repo around it.
    return git(*args, gitdir=Path(tree) / ".git", tree=tree, **kw)


# --- files -------------------------------------------------------------------

def rmtree(path):
    def writable(func, target, _):  # git marks objects read-only, which stops Windows deleting them
        os.chmod(target, stat.S_IWRITE)
        func(target)
    if os.path.isdir(path):
        shutil.rmtree(path, onerror=writable)


def cache_dir():
    if os.environ.get("GXB_CACHE"):
        return Path(os.environ["GXB_CACHE"]).expanduser().resolve()
    if os.name == "nt":
        base = os.environ.get("LOCALAPPDATA") or str(Path.home() / "AppData" / "Local")
        return Path(base) / "galaxy-box"
    return Path.home() / ".cache" / "galaxy-box"


@contextlib.contextmanager
def locked(path):
    """Exclusive lock between processes. The OS drops it if we die, so it never goes stale."""
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "a+b") as handle:
        waiting = False
        while True:
            try:
                if os.name == "nt":
                    import msvcrt
                    handle.seek(0)
                    msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
                else:
                    import fcntl
                    fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except OSError:
                if not waiting:
                    print("waiting for another petari.py to finish...", file=sys.stderr)
                    waiting = True
                time.sleep(0.2)
        try:
            yield
        finally:
            if os.name == "nt":
                handle.seek(0)
                msvcrt.locking(handle.fileno(), msvcrt.LK_UNLCK, 1)


def read_patches(patches):
    """{path in Petari: patch bytes} for port/patches, plus any files that do not belong there."""
    found, strays = {}, []
    for folder, _, names in os.walk(patches):
        for name in sorted(names):
            full = Path(folder) / name
            rel = full.relative_to(patches).as_posix()
            if name.startswith("."):
                continue
            if rel.endswith(".patch"):
                found[rel[:-len(".patch")]] = full.read_bytes()
            else:
                strays.append(rel)
    return found, strays


def digests(patch_set):
    return {path: hashlib.sha256(data).hexdigest() for path, data in patch_set.items()}


# --- clones ------------------------------------------------------------------

def disable_push(gitdir, url):
    git("remote", "add", "origin", url, gitdir=gitdir)
    git("remote", "set-url", "--push", "origin", NO_PUSH, gitdir=gitdir)


def has_pin(gitdir, pin):
    done = git("rev-parse", "--verify", "-q", "refs/gxb/pin^{commit}", gitdir=gitdir, ok=False)
    return done.returncode == 0 and done.stdout.strip().decode() == pin


def cached_clone(cache, url, pin):
    """Bare clone holding the pin. Caller holds the lock.

    Built under another name and renamed when complete, so an interrupted download is never used.
    """
    clone = cache / ("petari-%s.git" % pin[:12])
    if clone.is_dir() and has_pin(clone, pin):
        return clone
    partial = cache / (clone.name + ".partial")
    rmtree(partial)
    rmtree(clone)
    git("init", "-q", "--bare", partial)
    disable_push(partial, url)
    print("fetching Petari %s from %s" % (pin[:8], url), file=sys.stderr)
    shallow = git("fetch", "-q", "--no-tags", "--depth=1", "origin", pin,
                  gitdir=partial, network=True, ok=False)
    if shallow.returncode:  # a server that will not serve a bare commit id
        git("fetch", "-q", "--tags", "origin", "+refs/heads/*:refs/remotes/origin/*",
            gitdir=partial, network=True)
    git("update-ref", "refs/gxb/pin", pin, gitdir=partial)
    os.replace(partial, clone)
    return clone


def make_tree(dest, clone, url, pin):
    """A working copy of the pin with file bytes exactly as committed."""
    git("init", "-q", dest)
    gitdir = dest / ".git"
    disable_push(gitdir, url)
    for key, value in (("core.autocrlf", "false"), ("core.eol", "lf")):
        git("config", key, value, gitdir=gitdir)
    info = gitdir / "info"
    info.mkdir(exist_ok=True)
    # Outranks any .gitattributes inside Petari: no line ending or filter rewrites.
    (info / "attributes").write_bytes(b"* -text -filter -ident -working-tree-encoding !diff\n")
    in_tree(dest, "fetch", "-q", "--no-tags", "--depth=1", clone, "refs/gxb/pin")
    in_tree(dest, "checkout", "-q", "--detach", pin)


def apply_patches(tree, patches, patch_set):
    for path in sorted(patch_set):
        file = patches / (path + ".patch")
        listed = in_tree(tree, "apply", "--numstat", "-z", file, ok=False)
        if listed.returncode:
            raise Error("%s: not a valid patch:\n%s" % (file, listed.stderr.decode("utf-8", "replace").strip()))
        touched = [os.fsdecode(e.split(b"\t", 2)[2]) for e in listed.stdout.split(b"\0") if e]
        if touched != [path]:
            raise Error("%s: must change only %s, but changes %s" % (file, path, ", ".join(touched) or "nothing"))
        done = in_tree(tree, "apply", "--index", "--whitespace=nowarn", file, ok=False)
        if done.returncode:
            raise Error("%s: does not apply:\n%s" % (file, done.stderr.decode("utf-8", "replace").strip()))


def tree_patches(tree, pin, extra_paths=()):
    """{path: patch bytes} for everything in the working copy that differs from the pin."""
    with tempfile.TemporaryDirectory() as temp:
        index = Path(temp) / "index"  # a scratch index leaves whatever the developer staged alone
        in_tree(tree, "read-tree", pin, index=index)
        in_tree(tree, "add", "-A", index=index)
        # Files that Petari's .gitignore matches, but that a patch or the developer added on purpose.
        staged = in_tree(tree, "diff", "--cached", "--name-only", "-z", "--no-renames",
                         "--diff-filter=A", pin).stdout.split(b"\0")
        forced = {os.fsencode(p) for p in extra_paths} | set(filter(None, staged))
        forced = sorted(p for p in forced if os.path.isfile(os.path.join(os.fsencode(str(tree)), p)))
        if forced:
            in_tree(tree, "--literal-pathspecs", "add", "-f", "--pathspec-from-file=-",
                    "--pathspec-file-nul", index=index, stdin=b"\0".join(forced))
        names = in_tree(tree, "diff-index", "--cached", "--name-only", "-z", "--no-renames", pin,
                        index=index).stdout.split(b"\0")
        result = {}
        for name in filter(None, names):
            path = os.fsdecode(name)
            data = in_tree(tree, "--literal-pathspecs", "diff-index", "--cached", "-p", "--binary",
                           "--full-index", "--no-renames", "--no-ext-diff", "--no-textconv",
                           "--no-color", "--unified=3", "--diff-algorithm=myers",
                           "--no-indent-heuristic", "--src-prefix=a/", "--dst-prefix=b/",
                           pin, "--", path, index=index).stdout
            if b"\nGIT binary patch\n" not in data:  # binary patches need the hashes to apply
                head, mark, body = data.partition(b"\n--- ")
                head = b"\n".join(l for l in head.split(b"\n") if not l.startswith(b"index "))
                if not mark and not head.endswith(b"\n"):
                    head += b"\n"
                data = head + mark + body
            result[path] = data
        return result


def ignored_files(tree, exported):
    out = in_tree(tree, "ls-files", "-z", "--others", "--ignored", "--exclude-standard").stdout
    return sorted(set(os.fsdecode(n) for n in out.split(b"\0") if n) - set(exported))


# --- commands ----------------------------------------------------------------

class Project:
    def __init__(self, root):
        self.root = Path(root).resolve()
        self.tree = self.root / "third_party" / "petari"
        self.patches = self.root / "port" / "patches"
        self.url = os.environ.get("GXB_PETARI_URL") or URL
        self.pin = os.environ.get("GXB_PETARI_PIN") or PIN
        self.cache = cache_dir()

    def lock(self):
        return locked(self.cache / "petari.lock")

    def state(self):
        """What the working copy and port/patches held at the last sync or export."""
        try:
            return json.loads((self.tree / ".git" / "gxb-state.json").read_text("utf-8"))
        except (OSError, ValueError):
            return {}

    @staticmethod
    def save_state(tree, pin, in_the_tree, on_disk):
        data = {"pin": pin, "tree": digests(in_the_tree), "disk": digests(on_disk)}
        (tree / ".git" / "gxb-state.json").write_text(json.dumps(data, sort_keys=True), "utf-8")

    def unexported(self):
        """Why replacing the working copy would lose work, or None."""
        if not self.tree.exists() or (self.tree.is_dir() and not any(self.tree.iterdir())):
            return None
        state = self.state()
        pin = state.get("pin", self.pin)
        disk, _ = read_patches(self.patches)
        try:
            if not (self.tree / ".git").is_dir():
                raise Error("it is not a clone made by this tool")
            current = tree_patches(self.tree, pin, set(disk) | set(state.get("tree", {})))
            ignored = ignored_files(self.tree, current)
        except Error as error:
            return "cannot tell what is in it: %s" % error
        now = digests(current)
        lost = []
        if now != state.get("tree") and now != digests(disk):
            before = state.get("tree", digests(disk))
            lost = sorted(p for p in set(now) | set(before) if now.get(p) != before.get(p))
        lost += ["%s (ignored by Petari, export skips it)" % p for p in ignored]
        return "edits that are not exported:\n  " + "\n  ".join(lost[:20]) if lost else None

    def sync(self, force):
        with self.lock():
            clone = cached_clone(self.cache, self.url, self.pin)
            why = None if force else self.unexported()
            if why:
                raise Error("%s has %s\nRun `petari.py export` first, or `sync --force` to throw them away."
                            % (self.tree, why))
            disk, strays = read_patches(self.patches)
            if strays:
                raise Error("not a .patch file in port/patches: " + ", ".join(strays))
            work = self.root / "build" / "petari-sync"  # ignored by git, same drive as third_party
            rmtree(work)
            work.mkdir(parents=True)
            new = work / "new"
            make_tree(new, clone, self.url, self.pin)
            apply_patches(new, self.patches, disk)
            self.save_state(new, self.pin, tree_patches(new, self.pin, disk), disk)
            self.tree.parent.mkdir(parents=True, exist_ok=True)
            if self.tree.exists():
                os.replace(self.tree, work / "old")
            os.replace(new, self.tree)
            rmtree(work)
        print("third_party/petari: %s with %d patches" % (self.pin[:8], len(disk)))

    def export(self, force):
        with self.lock():
            if not (self.tree / ".git").is_dir():
                raise Error("%s is missing; run `petari.py sync` first" % self.tree)
            state = self.state()
            pin = state.get("pin", self.pin)
            if pin != self.pin and not force:
                raise Error("third_party/petari was synced at %s but the pin is %s; run `petari.py sync`"
                            % (pin[:8], self.pin[:8]))
            disk, _ = read_patches(self.patches)
            new = tree_patches(self.tree, pin, set(disk) | set(state.get("tree", {})))
            # A patch that changed under us (a merge, a hand edit) must not be silently undone.
            then, was, will = state.get("disk", {}), digests(disk), digests(new)
            changed = sorted(p for p in set(was) | set(then)
                             if was.get(p) != then.get(p) and was.get(p) != will.get(p))
            if changed and not force:
                raise Error("port/patches changed since the last sync, and export would overwrite:\n  %s\n"
                            "Keep a copy of your edits and `sync --force`, or `export --force` to overwrite."
                            % "\n  ".join(changed[:20]))
            written = removed = 0
            for path in sorted(set(disk) - set(new)):
                file = self.patches / (path + ".patch")
                file.unlink()
                removed += 1
                folder = file.parent
                while folder != self.patches and not any(folder.iterdir()):
                    folder.rmdir()
                    folder = folder.parent
            for path, data in sorted(new.items()):
                if disk.get(path) == data:
                    continue
                file = self.patches / (path + ".patch")
                file.parent.mkdir(parents=True, exist_ok=True)
                temp = file.parent / ".petari-export.tmp"
                temp.write_bytes(data)
                os.replace(temp, file)
                written += 1
            self.save_state(self.tree, pin, new, new)
            for path in ignored_files(self.tree, new):
                print("warning: not exported, Petari ignores it: " + path, file=sys.stderr)
        print("port/patches: %d patches, %d written, %d removed" % (len(new), written, removed))

    def check(self):
        disk, strays = read_patches(self.patches)
        if strays:
            raise Error("not a .patch file in port/patches: " + ", ".join(strays))
        if disk:
            with self.lock():
                clone = cached_clone(self.cache, self.url, self.pin)
            temp = Path(tempfile.mkdtemp(prefix="petari-check-"))
            try:
                tree = temp / "petari"
                make_tree(tree, clone, self.url, self.pin)
                apply_patches(tree, self.patches, disk)
                new = tree_patches(tree, self.pin, disk)
            finally:
                rmtree(temp)
            wrong = sorted(p for p in set(disk) | set(new) if disk.get(p) != new.get(p))
            if wrong:
                raise Error("patches differ from what export writes (run sync, then export):\n  "
                            + "\n  ".join(wrong[:20]))
        print("petari check: %d patches ok" % len(disk))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=("sync", "export", "check"))
    parser.add_argument("--force", action="store_true",
                        help="sync: discard unexported edits; export: overwrite changed patches")
    parser.add_argument("--root", default=Path(__file__).resolve().parent.parent,
                        help="repository to work in (default: the one holding this script)")
    args = parser.parse_args(argv)
    if hasattr(sys.stderr, "reconfigure"):  # Windows consoles may not be able to print Japanese paths
        sys.stdout.reconfigure(errors="replace")
        sys.stderr.reconfigure(errors="replace")
    project = Project(args.root)
    try:
        if args.command == "check":
            project.check()
        else:
            getattr(project, args.command)(args.force)
    except (Error, OSError) as error:
        print("petari.py: %s" % error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
