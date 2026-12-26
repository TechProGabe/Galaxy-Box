#!/usr/bin/env python3
"""Download the pinned tools for this computer into the shared cache folder.

    python3 tools/setup.py                 everything needed to build (on Windows: py tools/setup.py)
    python3 tools/setup.py --mirror-only   never use an upstream URL (CI)
    python3 tools/setup.py --make-mirror   lead only: collect the files for our mirror release

Pins are in tools/pins.json. Every file is checked against its SHA-256, wherever it came from.
Exit codes: 0 done, 1 could not finish, 3 a file did not match its hash.
"""
import argparse
import hashlib
import json
import os
import platform
import shutil
import ssl
import stat
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.error
import urllib.request
import zipfile
from pathlib import Path, PurePosixPath

PINS = Path(__file__).resolve().with_name("pins.json")
API = "https://api.github.com"
HOSTS = ("windows-x64", "macos-arm64", "macos-x64", "linux-x64")
# ELF, Mach-O (thin and universal) and scripts. Upstream's LLVM zips carry no execute bits.
EXECUTABLE_MAGIC = (b"\x7fELF", b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"#!")


class SetupError(Exception):
    exit_code = 1


class HashMismatch(SetupError):
    exit_code = 3


def load_pins(path=PINS):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def host_name():
    system = {"Windows": "windows", "Darwin": "macos", "Linux": "linux"}.get(platform.system())
    machine = platform.machine().lower()
    arch = {"amd64": "x64", "x86_64": "x64", "arm64": "arm64", "aarch64": "arm64"}.get(machine)
    if system == "windows" and arch == "arm64":
        arch = "x64"  # Windows on ARM runs x64 programs
    host = f"{system}-{arch}"
    if host not in HOSTS:
        raise SetupError(f"no pinned tools for {platform.system()} {machine}; supported: {', '.join(HOSTS)}")
    return host


def cache_dir():
    if os.environ.get("GXB_CACHE"):
        return Path(os.environ["GXB_CACHE"]).expanduser().resolve()
    if os.name == "nt" and os.environ.get("LOCALAPPDATA"):
        return Path(os.environ["LOCALAPPDATA"]) / "galaxy-box"
    return Path.home() / ".cache" / "galaxy-box"


def tool_dir(pins, name, host=None):
    """Where a tool lives. The pin is in the name, so worktrees with different pins don't collide."""
    pin = pins["sdk"]["commit"] if name == "sdk" else pins["tools"][name]["assets"][host or host_name()]["sha256"]
    return cache_dir() / "tools" / f"{name}-{pin[:12]}"


def mirror_dir(pins):
    return cache_dir() / f"mirror-{pins['mirror']['tag']}"


# --- files -----------------------------------------------------------------------------------------

def remove_tree(path):
    def make_writable(function, name, _):
        os.chmod(name, stat.S_IWRITE)  # git marks its objects read-only, which stops Windows deleting them
        function(name)
    if Path(path).exists():
        shutil.rmtree(path, onerror=make_writable)


def publish(temp, final):
    """Move a finished file or folder into place. If another setup got there first, keep theirs."""
    for attempt in range(8):
        if final.exists():
            return
        try:
            os.rename(temp, final)
            return
        except OSError:
            if final.exists():
                return
            if attempt == 7:
                raise
            time.sleep(0.25 * 2 ** attempt)  # Windows virus scanners hold new files open for a moment


def temp_folder(prefix):
    parent = cache_dir() / "tmp"
    parent.mkdir(parents=True, exist_ok=True)
    return Path(tempfile.mkdtemp(prefix=prefix + "-", dir=parent))


def check_hash(path, asset, source):
    digest = hashlib.sha256()
    with open(path, "rb") as f:
        while block := f.read(1 << 20):
            digest.update(block)
    if digest.hexdigest() != asset["sha256"]:
        raise HashMismatch(f"HASH MISMATCH for {asset['file']} from {source}\n"
                           f"  expected {asset['sha256']}\n  got      {digest.hexdigest()}")


# --- downloads -------------------------------------------------------------------------------------

def tls_context():
    context = ssl.create_default_context()
    # Python from python.org has no certificates on a Mac until an extra step is run. Use the system's.
    if sys.platform == "darwin" and not context.get_ca_certs() and os.path.exists("/etc/ssl/cert.pem"):
        context.load_verify_locations("/etc/ssl/cert.pem")
    return context


def http_get(url, headers=None, token=None):
    request = urllib.request.Request(url, headers={"User-Agent": "gxb-setup", **(headers or {})})
    if token:
        # "Unredirected": GitHub redirects downloads to another host, which must not see the token.
        request.add_unredirected_header("Authorization", "Bearer " + token)
    return urllib.request.urlopen(request, timeout=60, context=tls_context())


def download(url, path, headers=None, token=None):
    for attempt in range(3):
        try:
            with http_get(url, headers, token) as response, open(path, "wb") as f:
                shutil.copyfileobj(response, f, 1 << 20)
                expected = response.headers.get("Content-Length")
            if expected and int(expected) != os.path.getsize(path):
                raise OSError("connection closed early")
            return
        except urllib.error.HTTPError as error:
            if error.code < 500 or attempt == 2:
                raise
        except OSError:
            if attempt == 2:
                raise
        time.sleep(2 * (attempt + 1))


def from_mirror_api(mirror, asset, path, token):
    with http_get(f"{API}/repos/{mirror['repo']}/releases/tags/{mirror['tag']}",
                  {"Accept": "application/vnd.github+json"}, token) as response:
        found = [a["id"] for a in json.load(response)["assets"] if a["name"] == asset["file"]]
    if not found:
        raise SetupError("not on the release")
    download(f"{API}/repos/{mirror['repo']}/releases/assets/{found[0]}", path,
             {"Accept": "application/octet-stream"}, token)


def from_mirror_gh(mirror, asset, path):
    result = subprocess.run(
        ["gh", "release", "download", mirror["tag"], "--repo", mirror["repo"], "--pattern", asset["file"],
         "--output", str(path), "--clobber"],
        env={**os.environ, "GH_PROMPT_DISABLED": "1"}, stdin=subprocess.DEVNULL, capture_output=True, text=True)
    if result.returncode:
        raise SetupError((result.stderr.strip().splitlines() or ["gh failed"])[-1])


def fetch(pins, asset, folder, mirror_only=False):
    """Get one pinned file into folder: our mirror first, then upstream. The hash is always checked."""
    path = folder / asset["file"]
    local = mirror_dir(pins) / asset["file"]
    if local.exists():
        check_hash(local, asset, str(local))
        return local
    mirror = pins["mirror"]
    where = f"{mirror['repo']} release {mirror['tag']}"
    token = os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN")
    sources = []
    if token:
        sources.append((where, lambda: from_mirror_api(mirror, asset, path, token)))
    elif shutil.which("gh"):
        sources.append((where + " (gh)", lambda: from_mirror_gh(mirror, asset, path)))
    if not mirror_only:
        sources.append((asset["upstream"], lambda: download(asset["upstream"], path)))
    if not sources:
        raise SetupError("the mirror needs GH_TOKEN, GITHUB_TOKEN or a signed-in gh")
    problems = []
    for source, get in sources:
        print(f"  {asset['file']} ({asset['size'] / 1e6:.1f} MB) from {source}", flush=True)
        try:
            get()
        except (OSError, SetupError) as error:  # URLError and HTTPError are OSErrors
            problems.append(f"{source}: {error}")
            print(f"    not available: {error}", flush=True)
            continue
        check_hash(path, asset, source)
        return path
    raise SetupError(f"could not download {asset['file']}\n  " + "\n  ".join(problems))


# --- unpacking -------------------------------------------------------------------------------------

def safe_parts(name):
    """Path pieces of an archive entry, or an error if it could land outside the target folder."""
    path = PurePosixPath(name.replace("\\", "/"))
    if path.is_absolute() or ".." in path.parts or ":" in name:
        raise SetupError(f"unsafe path in archive: {name!r}")
    return path.parts


def archive_entries(path):
    """Yield (name, is_file, is_dir, open) for each entry of a zip or tar."""
    if str(path).endswith(".zip"):
        with zipfile.ZipFile(path) as z:
            for info in z.infolist():
                link = stat.S_ISLNK(info.external_attr >> 16)
                yield info.filename, not link and not info.is_dir(), info.is_dir(), lambda i=info: z.open(i)
    else:
        with tarfile.open(path) as t:
            for member in t:
                yield member.name, member.isreg(), member.isdir(), lambda m=member: t.extractfile(m)


def extract(archive, target, root="", skip=()):
    """Unpack the part of an archive under root. Links are refused; no tool we pin needs one."""
    root = PurePosixPath(root).parts
    skip = [PurePosixPath(s).parts for s in skip]
    for name, is_file, is_dir, open_entry in archive_entries(archive):
        parts = safe_parts(name)
        if parts[:len(root)] != root or len(parts) == len(root):
            continue
        parts = parts[len(root):]
        if is_dir or any(parts[:len(s)] == s for s in skip):
            continue
        if not is_file:
            raise SetupError(f"link or special file in archive: {name!r}")
        out = target.joinpath(*parts)
        out.parent.mkdir(parents=True, exist_ok=True)
        with open_entry() as source, open(out, "wb") as f:
            head = source.read(4)
            f.write(head)
            shutil.copyfileobj(source, f, 1 << 20)
        if head.startswith(EXECUTABLE_MAGIC):
            out.chmod(0o755)
    if not any(target.iterdir()):
        raise SetupError(f"nothing under {'/'.join(root)!r} in {Path(archive).name}")


def install_tool(pins, name, host, mirror_only=False):
    final = tool_dir(pins, name, host)
    if final.exists():
        return final
    asset = pins["tools"][name]["assets"][host]
    temp = temp_folder(name)
    try:
        archive = fetch(pins, asset, temp, mirror_only)
        unpacked = temp / "unpacked"
        unpacked.mkdir()
        extract(archive, unpacked, asset["root"], asset.get("skip", ()))
        final.parent.mkdir(parents=True, exist_ok=True)
        publish(unpacked, final)
    finally:
        remove_tree(temp)
    return final


def install_sdk(pins):
    final = tool_dir(pins, "sdk")
    if final.exists():
        return final
    sdk = pins["sdk"]
    if not shutil.which("git"):
        raise SetupError("git is not installed")
    print(f"  RXDK-SDK {sdk['commit'][:12]} from {sdk['repo']}", flush=True)
    temp = temp_folder("sdk")
    checkout = temp / "sdk"
    # Git sets GIT_DIR and friends inside hooks; they would point these commands at the wrong repository.
    env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    env["GIT_TERMINAL_PROMPT"] = "0"

    def git(*args):
        result = subprocess.run(["git", "-c", "core.autocrlf=false", "-c", "core.longpaths=true", *args],
                                env=env, capture_output=True, text=True)
        if result.returncode:
            raise SetupError(f"git {args[0]} failed: {result.stderr.strip()[-500:]}")
        return result.stdout.strip()

    try:
        git("init", "-q", str(checkout))
        git("-C", str(checkout), "fetch", "-q", "--depth", "1", sdk["repo"], sdk["commit"])
        git("-C", str(checkout), "checkout", "-q", "--detach", sdk["commit"])
        if git("-C", str(checkout), "rev-parse", "HEAD") != sdk["commit"]:
            raise HashMismatch("RXDK-SDK is not at the pinned commit")
        remove_tree(checkout / ".git")
        final.parent.mkdir(parents=True, exist_ok=True)
        publish(checkout, final)
    finally:
        remove_tree(temp)
    return final


def music_path(pins):
    return cache_dir() / f"music-{pins['music']['sha256'][:12]}" / pins["music"]["file"]


def install_music(pins):
    """The loading screen's music. Only our mirror has it, and the game does without: None if it can't be had. A wrong file is an error."""
    final = music_path(pins)
    if final.exists():
        return final
    temp = temp_folder("music")
    try:
        try:
            path = fetch(pins, pins["music"], temp, mirror_only=True)
        except HashMismatch:
            raise
        except SetupError:
            return None
        final.parent.mkdir(parents=True, exist_ok=True)
        copy = temp / "copy"
        shutil.copyfile(path, copy)  # it may be the mirror's own
        publish(copy, final)
    finally:
        remove_tree(temp)
    return final


# --- mirror ----------------------------------------------------------------------------------------

def make_mirror(pins):
    """Collect every file of the mirror release, for all systems, plus licenses, sources and hashes."""
    folder = mirror_dir(pins)
    folder.mkdir(parents=True, exist_ok=True)
    assets = {a["file"]: a for tool in pins["tools"].values() for a in tool["assets"].values()}
    assets.update({a["file"]: a for a in pins["licenses"]})
    for asset in assets.values():
        temp = temp_folder("mirror")
        try:
            path = fetch(pins, asset, temp)
            if path.parent == temp:
                publish(path, folder / asset["file"])
        finally:
            remove_tree(temp)
    music = pins["music"]  # nobody else has it, so it is put there by hand
    if not (folder / music["file"]).exists():
        raise SetupError(f"put {music['file']} into {folder} first (tools/loading_music.py makes it)")
    check_hash(folder / music["file"], music, str(folder))
    assets[music["file"]] = music
    sources = "".join(f"{name} {tool['version']}\n  source: {tool['source']}\n" +
                      "".join(sorted({f"  {a['file']} from {a['upstream']}\n" for a in tool["assets"].values()}))
                      for name, tool in pins["tools"].items())
    (folder / "SOURCES.txt").write_bytes(("Unmodified copies of these upstream files.\n\n" + sources + f"{music['file']}\n  the loading screen's music: see NOTICE\n").encode())
    sums = "".join(f"{a['sha256']}  {a['file']}\n" for a in sorted(assets.values(), key=lambda a: a["file"]))
    (folder / "SHA256SUMS").write_bytes(sums.encode())
    expected = {*assets, "SOURCES.txt", "SHA256SUMS"}
    extra = sorted(p.name for p in folder.iterdir() if p.name not in expected)
    if extra:
        raise SetupError(f"unexpected files in {folder}: {', '.join(extra)}")
    print(f"{len(expected)} files ready in {folder}")


def main(argv=None):
    parser = argparse.ArgumentParser(description="Download the pinned tools for this computer.")
    parser.add_argument("--mirror-only", action="store_true", help="never use an upstream URL for a tool")
    parser.add_argument("--only", action="append", metavar="TOOL", help="just this tool; can be repeated")
    parser.add_argument("--pins", type=Path, default=PINS, help="use another pin file")
    parser.add_argument("--make-mirror", action="store_true", help="collect the files of the mirror release")
    args = parser.parse_args(argv)
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(errors="replace")
    try:
        if sys.version_info < (3, 10):
            raise SetupError(f"needs Python 3.10 or newer; this is {platform.python_version()}")
        pins = load_pins(args.pins)
        if args.make_mirror:
            make_mirror(pins)
            return 0
        host = host_name()
        names = args.only or [*pins["tools"], "sdk"]
        unknown = [n for n in names if n != "sdk" and n not in pins["tools"]]
        if unknown:
            raise SetupError(f"unknown tool: {', '.join(unknown)}")
        print(f"Tools for {host} in {cache_dir()}")
        for name in names:
            path = install_sdk(pins) if name == "sdk" else install_tool(pins, name, host, args.mirror_only)
            print(f"{name:7} {path}", flush=True)
        if not args.only:
            print(f"music   {install_music(pins) or 'not available: the loading screen will be silent'}", flush=True)
    except (SetupError, OSError, zipfile.BadZipFile, tarfile.TarError) as error:
        print(f"setup failed: {error}", file=sys.stderr)
        return getattr(error, "exit_code", 1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
