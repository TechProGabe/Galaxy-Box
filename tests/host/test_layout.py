#!/usr/bin/env python3
"""Proves that the host build gives every struct the same shape as the Xbox build. Compiles only, so it runs anywhere.

    python3 tests/host/test_layout.py           a probe file, and the types in every 20th of the game's files
    python3 tests/host/test_layout.py --all     the types in all of them, a minute or two

Needs tools/setup.py, and tools/petari.py sync for the game's types.
"""
import argparse
import concurrent.futures
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import build_host  # noqa: E402
import parse_petari  # noqa: E402
import setup  # noqa: E402

PROBE = ROOT / "tests" / "host" / "probe.cpp"
# What the Xbox build does, so that both can't be wrong together. The three flags of build_host.HOST_FLAGS that change
# layouts each change at least one of these.
KNOWN = {
    "size_pointer": 4, "size_long": 4, "size_wchar": 2, "size_long_double": 8, "size_LongLong": 16, "offset_LongLong_b": 8,
    "size_Double": 24, "offset_LongDouble_b": 8, "offset_Wide_c": 4, "size_Nested": 48, "size_Array": 40, "size_Enum": 12,
    "size_Bits": 12, "size_Packed": 17, "size_Aligned": 32, "offset_VirtualChild_d": 24, "signed_char": 1, "signed_wchar": 0,
    "enum_is_unsigned": 1, "enum_compares_as_int": 1,
}


def clang():
    path = setup.tool_dir(setup.load_pins(), "llvm") / "bin" / ("clang++.exe" if os.name == "nt" else "clang++")
    if not path.exists():
        sys.exit("clang is missing. Run tools/setup.py first.")
    return path


def probe(flags):
    include = setup.tool_dir(setup.load_pins(), "llvm") / "lib" / "clang" / "24" / "include"
    result = subprocess.run([clang(), *flags, "-std=c++17", "-w", "-isystem", include, "-S", "-emit-llvm", "-o", "-", PROBE],
                            capture_output=True, text=True)
    if result.returncode:
        sys.exit(f"FAIL: the probe doesn't compile\n{result.stderr[-2000:]}")
    return {name: int(value) for name, value in re.findall(r"^@(\w+) = .*constant i32 (-?\d+)", result.stdout, re.M)}


def layouts(source, flags):
    """Every type the file completes, with size, alignment and offsets, as clang lays it out."""
    result = subprocess.run([clang(), "-x", "c" if source.endswith(".c") else "c++", *flags, "-fsyntax-only", "-Xclang",
                             "-fdump-record-layouts-complete", "-Xclang", "-fdump-record-layouts-simple", parse_petari.PETARI / source],
                            capture_output=True, encoding="utf-8", errors="replace")
    # Windows passes `this` in a register and says so in the names of member function types.
    return result.returncode == 0, result.stdout.replace(" __attribute__((thiscall))", "")


def compare(source):
    c_file = source.endswith(".c")
    xbox_ok, xbox = layouts(source, parse_petari.flags_for(c_file))
    host_ok, host = layouts(source, build_host.petari_flags(c_file))
    names = set(re.findall(r"^Type: (.*)$", xbox, re.M))
    if xbox == host and xbox_ok == host_ok:
        return names, None, xbox_ok
    for ours, theirs in zip(host.split("*** Dumping AST Record Layout"), xbox.split("*** Dumping AST Record Layout")):
        if ours != theirs:
            return names, f"{source}: Xbox:{theirs.rstrip()}\n host:{ours.rstrip()}", xbox_ok
    return names, f"{source}: one target has more types, or fails to parse", xbox_ok


def main():
    parser = argparse.ArgumentParser(description="Compare struct layouts of the Xbox and host builds.")
    parser.add_argument("--all", action="store_true", help="the types in all of the game's files")
    args = parser.parse_args()
    failed = False

    xbox_flags = parse_petari.abi_flags()
    host_flags = build_host.host_flags(xbox_flags, False)
    xbox, host = probe(xbox_flags), probe(host_flags)
    wrong = [f"{name}: Xbox {xbox.get(name)}, host {host.get(name)}" for name in sorted(xbox.keys() | host.keys()) if xbox.get(name) != host.get(name)]
    wrong += [f"{name}: {xbox.get(name)}, expected {value}" for name, value in KNOWN.items() if xbox.get(name) != value]
    print(f"{'FAIL' if wrong else 'ok  '}  probe: {len(xbox)} sizes, alignments and offsets")
    print("".join(f"      {line}\n" for line in wrong), end="")
    failed |= bool(wrong) or not xbox

    # Without its flag each of these must show up, or the probe proves nothing.
    for flag in ("-malign-double", "-fshort-wchar", "-mms-bitfields"):
        changed = sum(xbox.get(name) != value for name, value in probe([f for f in host_flags if f != flag]).items())
        print(f"{'ok  ' if changed else 'FAIL'}  without {flag}: {changed} differ")
        failed |= not changed

    if not (parse_petari.PETARI / "configure.py").exists():
        print("NOT RUN  the game's types: run tools/petari.py sync first")
        return 1
    sources = [path for _, path in parse_petari.wanted_sources()][:: 1 if args.all else 20]
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 4) as pool:
        results = list(pool.map(compare, sources))
    problems = [problem for _, problem, _ in results if problem]
    types = set().union(*(names for names, _, _ in results))
    unparsed = sum(not parsed for _, _, parsed in results)
    print(f"{'FAIL' if problems else 'ok  '}  the game: {len(types)} types in {len(sources)} files"
          + (f"; {unparsed} of them don't parse for either target, compared up to the error" if unparsed else ""))
    for problem in problems[:3]:
        print(problem[:1500])
    failed |= bool(problems) or not types
    print("FAILED" if failed else "PASSED")
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
