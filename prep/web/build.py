#!/usr/bin/env python3
"""Builds the prep page: one HTML file with everything inside, which makes no network requests. Or the same page for the website.

    python3 prep/web/build.py                 build-prep/Galaxy-Box Prep.html
    python3 prep/web/build.py --out x.html    somewhere else
    python3 prep/web/build.py --cargo PATH    a cargo that isn't on the PATH
    python3 prep/web/build.py --own FOLDER    with Galaxy-Box itself inside: all files of that folder, which holds default.xbe. The page
                                              then makes a folder that is ready for the Xbox. Players get only such a page
    python3 prep/web/build.py --own FOLDER --site FOLDER
                                              a website: index.html, light, and those files beside it, which it loads when somebody needs
                                              them. To try it: python3 -m http.server --bind 127.0.0.1 --directory FOLDER

Needs Rust with the wasm32-unknown-unknown target. On one kind of computer, the same sources, Cargo.lock and Rust version always give the
same bytes, wherever the repo and cargo's folders are: no dates, no paths, no compression that depends on a library's version. (The
website's files are compressed, so zlib's version shows in those. The page has the hashes of what is in them.)
"""

import argparse
import base64
import gzip
import hashlib
import json
import os
import re
import subprocess
import sys
from pathlib import Path

WEB = Path(__file__).resolve().parent
PREP = WEB.parent
ROOT = PREP.parent
OUT = ROOT / "build-prep" / "Galaxy-Box Prep.html"
TARGET = "wasm32-unknown-unknown"

# In order: later files use what earlier ones define.
WORKER = ["discard.js", "worker/core.js", "worker/worker.js"]
SCRIPT = ["discard.js", "save/own.js", "save/zip.js", "save/save.js", "save/folder.js", "save/place.js", "save/kept.js", "pick.js", "job.js", "page.js"]

# Anything not listed is forbidden, and nothing listed reaches the network. Workers get the same policy from the page. Only on the website it
# may load the files beside it.
CSP = ("default-src 'none'; script-src '{script}' 'wasm-unsafe-eval'; worker-src blob:; style-src '{style}'; img-src data:; "
       "{more}base-uri 'none'; form-action 'none'")


def text(path):
    # Text mode reads every kind of line ending as "\n", as the browser does before it hashes a script.
    with open(path, encoding="utf-8") as f:
        return f.read()


def encoded(path):
    return base64.b64encode(Path(path).read_bytes()).decode("ascii")


def script(files):
    body = "".join(f"// {name}\n{text(WEB / 'src' / name)}\n" for name in files)
    if re.search(r"</script|<!--", body, re.I):
        sys.exit("build.py: a script holds text that would end it early in HTML")
    return f'"use strict";\n(() => {{\n{body}}})();\n'


def csp_hash(content):
    return "sha256-" + base64.b64encode(hashlib.sha256(content.encode("utf-8")).digest()).decode("ascii")


def build_wasm(cargo):
    env = dict(os.environ)
    home = Path(env.get("CARGO_HOME") or Path.home() / ".cargo").resolve()
    # Paths end up in panic messages. The last match wins, so the repo comes after a home folder that may hold it.
    maps = [(home, "/cargo"), (PREP, "/prep")]
    flags = [f"--remap-path-prefix={path}={name}" for path, name in maps] + ["-Cstrip=symbols", "-Ccodegen-units=1"]
    # Replaces flags from the user's own settings too, which would change the bytes.
    env.pop("RUSTFLAGS", None)
    env["CARGO_ENCODED_RUSTFLAGS"] = "\x1f".join(flags)
    for name in [n for n in env if n.startswith("CARGO_PROFILE_")]:
        del env[name]
    folder = PREP / "target" / "page"
    subprocess.run([cargo, "build", "--quiet", "--locked", "--release", "-p", "gxprep-web", "--lib", "--target", TARGET,
                    "--target-dir", str(folder)], cwd=PREP, env=env, check=True)
    return folder / TARGET / "release" / "gxprep_web.wasm"


def own_files(folder):
    """Galaxy-Box itself: names and contents, default.xbe first."""
    if not folder:
        return []
    paths = sorted((p for p in folder.rglob("*") if p.is_file()), key=lambda p: (p.name != "default.xbe", p.relative_to(folder).as_posix()))
    names = [p.relative_to(folder).as_posix() for p in paths]
    if names[:1] != ["default.xbe"]:
        sys.exit(f"build.py: there is no default.xbe in {folder}")
    for name in names:
        if not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_. -]*(/[A-Za-z0-9_-][A-Za-z0-9_. -]*)*", name):
            sys.exit(f"build.py: {name} isn't a name for a file of Galaxy-Box")
    return [(name, path.read_bytes()) for name, path in zip(names, paths)]


def build(cargo, own=None, site=False):
    """The page, and with `site` what lies beside it: contents by name."""
    version = re.search(r'^version = "([^"]+)"', text(PREP / "Cargo.toml"), re.M)[1]
    files, beside, inside, listed = own_files(own), {}, "", None
    if site:
        listed = []
        for name, content in files:
            digest = hashlib.sha256(content).hexdigest()
            # Named by what is in it: a new page never meets an old file that a browser has kept
            listed.append({"name": name, "at": f"files/{digest[:16]}.gz", "sha256": digest})
            beside[listed[-1]["at"]] = gzip.compress(content, 9, mtime=0)
    else:
        inside = "".join(f'<script type="text/plain" data-own="{name}">{base64.b64encode(content).decode("ascii")}</script>\n' for name, content in files)
    style, main = text(WEB / "page.css"), script(SCRIPT)
    parts = {
        "csp": CSP.format(script=csp_hash(main), style=csp_hash(style), more="connect-src 'self'; " if site else ""),
        "version": version,
        "icon": encoded(ROOT / "assets" / "save_image.png"),
        "logo": encoded(ROOT / "assets" / "logo.png"),
        "style": style,
        "own": inside,
        "beside": json.dumps(listed),
        "wasm": encoded(build_wasm(cargo)),
        "worker": script(WORKER),
        "script": main,
    }
    # In one pass, so that nothing inside a part is taken for a place to fill.
    return re.sub(r"\{\{(\w+)\}\}", lambda m: parts[m[1]], text(WEB / "page.html")).encode("utf-8"), beside


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", type=Path, default=OUT)
    parser.add_argument("--cargo", default="cargo")
    parser.add_argument("--own", type=Path, metavar="FOLDER")
    parser.add_argument("--site", type=Path, metavar="FOLDER")
    args = parser.parse_args()
    if args.site and not args.own:
        parser.error("--site needs --own")
    try:
        page, beside = build(args.cargo, args.own, args.site is not None)
    except (OSError, subprocess.CalledProcessError) as e:
        sys.exit(f"build.py: {e}\nbuild.py: this needs Rust 1.96.0 with the target {TARGET}; see .github/workflows/ci.yml")
    out = args.site / "index.html" if args.site else args.out
    for path, content in [(out, page)] + [(out.parent / name, content) for name, content in beside.items()]:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)
        print(f"{path}: {len(content):,} bytes, SHA-256 {hashlib.sha256(content).hexdigest()}")


if __name__ == "__main__":
    main()
