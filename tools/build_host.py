#!/usr/bin/env python3
"""Build the host version: our port layer as a 32-bit Linux program, with the Xbox build's data layout.

    python3 tools/build_host.py             build-host/release/galaxybox-host
    python3 tools/build_host.py --asan      build-host/asan/galaxybox-host, with address and undefined-behavior checks
    python3 tools/build_host.py --petari    instead: compile the game's files for this target, objects only
    python3 tools/build_host.py --make-mirror   lead only: collect the files for our mirror release of the Linux libraries

Builds on Linux and Mac; the program itself runs on x86 Linux only. Needs tools/setup.py and tools/petari.py sync
first. The first run downloads the Linux libraries pinned in src/host/sysroot.json. The program finds them by their
full path in the cache folder, so run it on the machine that built it. See "Host build" in docs/toolchain.md.
"""
import argparse
import hashlib
import io
import json
import os
import re
import subprocess
import sys
import tarfile
from pathlib import Path

import ledger
import parse_petari
import setup

REPO = Path(__file__).resolve().parent.parent
OUT = REPO / "build-host"
SYSROOT_PINS = REPO / "src" / "host" / "sysroot.json"
PROGRAM = "galaxybox-host"

TARGET = "--target=i686-linux-gnu"
# What i686-pc-windows-gnu does by itself and Linux doesn't. tests/host/test_layout.py compares the two.
HOST_FLAGS = [
    "-malign-double",   # long long and double start at multiples of 8 inside structs, not 4
    "-fshort-wchar",    # wchar_t is an unsigned 16-bit type
    "-mms-bitfields",   # bit-fields are packed by Microsoft's rules
    "-fno-pic",         # fixed addresses
    "-ffp-contract=off",  # a multiply and an add are never fused into one rounding. A Pentium III can't; this says so
]
HOST_CXX_FLAGS = [
    "-fno-sized-deallocation",  # delete calls operator delete(void*), the one the game replaces
]

# 32-bit wide-character functions of the Linux library. One of these in the program means 16-bit text goes to a function
# that reads 32-bit characters: add a 16-bit version to src/host/wide.cpp.
WIDE = re.compile(r"^(wcs\w+|wmem\w+|v?f?s?wprintf|v?f?s?wscanf|mbs?r?n?towcs?|wcs?r?n?tombs?|btowc|wctob|f?[gp]etwc|f[gp]etws)$")


# --- flags -----------------------------------------------------------------------------------------

def host_flags(flags, c_file):
    """The Xbox build's flags, changed for this target and nothing else."""
    changed = [TARGET if flag.startswith("--target=") else flag for flag in flags]
    if TARGET not in changed:
        sys.exit("cmake/abi_flags.txt has no --target flag")
    return changed + HOST_FLAGS + ([] if c_file else HOST_CXX_FLAGS)


def petari_flags(c_file=False, warnings=("-w",), xbox_flags=parse_petari.flags_for):
    return host_flags(xbox_flags(c_file, warnings), c_file)


def sdk_flags(c_file=False):
    """For src/sdk/: the game's flags and headers, but with warnings, for our lines and not for Petari's."""
    petari = "-I" + parse_petari.PETARI.as_posix()
    return [part for flag in petari_flags(c_file, ("-Wall", "-Wextra"))
            for part in (["-isystem", flag[2:]] if flag.startswith(petari) else [flag])]


# --- Linux libraries -------------------------------------------------------------------------------

def sysroot_dir():
    return setup.cache_dir() / "tools" / f"hostroot-{hashlib.sha256(SYSROOT_PINS.read_bytes()).hexdigest()[:12]}"


def sysroot_pins():
    """(sysroot.json, pins for setup.fetch: the same repo as our other tools, but this file's own release)"""
    pins = json.loads(SYSROOT_PINS.read_text(encoding="utf-8"))
    return pins, {"mirror": {**setup.load_pins()["mirror"], "tag": pins["mirror_tag"]}}


def deb_files(path, part="data"):
    """Yield (name, data) for each ordinary file in a Debian package: an `ar` archive with a tar of files and one of facts."""
    data = path.read_bytes()
    if not data.startswith(b"!<arch>\n"):
        raise setup.SetupError(f"{path.name} is not a Debian package")
    at = 8
    while at < len(data):
        name, size = data[at:at + 16].decode("ascii").strip().rstrip("/"), int(data[at + 48:at + 58])
        if name.startswith(part + ".tar"):
            with tarfile.open(fileobj=io.BytesIO(data[at + 60:at + 60 + size])) as tar:
                for member in tar:
                    if member.isreg():
                        yield "/".join(setup.safe_parts(member.name)), tar.extractfile(member).read()
            return
        at += 60 + size + size % 2
    raise setup.SetupError(f"{path.name} has no {part} in it")


def install_sysroot(mirror_only=False):
    final = sysroot_dir()
    if final.exists():
        return final
    pins, mirror = sysroot_pins()
    temp = setup.temp_folder("hostroot")
    print(f"Linux libraries for {final}")
    try:
        root = temp / "root"
        for package in pins["packages"]:
            missing = set(package["take"])
            for name, data in deb_files(setup.fetch(mirror, package, temp, mirror_only)):
                for source, target in package["take"].items():
                    if name == source or source.endswith("/") and name.startswith(source):
                        # Two netfilter headers differ only in case, which a Mac can't store. Nobody needs them.
                        if "/netfilter" in name:
                            continue
                        out = root / (target + name[len(source):])
                        out.parent.mkdir(parents=True, exist_ok=True)
                        out.write_bytes(data)
                        if data.startswith(b"\x7fELF") and ".so" in out.name:
                            out.chmod(0o755)
                        missing.discard(source)
            if missing:
                raise setup.SetupError(f"{package['file']} has no {', '.join(sorted(missing))}")
        final.parent.mkdir(parents=True, exist_ok=True)
        setup.publish(root, final)
    finally:
        setup.remove_tree(temp)
    return final


def check_facts(path, package, source, version):
    """The package's own word on what it is and what it was built from must match what SOURCES.txt will say."""
    control = next(data for name, data in deb_files(path, "control") if name == "control").decode("utf-8")
    facts = dict(re.findall(r"^(Package|Source|Version): (.*)$", control, re.MULTILINE))
    if facts != {"Package": package, "Source": source, "Version": version}:
        raise setup.SetupError(f"{path.name} says it is {facts}, src/host/sysroot.json says {package}, {source}, {version}")


def make_mirror():
    """Collect every file of the mirror release in one folder: packages, copyright files, sources and hashes."""
    pins, mirror = sysroot_pins()
    folder = setup.mirror_dir(mirror)
    folder.mkdir(parents=True, exist_ok=True)
    text = ["Unmodified copies of these Debian 13 packages; only the file names differ, because GitHub changes + and ~.",
            "COPYRIGHT-*.txt is each package's own copyright file. SHA256SUMS covers everything here.", ""]
    sums = {}

    def keep(name, data):
        (folder / name).write_bytes(data)
        sums[name] = hashlib.sha256(data).hexdigest()

    temp = setup.temp_folder("mirror")
    try:
        for package in pins["packages"]:
            source = package["source"]
            version = pins["sources"][source]["version"]
            path = setup.fetch(mirror, package, temp)
            check_facts(path, package["name"], source, version)
            keep(package["file"], path.read_bytes())
            # libgcc's copyright file is in a package of its own, which we don't otherwise need.
            holder = package.get("copyright_from")
            doc_name, doc_path = package["name"], path
            if holder:
                doc_name, doc_path = holder["name"], setup.fetch(mirror, holder, temp)
                check_facts(doc_path, doc_name, source, version)
            found = [data for name, data in deb_files(doc_path) if name == f"usr/share/doc/{doc_name}/copyright"]
            if not found:
                raise setup.SetupError(f"{doc_path.name} has no copyright file")
            keep(f"COPYRIGHT-{package['name']}.txt", found[0])
            text += [f"{package['file']}", f"  package {package['name']} {version}, from {package['upstream']}",
                     f"  built from source package {source} {version}, below", ""]
    finally:
        setup.remove_tree(temp)
    for name, source in pins["sources"].items():
        text += [f"Source package {name} {source['version']}"]
        text += [f"  {source['folder']}{file}\n    SHA-256 {digest}" for file, digest in source["files"].items()] + [""]
    keep("SOURCES.txt", "\n".join(text).encode())
    (folder / "SHA256SUMS").write_bytes("".join(f"{sums[name]}  {name}\n" for name in sorted(sums)).encode())
    extra = sorted({path.name for path in folder.iterdir()} - {*sums, "SHA256SUMS"})
    if extra:
        raise setup.SetupError(f"unexpected files in {folder}: {', '.join(extra)}")
    print(f"{len(sums) + 1} files for release {pins['mirror_tag']} ready in {folder}")


# --- the program -----------------------------------------------------------------------------------

def write_if_changed(path, text):
    if not path.exists() or path.read_text(encoding="utf-8") != text:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")


def budget_table(lines):
    """port/ledger.toml for src/host/pools.cpp: the index of each line's parent, or -1."""
    ids = [line["id"] for line in lines]
    rows = [f'GXB_HOST_BUDGET("{line["id"]}", "{line["kind"]}", {line["budget_kib"]}u * 1024u, '
            f'{ids.index(line.parent) if line.parent else -1})' for line in lines]
    return "// Written by tools/build_host.py from port/ledger.toml.\n" + "\n".join(rows) + "\n"


def run(command):
    result = subprocess.run([str(c) for c in command], cwd=REPO)
    if result.returncode:
        sys.exit(f"build failed: {Path(command[0]).stem} returned {result.returncode}")


def imports(tools, program):
    """Functions the program takes from the Linux libraries."""
    listing = subprocess.run([tools["llvm"] / "bin" / f"llvm-nm{tools['exe']}", "-D", "--undefined-only", "--format=just-symbols", program],
                             check=True, capture_output=True, text=True).stdout
    return {line.partition("@")[0] for line in listing.split()}


def find_tools():
    pins = setup.load_pins()
    tools = {name: setup.tool_dir(pins, name) for name in ("llvm", "cmake", "ninja")}
    missing = [name for name, path in tools.items() if not path.exists()]
    if missing:
        sys.exit(f"missing tools: {', '.join(missing)}. Run tools/setup.py first.")
    return {**tools, "exe": ".exe" if os.name == "nt" else ""}


def build(asan=False, clean=False, jobs=None, verbose=False, mirror_only=False):
    tools = find_tools()
    exe = tools["exe"]
    cmake = tools["cmake"] / "bin" / f"cmake{exe}"
    folder = OUT / ("asan" if asan else "release")
    program = folder / PROGRAM
    if not parse_petari.PETARI.is_dir():
        sys.exit("third_party/petari is missing. Run tools/petari.py sync first.")
    program.unlink(missing_ok=True)  # a failed build must not leave an old program that looks new
    sysroot = install_sysroot(mirror_only)
    if clean:
        setup.remove_tree(folder)

    def flags(c_file):
        return ";".join(host_flags(parse_petari.abi_flags(c_file), c_file))

    settings = {
        "GXB_HOST": "ON",
        "GXB_HOST_ASAN": "ON" if asan else "OFF",
        "GXB_HOST_FLAGS_C": flags(True),
        "GXB_HOST_FLAGS_CXX": flags(False),
        "GXB_HOST_SDK_FLAGS_C": ";".join(sdk_flags(True)),
        "GXB_HOST_SDK_FLAGS_CXX": ";".join(sdk_flags(False)),
        "GXB_PETARI": parse_petari.PETARI.as_posix(),
        "GXB_HOST_SYSROOT": sysroot.as_posix(),
        "GXB_LLVM": tools["llvm"].as_posix(),
        "CMAKE_BUILD_TYPE": "Release",
        "CMAKE_MAKE_PROGRAM": (tools["ninja"] / f"ninja{exe}").as_posix(),
        # In place of a toolchain file.
        "CMAKE_SYSTEM_NAME": "Linux",
        "CMAKE_SYSTEM_PROCESSOR": "i686",
        "CMAKE_TRY_COMPILE_TARGET_TYPE": "STATIC_LIBRARY",
        "CMAKE_C_COMPILER": (tools["llvm"] / "bin" / f"clang{exe}").as_posix(),
        "CMAKE_CXX_COMPILER": (tools["llvm"] / "bin" / f"clang++{exe}").as_posix(),
        "CMAKE_AR": (tools["llvm"] / "bin" / f"llvm-ar{exe}").as_posix(),
        "CMAKE_RANLIB": (tools["llvm"] / "bin" / f"llvm-ranlib{exe}").as_posix(),
        "CMAKE_C_COMPILER_TARGET": "i686-linux-gnu",
        "CMAKE_CXX_COMPILER_TARGET": "i686-linux-gnu",
    }
    stamp = folder / "tools.txt"
    wanted = "\n".join(f"{k}={v}" for k, v in settings.items())
    if folder.exists() and (not stamp.exists() or stamp.read_text(encoding="utf-8") != wanted):
        setup.remove_tree(folder)
    folder.mkdir(parents=True, exist_ok=True)
    stamp.write_text(wanted, encoding="utf-8")
    write_if_changed(folder / "generated" / "gxb_host_budgets.inc", budget_table(ledger.load(REPO / "port" / "ledger.toml")))
    run([cmake, "-S", REPO, "-B", folder, "-G", "Ninja", *(f"-D{k}={v}" for k, v in settings.items()),
         *([] if verbose else ["--log-level=NOTICE"])])
    run([cmake, "--build", folder, *(["--parallel", str(jobs)] if jobs else []), *(["--verbose"] if verbose else [])])

    # The sanitizers' own code wraps every library function, so only the normal build can be checked.
    wide = [] if asan else sorted(name for name in imports(tools, program) if WIDE.match(name))
    if wide:
        program.unlink()
        sys.exit(f"build failed: the program uses Linux's 32-bit {', '.join(wide)}. Add 16-bit versions to src/host/wide.cpp")
    print(f"{program}: {program.stat().st_size} bytes")
    return program


# --- the game's files ------------------------------------------------------------------------------

def compile_petari(paths, jobs, limit=20):
    """Objects only, through parse_petari.py with this target's flags. Nothing is linked or run."""
    parse_petari.flags_for = petari_flags
    parse_petari.OUT = OUT / "petari"
    chosen = parse_petari.select([path for _, path in parse_petari.wanted_sources()], paths)
    failed = parse_petari.failures(parse_petari.compile_all(chosen, True, jobs))
    new = {source: why for source, why in failed.items() if source not in parse_petari.REASONS}
    print(f"{len(chosen)} files, {len(chosen) - len(failed)} built for i686 Linux, {len(failed)} failed")
    for source in sorted(failed.keys() - new.keys()):
        print(f"  expected: {source}: {parse_petari.REASONS[source]}")
    parse_petari.print_groups(new, limit)
    return 1 if new else 0


def main(argv=None):
    parser = argparse.ArgumentParser(description="Build the 32-bit Linux version of the port layer.")
    parser.add_argument("--asan", action="store_true", help="with AddressSanitizer and UndefinedBehaviorSanitizer")
    parser.add_argument("--petari", nargs="*", metavar="PATH", help="compile the game's files instead: all, or these files or folders")
    parser.add_argument("--print-flags", action="store_true", help="the game's compiler flags for this target, one per line, for CMake")
    parser.add_argument("--c", action="store_true", help="with --print-flags: the flags for C files")
    parser.add_argument("--make-mirror", action="store_true", help="collect the files of the mirror release; uploads nothing")
    parser.add_argument("--mirror-only", action="store_true", help="never download from Debian's archive, only from our mirror")
    parser.add_argument("--clean", action="store_true", help="rebuild everything")
    parser.add_argument("-j", "--jobs", type=int, help="how many compilers at once")
    parser.add_argument("-v", "--verbose", action="store_true", help="show every command")
    args = parser.parse_args(argv)
    if args.print_flags:
        print("\n".join(petari_flags(args.c)))
    elif args.make_mirror:
        make_mirror()
    elif args.petari is not None:
        return compile_petari(args.petari, args.jobs or max(1, (os.cpu_count() or 4) - 2))
    else:
        build(args.asan, args.clean, args.jobs, args.verbose, args.mirror_only)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (setup.SetupError, ledger.LedgerError, OSError) as error:
        print(f"build_host: {error}", file=sys.stderr)
        sys.exit(getattr(error, "exit_code", 1))
