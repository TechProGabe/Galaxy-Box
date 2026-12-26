"""Checks on tracked files. None needs the toolchain."""
import json
import re
import struct
import sys

import common
from common import C_FAMILY, Finding, NotRun, without_comments

MIB = 1 << 20

# --- game data -------------------------------------------------------------------------------------

MAGIC = {  # at offset 0
    b"RARC": "RARC archive", b"Yaz0": "Yaz0 compressed file", b"Yay0": "Yay0 compressed file",
    b"U\xaa8-": "U8 archive", b"J3D1": "J3D model or animation", b"J3D2": "J3D model or animation",
    b"bres": "BRRES archive", b"RVZ\x01": "RVZ disc image", b"WIA\x01": "WIA disc image", b"WBFS": "WBFS disc image",
    b"CISO": "CISO disc image", b"\x01\xc0\x0b\xb1": "GCZ disc image", b"XBEH": "Xbox executable",
    b"XPR0": "Xbox resource pack", b"XPR1": "Xbox resource pack", b"RSTM": "BRSTM audio", b"RSAR": "BRSAR audio",
    b"RWAV": "RWAV audio", b"RWAR": "RWAR audio", b"RWSD": "RWSD audio", b"RBNK": "RBNK audio", b"RSEQ": "RSEQ audio",
    b"STRM": "AST audio", b"AA_<": "JAudio archive", b"IBNK": "JAudio bank", b"WSYS": "JAudio wave list",
    b"BARC": "JAudio sequence archive", b"THP\0": "THP video", b"RFNT": "BRFNT font", b"RFNA": "BRFNA font",
    b"FONTbfn1": "BFN font", b"MESGbmg1": "BMG text", b"RLYT": "BRLYT layout", b"RLAN": "BRLAN animation",
    b"JPAC": "JPA particles", b"JEFF": "JPA particles", b"GXBPACK": "Galaxy-Box game pack",
    b"\0\0\0\x20Is\0\0": "Wii WAD", b"\0\0\0\x20ib\0\0": "Wii WAD", b"\0\x20\xaf\x30": "TPL texture",
}
MAGIC_AT = [(0x18, b"\x5d\x1c\x9e\xa3", "Wii disc image"), (0x1C, b"\xc2\x33\x9f\x3d", "GameCube disc image"),
            (0x218, b"\x5d\x1c\x9e\xa3", "Wii disc image in WBFS"), (0x8001, b"CD001", "ISO disc image"),
            (0x10000, b"MICROSOFT*XBOX*MEDIA", "Xbox disc image")]
FORBIDDEN = set("""iso xiso rvz wbfs wia ciso cso gcm gcz nkit wad gxp dol rel arc rarc szs yaz0 bdl bmd bti btk brk bck
 bca bva blk bmg brfnt bfn brlyt brlan brres tpl jpc brstm brsar brwav baa bnk aw ast thp xbe bin rom key sav raw dump
 dll exe lib obj o a so dylib pdb map zip 7z gz xz bz2 zst tar rar""".split())
ART = {"png": b"\x89PNG\r\n\x1a\n", "bmp": b"BM", "ico": b"\0\0\1\0", "wav": b"RIFF", "ogg": b"OggS", "tga": b""}
ART_LIMIT = MIB
TEXT_LIMIT = MIB // 2
ENCODED = re.compile(r"[A-Za-z0-9+/=_-]{4096}|(?:0x[0-9A-Fa-f]{1,8}[uUlL]*\s*,\s*){2048}|(?:\\x[0-9A-Fa-f]{2}){2048}")
OUT = "remove the file from git, and from the branch's history if it was committed"


def is_dol(data):
    """A DOL has no magic: 18 file offsets, 18 load addresses, 18 sizes, big-endian, all of which must make sense."""
    if len(data) < 0x100:
        return False
    words = struct.unpack(">57I", data[:0xE4])
    used = [(o, a, s) for o, a, s in zip(words[:18], words[18:36], words[36:54]) if s]
    return (words[0] == 0x100 and bool(used) and 0x80000000 <= words[56] < 0x81800000
            and all(o >= 0x100 and 0x80000000 <= a < 0x94000000 for o, a, _ in used))


def what_data(data):
    for magic, name in MAGIC.items():
        if data.startswith(magic):
            return name
    for offset, magic, name in MAGIC_AT:
        if data[offset:offset + len(magic)] == magic:
            return name
    return "GameCube or Wii executable (DOL)" if is_dol(data) else None


def check_data(files):
    """game data, console files and unexplained binaries"""
    for f in files:
        name = f.path.rsplit("/", 1)[-1].lower()
        extension = name.rsplit(".", 1)[-1] if "." in name else ""
        art = f.path.startswith("assets/") and extension in ART
        found = what_data(f.data)
        if found:
            yield Finding("magic", f.path, f"looks like a {found}", OUT, f.path)
        elif extension in FORBIDDEN or ".gxp." in name or name.startswith("keys."):
            yield Finding("extension", f.path, f"'{name}' is a kind of file that must not be committed", OUT, f.path)
        elif f.is_text:
            if len(f.data) > TEXT_LIMIT:
                yield Finding("big", f.path, f"text file of {len(f.data)} bytes, the limit is {TEXT_LIMIT}",
                              "generate it at build time, or add an allow list entry with the reason", f.path)
            hit = ENCODED.search(f.text)
            if hit:
                line = f.text.count("\n", 0, hit.start()) + 1
                yield Finding("encoded", f"{f.path}:{line}", "a long run of encoded bytes",
                              "game data may not be committed in any form; if this is ours, add an allow list entry", f.path)
            if f.path.endswith(".patch") and re.search(r"^GIT binary patch", f.text, re.M):
                yield Finding("binary", f.path, "a binary patch, whose contents can't be checked",
                              "generate the file at build time instead", f.path)
        elif not art:
            yield Finding("binary", f.path, f"binary file of {len(f.data)} bytes outside assets/",
                          "only our own art under assets/ may be binary; otherwise add an allow list entry", f.path)
        elif not f.data.startswith(ART[extension]):
            yield Finding("binary", f.path, f"contents don't match .{extension}", OUT, f.path)
        elif len(f.data) > ART_LIMIT:
            yield Finding("big", f.path, f"{len(f.data)} bytes, the limit for art is {ART_LIMIT}", "make it smaller", f.path)


# --- keys ------------------------------------------------------------------------------------------

KEY_WORDS = re.compile(r"(common|korean|title|disc|disk|aes|encrypt\w*|decrypt\w*|boot ?rom|bios|eeprom|hdd|console|cert\w*|"
                       r"signing|sd|nand|otp|private|secret|xbox|wii|dvd)[ _-]?(\w+[ _-])?(key|iv)\b|\bkey ?= ?[\"'{]", re.I)
_BYTE = r"(?:0x|\\x)?[0-9A-Fa-f]{2}"
KEY_VALUE = re.compile(rf"(?<![0-9A-Za-z]){_BYTE}(?:[\s,:]*{_BYTE}){{15}}(?![\s,:]*{_BYTE}(?![0-9A-Za-z])|[0-9A-Za-z])")


def check_keys(files):
    """encryption keys"""
    for f in files:
        if len(f.data) in (16, 32) and not f.is_text:
            yield Finding("key", f.path, f"{len(f.data)} random-looking bytes: the size of a key", OUT, f.path)
        if not f.is_text:
            continue
        text = f.text
        for match in re.finditer(r"-----BEGIN [A-Z ]*PRIVATE KEY-----", text):
            line = text.count("\n", 0, match.start()) + 1
            yield Finding("key", f"{f.path}:{line}", "a private key", OUT + ", and replace the key", f.path)
        if not KEY_WORDS.search(text):
            continue
        lines = text.splitlines()
        for match in KEY_VALUE.finditer(text):
            digits = re.sub(r"0x|\\x|[^0-9A-Fa-f]", "", match[0])
            first = text.count("\n", 0, match.start())
            # A made-up value such as 32 zeros is fine; a real key uses many different digits.
            if len(set(digits.lower())) >= 8 and KEY_WORDS.search("\n".join(lines[max(0, first - 2):first + 3])):
                yield Finding("key", f"{f.path}:{first + 1}", "16 bytes of hex next to words about a key",
                              "never commit a key; read it from the user's own file. If it isn't one, rename or allow it", f.path)


# --- Petari ----------------------------------------------------------------------------------------

PETARI_PATHS = re.compile(r"^(src|include)/Game/|(^|/)(JSystem|RVL_SDK|RVLFaceLib|MSL_C(PP)?|MetroTRK|nw4r)/")
WINDOW = 6  # this many meaningful lines in a row, the same as Petari's, is a copy


def meaningful_lines(text):
    """(line number, normalized line), leaving out includes, braces and other lines any file may share."""
    for number, line in enumerate(without_comments(text).splitlines(), 1):
        line = "".join(line.split())
        if len(line) >= 10 and not line.startswith(("#include", "#pragma", "#if", "#endif", "#define", "namespace")):
            yield number, line


def windows(text):
    lines = list(meaningful_lines(text))
    for i in range(len(lines) - WINDOW + 1):
        chunk = lines[i:i + WINDOW]
        if len({line for _, line in chunk}) >= WINDOW - 1:  # not a table of the same line
            yield chunk[0][0], hash("\n".join(line for _, line in chunk))


def petari_source():
    """(blob ids, texts of its C and C++ files) from the clone tools/petari.py made, or None."""
    sys.path.insert(0, str(common.HERE.parent))
    import petari
    clone = petari.cache_dir() / f"petari-{petari.PIN[:12]}.git"
    if not clone.exists():
        return None
    rows = [r.split("\t", 1) for r in common.git("ls-tree", "-rz", petari.PIN, cwd=clone).decode().split("\0") if r]
    blobs = {path: meta.split()[2] for meta, path in rows if meta.split()[1] == "blob"}
    code = [blob for path, blob in blobs.items() if C_FAMILY.search(path)]
    return set(blobs.values()), [data.decode("utf-8", "replace") for data in common.read_blobs(code, clone)]


def check_petari(files, source=petari_source):
    """Petari's code outside port/patches/"""
    fix = "Petari is fetched, never committed. Put a small patch in port/patches/ or write our own code"
    ours = [f for f in files if not f.path.startswith("port/patches/") and f.data.strip()]
    flagged = set()
    for f in ours:
        if PETARI_PATHS.search(f.path):
            flagged.add(f.path)
            yield Finding("petari", f.path, "this path belongs to Petari", fix, f.path)
    upstream = source()
    if upstream is None:
        raise NotRun("only paths were checked: no Petari clone in the cache. Run 'python3 tools/petari.py sync' first")
    blobs, texts = upstream
    mine = {}
    for f in ours:
        if f.path in flagged:
            continue
        if f.blob in blobs:
            yield Finding("petari", f.path, "the same file is in Petari", fix, f.path)
        elif C_FAMILY.search(f.path) and f.is_text:
            for line, value in windows(f.text):
                mine.setdefault(value, []).append((f.path, line))
    copied = {}
    if mine:
        for text in texts:
            for _, value in windows(text):
                for path, line in mine.get(value, ()):
                    copied[path] = min(line, copied.get(path, line))
    for path, line in sorted(copied.items()):
        yield Finding("petari", f"{path}:{line}", f"{WINDOW} or more lines in a row are the same as in Petari", fix, path)


# --- timing ----------------------------------------------------------------------------------------

TIMING = [
    (re.compile(r"\b(__|_)?rdtscp?\b|\b__builtin_ia32_rdtscp?\b|\b__builtin_readcyclecounter\b|\b(__)?rdpmc\b", re.I),
     "reads the CPU's cycle counter"),
    (re.compile(r"0x0f\s*,\s*0x31\b|_emit\s+(0x0f|0fh)\s+(__asm\s+)?_emit\s+(0x31|31h)", re.I),
     "reads the CPU's cycle counter, written as bytes"),
    (re.compile(r"\bQueryPerformance(Counter|Frequency)\b"), "RXDK's version counts CPU cycles"),
    # 733, 733333, 733'333'333, 733.33, 733e6, and 733333333 in hex
    (re.compile(r"(?<![\w.'])733(?:'?\d{3}){0,2}(?:\.\d*)?(?:e\+?\d+)?[uUlLfF]*(?![\w'])|\b0x2BB5C755[uUlL]*\b", re.I),
     "assumes the CPU runs at 733 MHz"),
]
CODE_PATHS = re.compile(r"(^|/)CMakeLists\.txt$|\.cmake$")


def patch_lines(text):
    """(line number in the patch, added line), with comments removed as they would be in the patched file."""
    hunk = []

    def flush():
        body = without_comments("\n".join(line[1:] for _, line in hunk)).split("\n")
        return [(number, new) for (number, line), new in zip(hunk, body) if line.startswith("+")]

    for number, line in enumerate(text.splitlines(), 1):
        if line.startswith(("@@", "diff --git", "+++", "---")):
            yield from flush()
            hunk = []
        elif line.startswith((" ", "+")):
            hunk.append((number, line))
    yield from flush()


def check_timing(files):
    """cycle counters and 733 MHz constants in code that runs on the Xbox"""
    for f in files:
        if f.path.startswith("prep/") or not f.is_text:
            continue
        if f.path.endswith(".patch"):
            lines = patch_lines(f.text)
        elif C_FAMILY.search(f.path):
            lines = enumerate(without_comments(f.text).split("\n"), 1)
        elif CODE_PATHS.search(f.path):
            lines = ((n, line.partition("#")[0]) for n, line in enumerate(f.text.split("\n"), 1))
        else:
            continue
        for number, line in lines:
            for pattern, why in TIMING:
                hit = pattern.search(line)
                if hit:
                    yield Finding("timing", f"{f.path}:{number}", f"'{hit[0]}' {why}",
                                  "use gxb_time_ns() (docs/boot-safety.md)", f.path)


# --- pins ------------------------------------------------------------------------------------------

LATEST = re.compile(r"\S*/latest(?=[/\s\"'?]|$)\S*|[\w./-]+[:@]latest\b|\bversion:\s*[\"']?latest\b", re.I)
MOVING = re.compile(r"raw\.githubusercontent\.com/[\w.-]+/[\w.-]+/(?:refs/heads/)?(main|master|dev|HEAD)/")
USES = re.compile(r"^\s*(?:-\s*)?uses:\s*[\"']?([^\s\"'#]+)")
SHA = re.compile(r"[0-9a-f]{40}")


def check_pins(files):
    """downloads and actions that can change under us"""
    for f in files:
        if f.path == "tools/pins.json":
            yield from check_pin_file(f)
        if not (f.path.startswith(".github/") and f.path.endswith((".yml", ".yaml"))):
            continue
        for number, line in enumerate(f.text.splitlines(), 1):
            line = re.sub(r"(^|\s)#.*", "", line)
            where = f"{f.path}:{number}"
            uses = USES.match(line)
            if uses:
                name, _, version = uses[1].partition("@")
                pinned = name.startswith("./") or SHA.fullmatch(version) or re.fullmatch(r"sha256:[0-9a-f]{64}", version)
                if not pinned:
                    yield Finding("action", where, f"'{uses[1]}' is not pinned to a commit",
                                  "write the full 40-digit commit after @ and the version in a comment", f.path)
                continue
            hit = LATEST.search(line) or MOVING.search(line)
            if hit:
                yield Finding("latest", where, f"'{hit[0]}' can change at any time",
                              "download a fixed version and check its SHA-256", f.path)
            if re.search(r"\b(python3?|py)\s+\S*tools/setup\.py\b(?!.*--mirror-only)", line):
                yield Finding("latest", where, "setup.py without --mirror-only may download upstream's 'latest' release",
                              "add --mirror-only", f.path)


def check_pin_file(f):
    def bad(what, fix):
        return Finding("pin", f.path, what, fix, f.path)
    try:
        pins = json.loads(f.text)
        tag, commit, tools = pins["mirror"]["tag"], pins["sdk"]["commit"], pins["tools"]
    except (ValueError, KeyError, TypeError) as error:
        yield bad(f"can't be read: {error!r}", "see docs/toolchain.md")
        return
    if not re.search(r"\d$", tag) or "latest" in tag:
        yield bad(f"mirror tag '{tag}' is not a numbered release", "use toolchain-<number>")
    if not SHA.fullmatch(commit):
        yield bad(f"sdk commit '{commit}' is not a full commit", "write all 40 digits")
    for tool, info in tools.items():
        for host, asset in info.get("assets", {}).items():
            if not re.fullmatch(r"[0-9a-f]{64}", str(asset.get("sha256", ""))):
                yield bad(f"{tool} for {host} has no valid SHA-256", "add the hash of the file on our mirror")


# --- portability and build files -------------------------------------------------------------------

SHELL = re.compile(r"\.(sh|bash|zsh|ksh|fish|bat|cmd|ps1|command)$|(^|/)(GNU)?makefile$", re.I)
SHEBANG = re.compile(rb"#!.*\b(sh|bash|zsh|dash|ksh|fish)\b")
RESERVED = re.compile(r'[<>:"|?*\\\x00-\x1f]|[ .](/|$)|(^|/)(con|prn|aux|nul|com\d|lpt\d)(\.[^/]*)?(/|$)', re.I)
MAX_PATH = 120


def check_files(files):
    """things that break on Windows or a Mac"""
    spelled = {}
    for f in files:
        def bad(rule, problem, fix, where=f.path, path=f.path):
            return Finding(rule, where, problem, fix, path)
        if f.mode == "120000":
            yield bad("symlink", "symbolic link", "commit a real file; Windows can't check out links")
            continue
        if len(f.path) > MAX_PATH:
            yield bad("path", f"path is {len(f.path)} characters, the limit is {MAX_PATH}", "use shorter names")
        if RESERVED.search(f.path):
            yield bad("path", "Windows can't create this name", "rename it")
        parts = f.path.split("/")
        for i in range(1, len(parts) + 1):
            prefix = "/".join(parts[:i])
            first = spelled.setdefault(prefix.casefold(), prefix)
            if first != prefix:
                yield bad("case", f"differs from '{first}' only by case", "rename one of them")
                break
        if SHELL.search(f.path) or SHEBANG.match(f.data):
            yield bad("shell", "shell script or makefile", "write it in Python 3, standard library only")
        if f.is_text:
            # A patch to a file that has CRLF needs CRLF in its body, but never in its headers.
            pattern = rb"(?m)^(diff |--- |\+\+\+ |@@ )[^\n]*\r$" if f.path.endswith(".patch") else rb"\r\n"
            hit = re.search(pattern, f.data)
            if hit:
                line = f.data.count(b"\n", 0, hit.start()) + 1
                yield bad("crlf", "Windows line ending", "save with LF; see .gitattributes", f"{f.path}:{line}")


LINK_FLAGS = re.compile(r"unresolved-symbols|--noinhibit-exec|(?<![\w-])[/-]force(:\w+)?\b|-z[ ,]*undefs|allow-multiple-definition", re.I)
BUILD_FILES = re.compile(r"(^|/)CMakeLists\.txt$|\.cmake$|^tools/build\.py$|\.rsp$")


def check_linkflags(files):
    """linker flags that hide missing functions"""
    for f in files:
        if BUILD_FILES.search(f.path):
            for number, line in enumerate(f.text.splitlines(), 1):
                hit = LINK_FLAGS.search(line.partition("#")[0])
                if hit:
                    yield Finding("linkflags", f"{f.path}:{number}", f"'{hit[0]}' lets a missing function through",
                                  "add a stub and list it in tools/checks/stubs.txt", f.path)


CHECKS = {"data": check_data, "keys": check_keys, "petari": check_petari, "timing": check_timing, "pins": check_pins,
          "files": check_files, "linkflags": check_linkflags}
