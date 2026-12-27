#!/usr/bin/env python3
"""Makes the files of a release from a clean checkout, and looks through them. Python 3.10+, no packages.

    python3 tools/package.py                   dist/Galaxy-Box-Prep-<version>.html, the one file that players need, and what goes with it
                                               (on Windows: py tools/package.py)
    python3 tools/package.py --tag v0.2.0      the same, if the tag fits the version in CMakeLists.txt. v0.2.0-rc1 fits too
    python3 tools/package.py --cargo PATH      a cargo that isn't on the PATH; rustc has to be beside it
    python3 tools/package.py --check ZIP       only looks through a finished package of this commit

First run tools/setup.py. docs/release.md says what a release needs and who does what. Nothing is uploaded here.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import base64
import getpass
import gzip
import hashlib
import io
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(REPO / "tools"), str(REPO / "tools" / "checks")]
import binary  # noqa: E402
import common  # noqa: E402
import notices  # noqa: E402
import setup  # noqa: E402
import source  # noqa: E402
import xbe_header  # noqa: E402

OUT = REPO / "dist"
BUILD = REPO / "build-xbox"
PAGE = "Galaxy-Box Prep.html"
XBE, MUSIC, ICON = "Galaxy-Box/default.xbe", "Galaxy-Box/LOADING.GXM", "Galaxy-Box/default.tbn"
# All that may be in a package, in its order. The folder is what goes to the Xbox.
FILES = ("README.txt", PAGE, XBE, MUSIC, ICON, "LICENSE.txt", "NOTICE.txt", "LICENSES.txt")
# What the page carries, by the name that it has in the folder which the page makes: all of the above but the page itself.
OWN = {name.removeprefix("Galaxy-Box/") if name.startswith("Galaxy-Box/") else f"about/{name}": name for name in FILES if name != PAGE}
DATE = (1980, 1, 1, 0, 0, 0)


class PackageError(Exception):
    """One or two plain sentences."""


# --- making it ------------------------------------------------------------------------------------------------------

def git(*args):
    return subprocess.run(["git", *args], cwd=REPO, stdout=subprocess.PIPE, check=True, text=True).stdout.strip()


def version():
    return re.search(r"^project\(\w+ VERSION ([\d.]+)", notices.read(REPO / "CMakeLists.txt"), re.M)[1]


def release_name(tag, number):
    """'0.2.0-rc1' from the tag v0.2.0-rc1. Without a tag, the version."""
    if tag is None:
        return number
    match = re.fullmatch(r"v(\d+\.\d+\.\d+)(-[a-z0-9.]+)?", tag)
    if not match or match[1] != number:
        raise PackageError(f"the tag {tag} doesn't fit: CMakeLists.txt says version {number}, so it has to be v{number}, or for a test v{number}-rc1")
    return tag[1:]


def build_environment(environ):
    """Without anything that makes another program than the one for players."""
    kept = {k: v for k, v in environ.items() if k == "GXB_CACHE" or not (k.startswith("GXB_") or k in ("CFLAGS", "CXXFLAGS", "CPPFLAGS", "LDFLAGS"))}
    return {**kept, "GXB_START_GAME": "1"}


def run(*command, env=None):
    print("+", " ".join(Path(c).name if os.path.isabs(str(c)) else str(c) for c in command), flush=True)
    if subprocess.run([str(c) for c in command], cwd=REPO, env=env).returncode:
        raise PackageError(f"{Path(command[1]).name if len(command) > 1 else command[0]} failed")


def llvm_license(pins):
    asset = next(a for a in pins["licenses"] if a["file"] == "LICENSE-llvm-project.txt")
    temp = setup.temp_folder("license")
    try:
        return notices.read(setup.fetch(pins, asset, temp, mirror_only=True))
    finally:
        setup.remove_tree(temp)


def source_address(pins, name, tagged):
    return f"https://github.com/{pins['mirror']['repo']}/tree/" + (f"v{name}" if tagged else git("rev-parse", "HEAD"))


def make_files(pins, name, tagged, texts):
    """All but the page."""
    fill = {"VERSION": name, "SOURCE": source_address(pins, name, tagged)}
    readme = re.sub(r"\{\{(\w+)\}\}", lambda m: fill[m[1]], notices.read(REPO / "tools" / "player_readme.txt"))
    return {
        "README.txt": readme.encode("utf-8"),
        XBE: (BUILD / "default.xbe").read_bytes(),
        MUSIC: (BUILD / pins["music"]["file"]).read_bytes(),
        ICON: (REPO / "assets" / "title_image.png").read_bytes(),  # the name that dashboards look for, whatever kind of picture it is
        "LICENSE.txt": notices.read(REPO / "LICENSE").encode("utf-8"),
        "NOTICE.txt": notices.read(REPO / "NOTICE").encode("utf-8"),
        "LICENSES.txt": texts.encode("utf-8"),
    }


def make_zip(files, names=FILES):
    """The same bytes for the same files, on every system and with every Python: no dates, no rights, and stored, because what
    compression gives depends on zlib's version. The biggest file is music, which hardly gets smaller."""
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_STORED) as z:
        for name in names:
            info = zipfile.ZipInfo(name, DATE)
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            z.writestr(info, files[name])
    return out.getvalue()


def make_pages(files, cargo):
    """The page with everything else of the package inside, so that it is all a player needs, and the files of the website, which is the same page."""
    folder = setup.temp_folder("own")
    try:
        for name, source_name in OWN.items():
            (folder / name).parent.mkdir(parents=True, exist_ok=True)
            (folder / name).write_bytes(files[source_name])
        out, site = REPO / "build-prep" / PAGE, folder / "site"
        build = (sys.executable, REPO / "prep" / "web" / "build.py", "--cargo", cargo, "--own", folder)
        run(*build, "--out", out)
        run(*build, "--site", site)
        return out.read_bytes(), {path.relative_to(site).as_posix(): path.read_bytes() for path in sorted(site.rglob("*")) if path.is_file()}
    finally:
        setup.remove_tree(folder)


# --- looking through it ---------------------------------------------------------------------------------------------

HOME = re.compile(rb"(?:/Users/|/home/|[A-Za-z]:[\\/]+Users[\\/]+)[A-Za-z0-9_.-]+")
LONG_TEXT = re.compile(rb"[A-Za-z0-9+/]{200,}={0,2}")
TITLE_AT, TITLE_ID = 8, 0x47580001  # in the certificate, and the one in CMakeLists.txt


def personal_words():
    """What this computer knows about the person who runs this, and must not get into a package."""
    words = {str(Path.home()), str(REPO)}
    try:
        words.add(getpass.getuser())
    except (KeyError, OSError):
        pass
    for key in ("user.name", "user.email"):
        words.add(subprocess.run(["git", "config", key], cwd=REPO, stdout=subprocess.PIPE, text=True).stdout.strip())
    # Names that every such computer has, and that are words in other people's texts.
    return {w for w in words if len(w) > 2 and w not in ("root", "runner", "user", "admin", "runneradmin")}


def personal(data, words):
    """The first place with a home folder or one of the words, also in what a page carries encoded, or None."""
    layers = [data]
    for match in LONG_TEXT.finditer(data):
        body = match[0].rstrip(b"=")
        layers.append(base64.b64decode(body + b"=" * (-len(body) % 4)) if len(body) % 4 != 1 else b"")
    patterns = [HOME] + [re.compile(rb"(?<![A-Za-z0-9])" + re.escape(form) + rb"(?![A-Za-z0-9])")
                         for w in words for form in {w.encode("utf-8"), w.replace("\\", "/").encode("utf-8"), w.encode("utf-16-le")}]
    for layer in layers:
        for pattern in patterns:
            match = pattern.search(layer)
            if match:
                return match[0].decode("utf-8", "replace")
    return None


def carried(page):
    """The files that a page carries, by name."""
    return {match[1].decode(): base64.b64decode(match[2]) for match in re.finditer(rb'<script type="text/plain" data-own="([^"]+)">([A-Za-z0-9+/=]*)</script>', page)}


def site_problems(site, files, words):
    """Everything wrong with the website's files, beside a package that is good."""
    page = site.get("index.html", b"")
    listed = re.search(rb'id="own-list">([^<]*)<', page)
    beside = json.loads(listed[1]) if listed else None
    if not beside:
        return ["the website's page has no list of Galaxy-Box's files"]
    problems = []
    if b'id="test-dol">null<' not in page:
        problems.append("the website's page is one for tests, which takes a made-up disc")
    if [one["name"] for one in beside] != ["default.xbe"] + sorted(set(OWN) - {"default.xbe"}):
        problems.append("the website's page lists other files than the package has")
    if set(site) != {"index.html"} | {one["at"] for one in beside}:
        problems.append("the website has other files than its page lists")
    for one in beside:
        content = files.get(OWN.get(one["name"]))
        if one["at"] in site and (gzip.decompress(site[one["at"]]) != content or hashlib.sha256(content or b"").hexdigest() != one["sha256"]):
            problems.append(f"the website has another {one['name']} than the package")
    found = personal(page, words)
    if found:
        problems.append(f"the website's page has a name or a folder of this computer in it: {found}")
    return problems


def program_problems(xbe, number, commit, made_at):
    try:
        program = binary.Xbe(xbe)
    except ValueError as error:
        return [str(error)]
    problems = []
    wanted = f"{number} {commit} release".encode()
    if wanted + b"\0" not in xbe:
        found = re.search(rb"\d+\.\d+\.\d+ (?:[0-9a-f]{10}\+?|unknown) (?:release|debug)", xbe)
        problems.append(f"is of another build: {found[0].decode() if found else 'no build name in it'} instead of {wanted.decode()}")
    if b"starting the game" not in xbe:
        problems.append("never starts the game: it was built without GXB_START_GAME")
    marks = [m for m in ("script.txt", "prof.txt", "prof.bin") if m.encode() in xbe]
    if marks:
        problems.append(f"is a developer build: it has {', '.join(marks)}")
    title = struct.unpack_from("<I", xbe, struct.unpack_from("<I", xbe, 0x118)[0] - program.base + TITLE_AT)[0]
    problems += [f"isn't fit to be given away: {fault}" for fault in xbe_header.faults(xbe, made_at)]
    if title != TITLE_ID:
        problems.append(f"has the title ID {title:08x} instead of {TITLE_ID:08x}")
    return problems


def problems_of(data, number, commit, made_at, music_sha256, words, names):
    """Everything wrong with a finished package. `made_at`: the commit's time. `names`: what has to have a license in it."""
    try:
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            rows = z.infolist()
            if tuple(row.filename for row in rows) != FILES:
                return [f"it should hold {', '.join(FILES)}, and holds {', '.join(row.filename for row in rows)}"]
            files = {row.filename: z.read(row) for row in rows}
    except zipfile.BadZipFile as error:
        return [f"it can't be read: {error}"]
    problems = [] if make_zip(files) == data else ["it isn't put together as tools/package.py does it: a date, a comment or another order"]
    for name, content in files.items():
        kind = "Galaxy-Box game pack" if content.startswith(b"GXBPACK\0") else source.what_data(content)
        if kind and (name, kind) != (XBE, "Xbox executable"):
            problems.append(f"{name} looks like a {kind}")
        problems += [f"{name}: {finding.problem}" for finding in source.check_keys([common.TrackedFile(name, "100644", "", content)])]
        found = personal(content, words)
        if found:
            problems.append(f"{name} has a name or a folder of this computer in it: {found}")
    if hashlib.sha256(files[MUSIC]).hexdigest() != music_sha256:
        problems.append(f"{MUSIC} isn't the song in tools/pins.json")
    if b'id="test-dol">null<' not in files[PAGE]:
        problems.append(f"{PAGE} is one for tests, which takes a made-up disc")
    problems += [f"{XBE} {problem}" for problem in program_problems(files[XBE], number, commit, made_at)]
    inside = carried(files[PAGE])
    if list(inside) != ["default.xbe"] + sorted(set(OWN) - {"default.xbe"}):
        problems.append(f"{PAGE} should carry {', '.join(OWN)}, and carries {', '.join(inside) or 'nothing'}")
    problems += [f"{PAGE} carries another {name} than the package" for name in inside if name in OWN and inside[name] != files[OWN[name]]]
    problems += [f"LICENSES.txt has nothing for {name}" for name in notices.missing(files["LICENSES.txt"].decode("utf-8"), names)]
    return problems


# --- the command ----------------------------------------------------------------------------------------------------

def tools_beside(cargo):
    """cargo and the rustc that belongs to it"""
    path = shutil.which(cargo)
    if not path:
        raise PackageError("there is no cargo here. Install Rust 1.96.0 with the target wasm32-unknown-unknown (docs/release.md)")
    beside = Path(path).with_name("rustc" + Path(path).suffix)
    return path, str(beside) if beside.exists() else "rustc"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--tag")
    parser.add_argument("--cargo", default="cargo")
    parser.add_argument("--out", type=Path, default=OUT)
    parser.add_argument("--check", type=Path, metavar="ZIP")
    args = parser.parse_args(argv)
    pins = setup.load_pins()
    number, commit = version(), git("rev-parse", "--short=10", "HEAD")
    name = release_name(args.tag, number)
    changed = git("status", "--porcelain")
    if changed:
        raise PackageError("a package is made only from what is committed. Changed or new here:\n" + changed)
    cargo, rustc = tools_beside(args.cargo)

    if not args.check:
        env = build_environment(os.environ)
        # Also stops if somebody works on the game's code here and hasn't exported it.
        run(sys.executable, REPO / "tools" / "petari.py", "sync")
        run(sys.executable, REPO / "tools" / "build.py", "--music", env=env)
        # In CI mode, where a check that can't run is a failure.
        run(sys.executable, REPO / "tools" / "checks" / "run.py", env={**env, "CI": "true"})

    build = binary.Build(BUILD)
    parts = notices.collect(build, setup.tool_dir(pins, "sdk"), llvm_license(pins), cargo, rustc)
    if args.check:
        data = args.check.read_bytes()
    else:
        files = make_files(pins, name, args.tag is not None, notices.write(parts))
        files[PAGE], site = make_pages(files, cargo)
        data = make_zip(files)
    problems = problems_of(data, number, commit, xbe_header.commit_time(), pins["music"]["sha256"], personal_words(), [part.name for part in parts])
    if not args.check:
        problems += site_problems(site, files, personal_words())
    symbols = (BUILD / "default.map").read_bytes()
    found = personal(symbols, personal_words())
    if found:
        problems.append(f"default.map has a name or a folder of this computer in it: {found}")
    if problems:
        raise PackageError("the package isn't good:\n  " + "\n  ".join(problems))
    if args.check:
        print(f"{args.check}: good, {len(parts)} parts with their licenses")
        return
    args.out.mkdir(parents=True, exist_ok=True)
    for old in args.out.iterdir():  # only what this script wrote: the folder may be anybody's
        if re.fullmatch(r"Galaxy-Box-[\w.-]+\.(html|zip|map)|SHA256SUMS\.txt", old.name) and old.is_file():
            old.unlink()
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        page = z.read(PAGE)
    results = {f"Galaxy-Box-Prep-{name}.html": page,  # all that a player has to download
               f"Galaxy-Box-{name}.zip": data,  # the same page, and what it carries as files
               f"Galaxy-Box-Site-{name}.zip": make_zip(site, sorted(site)),  # .github/workflows/pages.yml puts this on the website
               f"Galaxy-Box-{name}.map": symbols}  # tools/sym.py needs it for players' crash reports
    results["SHA256SUMS.txt"] = "".join(f"{hashlib.sha256(content).hexdigest()}  {file}\n" for file, content in results.items()).encode()
    for file, content in results.items():
        (args.out / file).write_bytes(content)
        print(f"{args.out / file}: {len(content):,} bytes, SHA-256 {hashlib.sha256(content).hexdigest()}")


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(errors="backslashreplace")  # Windows consoles can't print every name
    try:
        main()
    except (PackageError, notices.NoticeError, setup.SetupError, common.NotRun, OSError, subprocess.CalledProcessError) as error:
        sys.exit(f"package.py: {error}")
