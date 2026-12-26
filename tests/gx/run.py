#!/usr/bin/env python3
"""Checks the GX state layer (src/sdk/gx).

  run.py                     everything below
  run.py --sanitize          the C++ tests with the address and undefined-behavior sanitizers
  run.py --only NAME         one step: calls, console, petari, tests, census. May be repeated
  run.py --test NAME         only this C++ test (see kTests in test_gx.cpp). May be repeated
  run.py --seed N --count N  other random sequences, or more of them
  run.py --need-petari       fail, instead of skipping, where the game's source is missing

calls     every GX and GD function the game, JSystem and nw4r call is in calls.def and defined here
console   the folder compiles as the console build does: i686, no exceptions, no RTTI
petari    the folder compiles against Petari's own headers, so every signature is the one the game calls
tests     the C++ tests, with this computer's compiler
census    the census the layer writes is what tests/tev/run.py --states reads

CXX picks the compiler. SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
GX = os.path.join(ROOT, "src", "sdk", "gx")
PETARI = os.path.join(ROOT, "third_party", "petari")
STEPS = ["calls", "console", "petari", "tests", "census"]
CALL = re.compile(r'^CALL\((\w+), (\w+), "((?:[^"\\]|\\.)*)"\)$', re.M)
NAME = re.compile(r"\b_{0,2}G[XD][A-Z0-9]\w*\b")


def read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def code_only(text):
    """Without comments and strings."""
    return re.sub(r'/\*.*?\*/|//[^\n]*|"(?:[^"\\\n]|\\.)*"', " ", text, flags=re.S)


def headers(*parts):
    return sorted(glob.glob(os.path.join(PETARI, *parts, "**", "*.h*"), recursive=True))


def game_calls():
    """The SDK functions whose names appear in what the game is built from."""
    sdk = os.path.join("libs", "RVL_SDK", "include", "revolution")
    declared, inline = set(), ""
    for path in headers(sdk, "gx") + headers(sdk, "gd") + [os.path.join(PETARI, sdk, n) for n in ("gx.h", "gd.h")]:
        text = code_only(read(path))
        # GXPosition3f32 and its like, made by macros from their parts
        declared |= {"".join(m) for m in re.findall(r"^__GXCDEF\((\w+), (\d), (\w+)\)", text, re.M)}
        declared |= set(re.findall(r"^__GXCDEFX\((\w+),", text, re.M))
        inline += text
        for m in re.finditer(r"^[ \t]*(?:extern )?[A-Za-z_][\w \*]*?[ \*](_{0,2}G[XD]\w+)\s*(?:\([^;{]*?\)|\[\])?\s*;", text, re.M | re.S):
            if m.group(0).split()[0] not in ("typedef", "return"):
                declared.add(m.group(1))
    listed = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "parse_petari.py"), "--print-sources"],
                            capture_output=True, text=True, check=True).stdout.split()
    files = [os.path.join(PETARI, p) for p in listed]
    files += headers("include") + headers("libs", "JSystem", "include") + headers("libs", "nw4r", "include")
    # a file that doesn't build yet counts too: only the text is looked at
    used, raw = set(), set()
    for path in files:
        text = code_only(read(path))
        used |= set(NAME.findall(text))
        if re.search(r"\bGX_WRITE_\w+\(|\bgxfifo\b|\bGXWGFifo\b", text):
            raw.add(os.path.basename(path))
    # inline functions of the SDK's headers that the game may use, GDWrite and so on
    for m in re.finditer(r"inline[^;{]*\{(.*?)\n\}", inline, re.S):
        used |= set(NAME.findall(m.group(1)))
    # The SDK's own macro for FIFO writes. One line of the game uses it: a clock setting (BP 0x58), which means nothing
    # here. Written to a variable it is lost, so anything else must not go that way.
    if raw - {"MainLoopFramework.cpp"} and "gxfifo.u8" in read(os.path.join(PETARI, sdk, "gx", "GXRegs.h")):
        sys.exit("these write to the FIFO register, which isn't there: " + ", ".join(sorted(raw)))
    return used & declared, len(files)


def step_calls(args):
    listed = {}
    for name, kind, text in CALL.findall(read(os.path.join(GX, "calls.def"))):
        if name in listed:
            return "calls.def lists %s twice" % name
        listed[name] = (kind, text)
    source = {os.path.basename(p): code_only(read(p)) for p in glob.glob(os.path.join(GX, "*.cpp"))}
    whole = "\n".join(source.values())
    raw = "\n".join(read(p) for p in glob.glob(os.path.join(GX, "*.cpp")))
    header = code_only(read(os.path.join(GX, "gx_calls.h")))
    problems = []
    for name, (kind, text) in listed.items():
        if kind not in ("DONE", "PART", "NONE", "STUB"):
            problems.append("%s: unknown kind %s" % (name, kind))
        if kind != "DONE" and not text:
            problems.append("%s: %s needs a reason" % (name, kind))
        if not re.search(r"^[^\n#]*\b%s\b(?:\([^;]*?\) \{| = |;)" % name, whole, re.M | re.S):
            problems.append("%s: in calls.def, not defined" % name)
        if kind == "STUB" and 'stub("%s"' % name not in raw:
            problems.append("%s: a stub that doesn't say so" % name)
    for name in set(NAME.findall(header)):
        if re.search(r"\b%s\(" % name, header) and name not in listed:
            problems.append("%s: defined, not in calls.def" % name)
    if problems:
        return "\n".join(sorted(problems))
    kinds = " ".join("%s %d" % (k, sum(v[0] == k for v in listed.values())) for k in ("DONE", "PART", "NONE", "STUB"))
    if not os.path.isdir(PETARI):
        print("  %d functions (%s)" % (len(listed), kinds))
        return no_petari(args, "the game's calls were not compared")
    used, files = game_calls()
    missing = sorted(used - set(listed))
    if len(used) < 160:
        return "only %d calls found in %d files: the scan is broken" % (len(used), files)
    if missing:
        return "the game calls these, and calls.def doesn't have them:\n" + "\n".join(missing)
    print("  the game calls %d functions in %d files; calls.def has %d (%s)" % (len(used), files, len(listed), kinds))
    return None


def no_petari(args, what):
    if args.need_petari:
        return "third_party/petari is missing (tools/petari.py sync)"
    print("  SKIPPED: no third_party/petari, so " + what)
    return None


def pinned_clang():
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    found = sorted(glob.glob(os.path.join(os.path.expanduser("~"), ".cache", "galaxy-box", "tools", "llvm-*", "bin", "clang++*")))
    return found[-1] if found else None


def compile_all(clang, flags, tmp):
    jobs = []
    for path in sorted(glob.glob(os.path.join(GX, "*.cpp"))):
        out = os.path.join(tmp, os.path.basename(path) + ".obj")
        jobs.append((path, subprocess.Popen([clang, *flags, "-c", path, "-o", out], stdout=subprocess.PIPE,
                                            stderr=subprocess.STDOUT, text=True)))
    text = ""
    for path, job in jobs:
        out = job.communicate()[0]
        if job.returncode:
            text += "%s\n%s\n" % (os.path.basename(path), out[:2000])
    return text or None


SHIM = """#pragma once
extern "C" {
void* memcpy(void*, const void*, __SIZE_TYPE__);
void* memset(void*, int, __SIZE_TYPE__);
void* memmove(void*, const void*, __SIZE_TYPE__);
int memcmp(const void*, const void*, __SIZE_TYPE__);
}
"""


def step_console(args):
    clang = pinned_clang() or shutil.which("clang++")
    if not clang:
        print("  SKIPPED: no clang")
        return None
    with tempfile.TemporaryDirectory() as tmp:
        with open(os.path.join(tmp, "string.h"), "w") as f:
            f.write(SHIM)
        return compile_all(clang, ["-target", "i686-pc-windows-gnu", "-march=pentium3", "-ffreestanding", "-std=c++17", "-O2", "-Wall",
                                   "-Wextra", "-Werror", "-fno-exceptions", "-fno-rtti", "-I" + tmp, "-I" + os.path.join(ROOT, "include"),
                                   "-I" + os.path.join(ROOT, "src")], tmp)


def step_petari(args):
    clang = pinned_clang()
    if not os.path.isdir(PETARI) or not clang:
        return no_petari(args, "signatures were not compared")
    flags = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "parse_petari.py"), "--print-flags"],
                           capture_output=True, text=True, check=True).stdout.splitlines()
    if len(flags) == 1:
        flags = flags[0].split()
    with tempfile.TemporaryDirectory() as tmp:
        with open(os.path.join(tmp, "string.h"), "w") as f:
            f.write(SHIM)
        # the compiler's own size_t stands in for MSL's, which it takes for another type here
        return compile_all(clang, [*flags, "-I" + tmp, "-I" + os.path.join(ROOT, "src"), "-DGXB_GX_PETARI",
                                   "-D__INTERNAL_SIZE_T_H__"], tmp)


def build_tests(cxx, args, tmp):
    flags = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-ffp-contract=off", "-I" + os.path.join(ROOT, "include"),
             "-I" + os.path.join(ROOT, "src"), "-I" + HERE]
    if args.sanitize:
        flags += ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    small = ["-fno-exceptions", "-fno-rtti"]
    # the console build is clang's; what other compilers think of our enums doesn't matter
    clang = "clang" in subprocess.run([cxx, "--version"], capture_output=True, text=True).stdout
    strict = ["-Werror"] if clang else ["-w"]
    # tev.cpp compares nodes byte by byte, unused bits of its bit fields included, so what it finds equal depends on
    # what was on the stack. Clearing locals makes its answers repeatable; the tests compare two of them.
    probe = os.path.join(tmp, "probe.cpp")
    with open(probe, "w") as f:
        f.write("int main() { return 0; }\n")
    clear = ["-ftrivial-auto-var-init=zero"]
    if subprocess.run([cxx, *clear, "-c", probe, "-o", probe + ".o"], capture_output=True).returncode:
        print("  (this compiler can't clear locals: a mismatch in combiner words may be tev.cpp's)")
        clear = []
    units = [(p, small + strict) for p in sorted(glob.glob(os.path.join(GX, "*.cpp")))]
    units += [(p, small + strict) for p in sorted(glob.glob(os.path.join(ROOT, "src", "gx", "vp", "*.cpp")))]
    units += [(os.path.join(ROOT, "src", "gx", "tev", "tev.cpp"), small + strict + clear), (os.path.join(HERE, "test_gx.cpp"), strict)]
    jobs, objects = [], []
    for path, extra in units:
        objects.append(os.path.join(tmp, os.path.basename(path) + ".o"))
        jobs.append(subprocess.Popen([cxx, *flags, *extra, "-c", path, "-o", objects[-1]]))
    if any([j.wait() for j in jobs]):
        return None
    exe = os.path.join(tmp, "test_gx.exe")
    link = ["-fsanitize=address,undefined"] if args.sanitize else []
    return exe if subprocess.run([cxx, *link, *objects, "-o", exe]).returncode == 0 else None


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--sanitize", action="store_true")
    p.add_argument("--only", action="append", choices=STEPS)
    p.add_argument("--test", action="append", default=[])
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--count", type=int, default=1)
    p.add_argument("--need-petari", action="store_true")
    args = p.parse_args()
    steps = args.only or STEPS
    failed = []

    def report(name, problem):
        if problem:
            print(problem)
            failed.append(name)
        print("%-8s %s" % (name, "FAILED" if problem else "ok"), flush=True)

    for name, run in (("calls", step_calls), ("console", step_console), ("petari", step_petari)):
        if name in steps:
            report(name, run(args))
    if "tests" in steps or "census" in steps:
        cxx = os.environ.get("CXX") or next((c for c in ("clang++", "g++", "c++") if shutil.which(c)), None)
        if not cxx:
            print("no C++ compiler found; set CXX")
            return 2
        with tempfile.TemporaryDirectory() as tmp:
            exe = build_tests(cxx, args, tmp)
            if not exe:
                report("tests", "the tests don't build")
                return 1
            common = ["--seed", str(args.seed), "--count", str(args.count)]
            if "tests" in steps:
                r = subprocess.run([exe, *common, *args.test])
                report("tests", "exit code %d" % r.returncode if r.returncode else None)
            if "census" in steps:
                states = os.path.join(tmp, "states.txt")
                r = subprocess.run([exe, *common, "census"], env=dict(os.environ, GX_CENSUS=states), capture_output=True, text=True)
                problem = r.stdout if r.returncode else None
                if not problem:
                    lines = len(read(states).splitlines())
                    r = subprocess.run([sys.executable, os.path.join(ROOT, "tests", "tev", "run.py"), "--states", states, "--list"],
                                       capture_output=True, text=True)
                    named = r.stdout.count("CensusTest")
                    if r.returncode or named < lines:
                        problem = "tests/tev/run.py: exit code %d, %d of %d states\n%s" % (r.returncode, named, lines, r.stdout[-1500:])
                    else:
                        print("  %d states read back" % lines)
                report("census", problem)
    print("FAILED: " + ", ".join(failed) if failed else "all ok")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
