"""Shared by all checks: findings, the allow list, and the files git would publish."""
import os
import re
import subprocess
from dataclasses import dataclass
from fnmatch import fnmatchcase
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
ALLOW = HERE / "allow.txt"
STUBS = HERE / "stubs.txt"


def in_ci():
    return os.environ.get("CI", "").lower() == "true"


@dataclass(frozen=True)
class Finding:
    rule: str
    where: str    # path:line, or address and symbol
    problem: str
    fix: str
    key: str      # what an allow list entry is matched against: a path, or library:symbol

    def __str__(self):
        return f"{self.where}: [{self.rule}] {self.problem}\n    -> {self.fix}"


class NotRun(Exception):
    """The check had nothing to look at. A failure in CI, a visible message elsewhere."""


class ListError(Exception):
    """allow.txt or stubs.txt is malformed."""


class AllowList:
    """Lines of `rule pattern [until=path] # reason`. The reason is required.

    With until=, the entry stops working as soon as that path exists in the repo, so a temporary exception ends itself.
    """

    def __init__(self, text="", exists=lambda path: (REPO / path).exists(), name="allow.txt"):
        self.entries = []
        for number, line in enumerate(text.splitlines(), 1):
            body, _, reason = line.partition("#")
            if not body.strip():
                continue
            parts = body.split()
            until = parts.pop()[len("until="):] if parts[-1].startswith("until=") else None
            if len(parts) != 2 or not reason.strip():
                raise ListError(f"{name}:{number}: expected 'rule pattern [until=path] # reason'")
            if parts[0] == "magic":
                raise ListError(f"{name}:{number}: game data can't be allowed")
            if until and exists(until):
                continue
            self.entries.append((parts[0], parts[1]))

    @classmethod
    def load(cls):
        return cls(ALLOW.read_text("utf-8"))

    def covers(self, finding):
        return any(rule == finding.rule and fnmatchcase(finding.key, pattern) for rule, pattern in self.entries)


@dataclass
class TrackedFile:
    path: str
    mode: str
    blob: str
    data: bytes

    @property
    def is_text(self):
        if b"\0" in self.data:
            return False
        try:
            self.data.decode("utf-8")
            return True
        except UnicodeDecodeError:
            return False

    @property
    def text(self):
        return self.data.decode("utf-8", "replace")


def git(*args, cwd=REPO, stdin=None):
    return subprocess.run(["git", *args], cwd=cwd, input=stdin, capture_output=True, check=True).stdout


def read_blobs(blobs, cwd=REPO):
    """Contents for many blob ids, in order, from one git process."""
    out = git("cat-file", "--batch", cwd=cwd, stdin="".join(f"{b}\n" for b in blobs).encode())
    contents, at = [], 0
    for _ in blobs:
        end = out.index(b"\n", at)
        size = int(out[at:end].split()[2])
        contents.append(out[end + 1:end + 1 + size])
        at = end + size + 2
    return contents


def tracked_files(repo=REPO):
    """What git has staged or committed, not the working copy: that is what gets published."""
    rows = []
    for entry in git("ls-files", "-s", "-z", cwd=repo).decode("utf-8", "surrogateescape").split("\0"):
        if entry:
            meta, path = entry.split("\t", 1)
            rows.append((path, *meta.split()[:2]))
    plain = [row for row in rows if row[1] != "160000"]
    data = dict(zip((r[2] for r in plain), read_blobs([r[2] for r in plain], repo)))
    return [TrackedFile(path, mode, blob, data.get(blob, b"")) for path, mode, blob in rows]


C_FAMILY = re.compile(r"\.(c|cc|cpp|cxx|h|hh|hpp|inl|inc|ipp|s|asm)$", re.I)
_TOKENS = re.compile(r'//[^\n]*|/\*.*?(?:\*/|\Z)|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])\'', re.S)


def without_comments(text):
    """Blank out C comments, keeping strings (inline assembly lives in them) and line numbers."""
    def replace(match):
        token = match[0]
        return "\n" * token.count("\n") + " " if token.startswith("/") else token
    return _TOKENS.sub(replace, text)
