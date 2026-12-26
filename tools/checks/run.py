#!/usr/bin/env python3
"""Run the checks that decide whether a commit may be merged. Python 3.10+, no packages.

    python3 tools/checks/run.py            everything
    python3 tools/checks/run.py source     tracked files only; needs no toolchain
    python3 tools/checks/run.py binary     build-xbox/ only; run tools/build.py first
    python3 tools/checks/run.py keys cpu   checks by name (--list shows them)

Exit code 0: passed. 1: something was found, or in CI a check could not run. 2: a list file is malformed.
"""
import argparse
import sys
from pathlib import Path

if sys.version_info < (3, 10):
    sys.exit("The checks need Python 3.10 or newer.")
sys.path.insert(0, str(Path(__file__).resolve().parent))

import binary
import common
import source

MOST = 20  # findings shown per check


def run_check(name, check, subject, allow, strict):
    """Print one check's result. True if it passed."""
    findings, problem = [], None
    try:
        for finding in check(subject()):
            findings.append(finding)
    except common.NotRun as reason:
        problem = str(reason)
    found = [f for f in findings if not allow.covers(f)]
    allowed = len(findings) - len(found)
    failed = bool(found) or (problem is not None and strict)
    state = "FAIL" if failed else "NOT RUN" if problem else "ok"
    print(f"{state:8}{name}" + (f" ({allowed} allowed by allow.txt)" if allowed else "") + (f": {problem}" if problem else ""))
    for finding in found[:MOST]:
        print(f"  {finding}")
    if len(found) > MOST:
        print(f"  ... and {len(found) - MOST} more")
    return not failed


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("checks", nargs="*", metavar="check", help="source, binary or names; default is all")
    parser.add_argument("--build", default=common.REPO / "build-xbox", type=Path, help="folder with the XBE, EXE and map")
    parser.add_argument("--list", action="store_true", help="list the checks")
    parser.add_argument("--libraries", action="store_true", help="search the SDK's libraries for cycle counters and newer instructions")
    args = parser.parse_args(argv)
    everything = {**source.CHECKS, **binary.CHECKS}
    if args.list:
        for name, check in everything.items():
            print(f"{name:10} {check.__doc__}")
        return 0
    if args.libraries:
        for library, found in binary.survey(binary.library_paths()):
            for (function, instruction), count in sorted(found.items()):
                print(f"{library} {function}: {count} x {instruction}")
        return 0

    names = []
    for name in args.checks or ["source", "binary"]:
        group = {"source": source.CHECKS, "binary": binary.CHECKS}.get(name, [name])
        names += [n for n in group if n not in names]
    unknown = [n for n in names if n not in everything]
    if unknown:
        parser.error(f"unknown check: {', '.join(unknown)}")

    # Asking for a check by name, or running in CI, means it has to run.
    strict = common.in_ci() or bool(args.checks)
    build = binary.Build(args.build)
    tracked = []

    def files():
        if not tracked:
            tracked.extend(common.tracked_files())
        return tracked

    try:
        allow = common.AllowList.load()
        passed = [run_check(n, everything[n], files if n in source.CHECKS else lambda: build, allow, strict) for n in names]
        if all(n in names for n in binary.CHECKS):
            try:
                print(binary.summary(build))
            except common.NotRun:
                pass
    except common.ListError as error:
        print(error, file=sys.stderr)
        return 2
    except ValueError as error:
        print(f"FAIL    a file in the build can't be read: {error}", file=sys.stderr)
        return 1
    return 0 if all(passed) else 1


if __name__ == "__main__":
    sys.stdout.reconfigure(errors="backslashreplace")  # Windows consoles can't print every file name
    sys.exit(main())
