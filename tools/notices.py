"""The license notices of everything that a release holds and we didn't write. For tools/package.py.

Nothing is written down by hand but where a text is: the crates come from Cargo's own answer about the locked versions, the libraries from the
linker's map, and the projects from NOTICE. Whatever is in one of them and has no text here stops the package.
"""
import json
import re
import subprocess
import sys
from collections import namedtuple
from html.parser import HTMLParser
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(REPO / "tools"), str(REPO / "tools" / "checks")]
TEXTS = REPO / "tools" / "licenses"
WASM = "wasm32-unknown-unknown"
LICENSE_FILE = re.compile(r"(licen[sc]e|copying|copyright|notice|unlicense)([-_.].*)?$", re.I)

Part = namedtuple("Part", "name license where texts")  # texts: [(name of the file, text)]


class NoticeError(Exception):
    pass


# --- the prep page --------------------------------------------------------------------------------------------------

def linked_crates(metadata, root="gxprep-web"):
    """The packages that are compiled into `root`: no build scripts, no tests, none of our own."""
    packages = {p["id"]: p for p in metadata["packages"]}
    nodes = {n["id"]: n for n in metadata["resolve"]["nodes"]}
    todo = [next(i for i, p in packages.items() if p["name"] == root and p["source"] is None)]
    seen = set(todo)
    while todo:
        for dep in nodes[todo.pop()]["deps"]:
            if dep["pkg"] not in seen and any(kind["kind"] is None for kind in dep["dep_kinds"]):
                seen.add(dep["pkg"])
                todo.append(dep["pkg"])
    return sorted((packages[i] for i in seen if packages[i]["source"]), key=lambda p: (p["name"], p["version"]))


def crate_part(package, texts=TEXTS):
    folder = Path(package["manifest_path"]).parent
    name = f"{package['name']} {package['version']}"
    found = [(f.name, read(f)) for f in sorted(folder.iterdir()) if f.is_file() and LICENSE_FILE.match(f.name)]
    ours = texts / f"{package['name']}-{package['version']}.txt"
    if ours.exists():
        found.append(("LICENSE", read(ours)))
    if not any(len(text) > 200 for _, text in found):  # one crate has a file that only says "MIT OR Apache-2.0"
        raise NoticeError(f"the crate {name} has no license text. Put it into {ours}, from the commit in the crate's .cargo_vcs_info.json")
    if not package["license"]:
        raise NoticeError(f"the crate {name} doesn't say its license")
    return Part(name, package["license"], "the prep page", found)


def cargo_metadata(cargo):
    # Not --offline: a new computer has to get the crates first. Their hashes are in Cargo.lock.
    result = subprocess.run([cargo, "metadata", "--locked", "--format-version", "1", "--filter-platform", WASM], cwd=REPO / "prep",
                            stdout=subprocess.PIPE, check=True)
    return json.loads(result.stdout)


class Words(HTMLParser):
    """The text of Rust's COPYRIGHT-library.html, with its lines."""

    def __init__(self):
        super().__init__()
        self.out, self.skip = [], False

    def handle_starttag(self, tag, attrs):
        self.skip = tag in ("title", "style")

    def handle_endtag(self, tag):
        self.skip = False

    def handle_data(self, data):
        if not self.skip:
            self.out.append(data)


def rust_part(rustc):
    """The standard library is compiled into the page too. Rust brings one file for it and all that it uses."""
    ask = lambda *what: subprocess.run([rustc, *what], cwd=REPO / "prep", stdout=subprocess.PIPE, check=True, text=True).stdout.strip()
    path = Path(ask("--print", "sysroot")) / "share" / "doc" / "rust" / "COPYRIGHT-library.html"
    if not path.exists():
        raise NoticeError(f"{path} is missing. It comes with Rust from rustup")
    words = Words()
    words.feed(read(path))
    text = re.sub(r"\n\s*\n+", "\n\n", "\n".join(line.strip() for line in "".join(words.out).split("\n"))).strip() + "\n"
    if "Out-of-tree dependencies" not in text or "Permission is hereby granted" not in text:
        raise NoticeError(f"{path} isn't what it was")
    version = ask("--version").split()[1]
    return Part(f"Rust standard library {version}", "MIT OR Apache-2.0, and others inside", "the prep page", [("COPYRIGHT-library.html, without its layout", text)])


# --- the program ----------------------------------------------------------------------------------------------------

RXDK, PICOLIBC, LLVM = "RXDK-SDK", "picolibc", "LLVM"
LIBRARIES = {
    "libc.lib": (PICOLIBC, RXDK),
    "libcompat.lib": (PICOLIBC, RXDK),
    "libcppnothrow.lib": (LLVM, RXDK),
    "libxapi.lib": (RXDK,),
    "libd3d8.lib": (RXDK,),
    "libxgraphics.lib": (RXDK,),
    "libdsound.lib": (RXDK,),
    "libkernel.lib": (RXDK,),
    "libclang_rt.builtins-i386.a": (LLVM,),
}


def linked_libraries(pieces, members):
    """The libraries that something in the finished program is from. `members`: {object file: library}."""
    found = set()
    for piece in pieces:
        if piece.size and not piece.file.startswith("CMakeFiles/"):
            library = members.get(piece.file)
            if not library and not piece.file.startswith("<"):  # what the linker itself makes
                raise NoticeError(f"{piece.file} is in the program, and nobody knows where it is from")
            found.add(library)
    return sorted(found - {None})


def library_parts(libraries, sdk, llvm_text, texts=TEXTS):
    unknown = [name for name in libraries if name not in LIBRARIES]
    if unknown:
        raise NoticeError(f"linked into the program, but without a license notice: {', '.join(unknown)}. Add it to LIBRARIES in tools/notices.py")
    # The headers of LLVM's C++ library are compiled into our own files.
    wanted = {LLVM} | {part for name in libraries for part in LIBRARIES[name]}
    of = lambda part: ", ".join(name for name in libraries if part in LIBRARIES[name])
    parts = []
    if RXDK in wanted:
        version = read(sdk / "VERSION").strip()
        parts.append(Part(f"{RXDK} {version}", "GPL-3.0-or-later", of(RXDK), [("LICENSE.md, its first part. The rest is LICENSE.txt", rxdk_notice(read(sdk / "LICENSE.md")))]))
    if PICOLIBC in wanted:
        version = re.search(r'__PICOLIBC_VERSION__ "([^"]+)"', read(sdk / "include" / "picolibc.h"))[1]
        path = texts / f"picolibc-{version}.txt"
        if not path.exists():
            raise NoticeError(f"the SDK has picolibc {version} now: put its COPYING.picolibc into {path}")
        parts.append(Part(f"{PICOLIBC} {version}", "BSD and similar, by file", of(PICOLIBC), [("COPYING.picolibc", read(path))]))
    parts.append(Part(LLVM, "Apache-2.0 WITH LLVM-exception", ", ".join(filter(None, ["headers of libc++", of(LLVM)])), [("LICENSE.TXT", llvm_text)]))
    return parts


def rxdk_notice(text):
    notice, gpl, _ = text.partition("GNU GENERAL PUBLIC LICENSE\n")
    if not gpl or "Copyright" not in notice:
        raise NoticeError("the SDK's LICENSE.md isn't what it was")
    return notice.strip() + "\n"


# --- what NOTICE names ----------------------------------------------------------------------------------------------

# Where the text for a project is, if it isn't the GPL in LICENSE.txt or a part from above.
PROJECTS = {
    "Prime-X": None,
    "Petari": REPO / "third_party" / "petari" / "LICENSE",
    "RXDK": None,
    "PrometheOS": None,
    "OpenCrossing-Xbox": TEXTS / "opencrossing.txt",
    "Nebula Engine": None,  # its notice is in NOTICE itself
}


def project_parts(notice, projects=None):
    projects = PROJECTS if projects is None else projects
    listed = notice.partition("each under its own terms:")[2].partition("The Nebula Engine asks")[0]
    parts, known = [], set()
    for name, license in re.findall(r"^  ([A-Z][\w -]+?)(?: \([^)]*\))?, ([A-Z][\w.-]+)(?= \(|:)", listed, re.M):
        if name not in projects:
            raise NoticeError(f"NOTICE names {name}, and tools/notices.py doesn't know where its license is")
        known.add(name)
        path = projects[name]
        if path is None and not license.startswith("GPL-3.0"):
            raise NoticeError(f"NOTICE says {name} is under {license}, so its text has to be in PROJECTS in tools/notices.py")
        if path:
            parts.append(Part(name, license, "the program", [("LICENSE", read(path))]))
    if known != set(projects):
        raise NoticeError(f"NOTICE doesn't name {', '.join(sorted(set(projects) - known))} any more, or in another way")
    return parts


# --- all of it ------------------------------------------------------------------------------------------------------

def read(path):
    return Path(path).read_text(encoding="utf-8").replace("\r\n", "\n")


RULE = "=" * 100


def write(parts):
    """One text. The same license text of several parts is there once."""
    same = {}
    for part in parts:
        for file, text in part.texts:
            row = same.setdefault(" ".join(text.split()), (text, []))
            row[1].append(f"{part.name}: {file}")
    lines = ["What is in Galaxy-Box and was made by others", "",
             "Galaxy-Box itself is under the GNU General Public License, version 3 only: LICENSE.txt. NOTICE.txt names the projects it includes or adapts",
             "work from. Here are their license texts, and those of the libraries in the program and in the prep page.", ""]
    for part in parts:
        lines += [f"* {part.name}", f"    license: {part.license}", f"    in: {part.where}"]
    for text, names in same.values():
        lines += ["", RULE, *names, RULE, "", text.rstrip()]
    return "\n".join(lines) + "\n"


def missing(text, names):
    """The names that the finished text has no entry or no license for."""
    head, _, rest = text.partition("\n" + RULE + "\n")
    listed = {line[2:] for line in head.splitlines() if line.startswith("* ")}
    blocks = ("\n" + RULE + "\n" + rest).split("\n" + RULE + "\n")  # "", names, text, names, text...
    with_text = {line.rsplit(": ", 1)[0] for names_, body in zip(blocks[1::2], blocks[2::2]) if len(body.strip()) > 200 for line in names_.splitlines()}
    return [name for name in names if name not in listed or name not in with_text]


def collect(build, sdk, llvm_text, cargo="cargo", rustc="rustc"):
    """[Part] for a finished build: `build` is binary.Build from tools/checks."""
    crates = [crate_part(p) for p in linked_crates(cargo_metadata(cargo))]
    libraries = linked_libraries(build.pieces, build.libraries.members)
    return [*project_parts(read(REPO / "NOTICE")), *library_parts(libraries, sdk, llvm_text), rust_part(rustc), *crates]
