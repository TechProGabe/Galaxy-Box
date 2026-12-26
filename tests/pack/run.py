#!/usr/bin/env python3
"""Tests the pack reader and the boot check (card S05) without a console.

    python3 tests/pack/run.py                 needs clang++ (or CXX=...) and Rust's cargo, for the made-up packs
    python3 tests/pack/run.py --need-host     a host build that can't run is an error

The packs are those of `gxfixture` (tiny and stage), one that `gxprep pack` splits by itself, and small ones made here. The reader is
src/hw/pack.cpp's (gxb/pack_core.h), with a made-up disk that can be slow, unreadable in places, and without the CPU's cache.

1. Every file read back is what this script finds with its own parser, and what the manifest says; found by path if it isn't in an archive.
2. Files one after another take few disk reads. Reads from four threads at once, with cancels, on a slow and flaky disk, all arrive.
3. Every damage ends in the right message: flipped bits, cut, missing, swapped, foreign and unreadable parts, forged fields.
4. The start of the program with every kind of pack and button. Memory for a pack as big as the real one, and the full check's speed.
Everything runs with address and undefined-behavior checks, 2 with thread checks as well.
5. The same packs through the host program, built by tools/build_host.py, where 32-bit x86 Linux programs can run.
"""
import hashlib
import os
import platform
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
RUNNER = shlex.split(os.environ.get("GXB_HOST_RUNNER", ""))
CAN_RUN = bool(RUNNER) or (platform.system() == "Linux" and platform.machine().lower() in ("x86_64", "amd64", "i686"))


def run(command, code=0, **options):
    result = subprocess.run([str(part) for part in command], capture_output=True, encoding="utf-8", errors="replace", timeout=900, **options)
    if result.returncode != code:
        sys.exit(f"{' '.join(str(part) for part in command)[:300]}\nended with {result.returncode}, not {code}:\n"
                 f"{result.stdout[-6000:]}{result.stderr[-6000:]}")
    return result.stdout


def parts_of(folder):
    names = ["GALAXY.GXP"] + [f"GALAXY.{i:03}" for i in range(1, 1000)]
    return [folder / name for name in names if (folder / name).exists()]


def parse(folder):
    """{path: (sector, bytes, kind, flags)} and the data. Written from docs/prep-tool.md, apart from the reader."""
    raw = [part.read_bytes() for part in parts_of(folder)]
    version, _, count, part_sectors, data_sectors, table_size, names_size = struct.unpack_from("<7I", raw[0], 8)
    assert version == 2 and count == len(raw), folder
    stream = b"".join(part[4096:] for part in raw)
    table = stream[data_sectors * 2048:][:table_size]
    names_at = data_sectors * 2048 + (table_size + 2047) // 2048 * 2048
    names = stream[names_at:names_at + names_size].split(b"\0")[:-1]
    assert hashlib.sha1(table).digest() == raw[0][0x24:0x38], folder
    files = {}
    for i in range(struct.unpack_from("<I", table, 4)[0]):
        _, sector, stored, loaded, kind, flags, packed = struct.unpack_from("<QIIIHBB", table, 64 + 24 * i)
        assert stored == loaded and packed == 0
        files[names[i].decode()] = (sector, stream[sector * 2048:sector * 2048 + stored], kind, flags)
    return files


def write_list(folder, out):
    files = parse(folder)
    out.write_text("".join(f"{path}\t{sector} {len(data)} {kind} {flags} {hashlib.sha1(data).hexdigest()}\n"
                           for path, (sector, data, kind, flags) in files.items()), encoding="ascii", newline="\n")
    return files


def check_manifest(folder, files):
    rows = [line.split("\t") for line in (folder / "manifest.txt").read_text(encoding="utf-8").splitlines() if line and line[0] != "#"]
    assert {row[4]: int(row[2]) for row in rows} == {path: len(data) for path, (_, data, _, _) in files.items()}, folder


def build(temp, name, flags, define=()):
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    program = temp / name
    run([cxx, "-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-Werror", *flags, "-fno-sanitize-recover=all", "-pthread", *define,
         "-I", ROOT / "include", "-I", ROOT / "src", HERE / "test_pack.cpp", "-o", program])
    return program


def cargo(*arguments):
    return run(["cargo", "run", "--quiet", "--release", "--locked", *arguments], cwd=ROOT / "prep")


def on_host(temp, packs):
    if not CAN_RUN:
        return "32-bit x86 Linux programs don't run here"
    run([sys.executable, ROOT / "tools/build_host.py", "--asan"])
    program = ROOT / "build-host/asan/galaxybox-host"
    for name, folder in packs.items():
        root = temp / f"host-{name}"
        (root / "D").mkdir(parents=True)
        for part in parts_of(folder):
            shutil.copy(part, root / "D")
        files = {path: data for path, (_, data, _, flags) in parse(folder).items() if not flags & 2}
        some = sorted(files)[::max(1, len(files) // 40)]
        text = run([*RUNNER, program, "--root", root, "--pack", *(word for path in some for word in ("--pack-file", path))])
        for path in some:
            value = 2166136261
            for byte in files[path]:
                value = (value ^ byte) * 16777619 & 0xFFFFFFFF
            assert f"{path}: kind" in text and f"{len(files[path])} bytes, hash {value:08x}" in text, path
        first = root / "D/GALAXY.GXP"
        first.write_bytes(first.read_bytes()[:-1])
        assert "Code P03" in run([*RUNNER, program, "--root", root, "--pack"], code=1)
        print(f"  {name}: {len(some)} files right, a cut pack refused")
    return None


def main():
    skipped = []
    with tempfile.TemporaryDirectory(prefix="gxb-pack-") as folder:
        temp = Path(folder)
        print("building")
        program = build(temp, "test_pack", ["-fsanitize=address,undefined"])
        packs = {name: temp / name for name in ("tiny", "stage", "stage-parts", "made", "split")}
        for size in ("tiny", "stage"):
            cargo("-p", "gxfixture", "--", "--size", size, packs[size])
        for name in ("stage-parts", "made"):
            packs[name].mkdir()
        run([program, "cut", packs["stage"], packs["stage-parts"]])
        run([program, "make", packs["made"]])
        source = temp / "source"
        for i, size in enumerate((0, 1, 2048, 2049, 700_000, 1_048_576, 1_500_001, 3, 2_000_000)):
            path = source / f"Folder{i % 3}" / f"File {i}.bin"
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(hashlib.shake_128(str(i).encode()).digest(size))
        cargo("-p", "gxprep", "--", "pack", "--raw", "--part-mib", "1", source, packs["split"])
        for name, pack in packs.items():
            if name != "tiny":
                cargo("-p", "gxprep", "--", "verify", pack)  # so the parts made here are real ones

        print("1. every file")
        for name, pack in packs.items():
            print(f"  {name}: ", end="", flush=True)
            files = write_list(pack, temp / f"{name}.txt")
            if (pack / "manifest.txt").exists():
                check_manifest(pack, files)
            print(run([program, "list", pack, temp / f"{name}.txt"]).strip())
        print(run([program, "blind", packs["stage-parts"], temp / "stage-parts.txt"]), end="")

        print("2. many reads")
        print(run([program, "reads", packs["stage-parts"]]), end="")
        print("   with thread checks")
        print(run([build(temp, "threads", ["-fsanitize=thread"]), "reads", packs["stage-parts"]],
                  env={**os.environ, "TSAN_OPTIONS": "halt_on_error=1 symbolize=0"}), end="")  # a Mac's symbolizer can hang

        print("3. damage")
        for mode in ("flips", "shapes"):
            print(run([program, mode, packs["tiny"], packs["stage-parts"]]), end="")
        text = run([program, "fatal", packs["tiny"]], code=42)
        first = min(parse(packs["tiny"]).items(), key=lambda item: (item[1][0], len(item[1][1]) == 0))[0]
        assert text.startswith("FATAL disk error (P12)") and first in text, text
        print(f"  a file that can't be read ends the program: {text.strip()}")

        print("4. the start")
        print(run([program, "boot", packs["tiny"]]), end="")
        root = parts_of(packs["tiny"])[0].read_bytes()[0x24:0x38]
        accepted = "-DGXB_PACK_ROOTS={{" + ",".join(str(byte) for byte in root) + "}},"
        print(run([build(temp, "roots", ["-fsanitize=address,undefined"], [accepted]), "roots", packs["tiny"], packs["stage"]]), end="")

        print("5. the host program")
        why = on_host(temp, {name: packs[name] for name in ("tiny", "stage-parts")})
        if why:
            skipped.append(f"the host program: {why}")
    for line in skipped:
        print(f"NOT RUN {line}")
    if skipped and "--need-host" in sys.argv:
        sys.exit(1)
    print("pack: all checks passed" + (", some not run" if skipped else ""))


if __name__ == "__main__":
    main()
