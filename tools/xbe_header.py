#!/usr/bin/env python3
"""The last step of every XBE: takes out of its header what RXDK's imagebld puts in and we don't want. Python 3.10+, no packages.

    python3 tools/xbe_header.py IN OUT      what the build runs right after imagebld (cmake/xbe.cmake). IN is deleted
    python3 tools/xbe_header.py --show      our picture, in the terminal

  - the full path of the EXE, which can have a user name in it: "default.exe" instead
  - the time of the build, twice: the time of the commit instead, so the same sources give the same bytes. A build with uncommitted
    changes gets the time of the commit it began from: the "+" in the build's name says that it is another program. Without git: 0
  - a signature over the header, which can't be made again after a change: zeros, as nxdk writes them for every program
  - a picture of another company's name: ours instead, the word GALAXY-BOX in the loading screen's letters

The sections aren't touched. A header that isn't laid out as imagebld did it until now stops the build, and nothing is written.
"""
import argparse
import os
import re
import struct
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
FONT = REPO / "src" / "port" / "splash_simple.cpp"
WIDE, HIGH = 100, 17
EXE_NAME = b"default.exe\0"

# Places in the header: docs/toolchain.md
SIGNATURE = slice(4, 0x104)
BASE, HEADER_SIZE, FIXED_SIZE, MADE_AT, CERTIFICATE, SECTION_COUNT, SECTIONS = 0x104, 0x108, 0x110, 0x114, 0x118, 0x11C, 0x120
PATH, FILE, WIDE_FILE, LIBRARY_COUNT, LIBRARIES, KERNEL_LIBRARY, XAPI_LIBRARY, PICTURE, PICTURE_SIZE = (
    0x14C, 0x150, 0x154, 0x160, 0x164, 0x168, 0x16C, 0x170, 0x174)


class HeaderError(Exception):
    """One or two plain sentences."""


# --- the picture ----------------------------------------------------------------------------------------------------

def letters(source=None):
    """{letter: 7 rows of 5 bits} from the loading screen's own table"""
    text = FONT.read_text(encoding="utf-8") if source is None else source
    rows = re.search(r"kFont\[95\]\[8\] = \{\n(.*?)\n\};", text, re.S)
    found = re.findall(r"^\s*\{((?:0x[0-9A-F]{2}(?:, )?){8})\}", rows[1], re.M) if rows else []
    if len(found) != 95:
        raise HeaderError(f"the letters in {FONT.name} aren't written as they were. Look at letters() in tools/xbe_header.py")
    return {chr(0x20 + i): [int(row, 16) for row in line.split(", ")][:7] for i, line in enumerate(found)}


def pixels(word="GALAXY-BOX"):
    """WIDE x HIGH values from 0 to 15, row by row. A letter is 8 wide, its columns 2, 1, 2, 1 and 2, and 14 high."""
    font, out = letters(), [0] * (WIDE * HIGH)
    left, top = (WIDE - 10 * len(word) + 2) // 2, (HIGH - 14) // 2
    for number, letter in enumerate(word):
        for row, bits in enumerate(font[letter]):
            for x, column in enumerate((0, 0, 1, 2, 2, 3, 4, 4)):
                if bits >> (4 - column) & 1:
                    at = (top + 2 * row) * WIDE + left + 10 * number + x
                    out[at] = out[at + WIDE] = 15
    return out


def encode(values):
    """Runs of one gray. Up to 7 pixels in one byte: 1, 3 bits of length, 4 of gray. Up to 1,023 in two, the low one first: 2, 10 bits, 4 bits."""
    out, at = bytearray(), 0
    while at < len(values):
        end = at
        while end < len(values) and end - at < 1023 and values[end] == values[at]:
            end += 1
        length = end - at
        out += bytes([1 | length << 1 | values[at] << 4]) if length < 8 else struct.pack("<H", 2 | length << 2 | values[at] << 12)
        at = end
    return bytes(out)


def decode(data):
    """The pixels again, or None if it isn't such a picture."""
    out, at = [], 0
    while at < len(data):
        if data[at] & 1:
            out += [data[at] >> 4] * (data[at] >> 1 & 7)
            at += 1
        elif data[at] & 2 and at + 1 < len(data):
            value = data[at] | data[at + 1] << 8
            out += [value >> 12] * (value >> 2 & 1023)
            at += 2
        else:
            return None
    return out if len(out) == WIDE * HIGH else None


def picture():
    return encode(pixels())


# --- the header -----------------------------------------------------------------------------------------------------

def word(data, at):
    return struct.unpack_from("<I", data, at)[0]


def layout(xbe):
    """(path, picture, picture's size, the header's size, where the first section begins), all as places in the file.

    Only for the one layout we know: everything else in the header, then the EXE's path, then the picture, then zeros up to the first
    section. Raises HeaderError for any other, because moving things in it would break it."""
    def stop(what):
        raise HeaderError(f"the XBE's header isn't laid out as RXDK's imagebld did it until now: {what}. Nothing was changed. "
                          "Look at layout() in tools/xbe_header.py")

    if xbe[:4] != b"XBEH" or len(xbe) < 0x1000:
        stop("it isn't an XBE")
    base, size, count = word(xbe, BASE), word(xbe, HEADER_SIZE), word(xbe, SECTION_COUNT)
    if word(xbe, FIXED_SIZE) != 0x178:
        stop(f"the fixed part has {word(xbe, FIXED_SIZE)} bytes, not 376")
    path, picture_at, picture_size, table = word(xbe, PATH) - base, word(xbe, PICTURE) - base, word(xbe, PICTURE_SIZE), word(xbe, SECTIONS) - base
    if not (0x178 <= table < len(xbe) and 1 <= count <= 64 and table + 56 * count <= size <= len(xbe)):
        stop("the list of sections is somewhere else")
    if not (0x178 <= path < size and 0x178 <= picture_at < size):
        stop("the EXE's path or the picture is somewhere else")
    entries = [struct.unpack_from("<9I", xbe, table + 56 * i) for i in range(count)]  # flags, address, size, place, size, name, uses, 2 more counters
    first = min((entry[3] for entry in entries if entry[4]), default=0)

    # Everything that has an address and must not be moved
    certificate, wide = word(xbe, CERTIFICATE) - base, word(xbe, WIDE_FILE) - base
    fixed = {"the certificate": (certificate, word(xbe, certificate) if 0x178 <= certificate < size else 0),
             "the list of sections": (table, 56 * count), "the list of libraries": (word(xbe, LIBRARIES) - base, 16 * word(xbe, LIBRARY_COUNT)),
             "the EXE's name in wide letters": (wide, 2 * len(EXE_NAME))}
    for name, at in (("the kernel library", KERNEL_LIBRARY), ("the XAPI library", XAPI_LIBRARY)):
        if word(xbe, at):
            fixed[name] = word(xbe, at) - base, 16
    for number, entry in enumerate(entries):
        fixed[f"the name of section {number}"] = entry[5] - base, 1
        fixed[f"a counter of section {number}"] = entry[7] - base, 2
        fixed[f"another counter of section {number}"] = entry[8] - base, 2
    for name, (at, length) in fixed.items():
        if not (0x178 <= at and at + length <= path):
            stop(f"{name} isn't in front of the EXE's path")

    end = xbe.find(b"\0", path)
    if not (path < end < picture_at <= end + 4 and xbe[path:end + 1].endswith(EXE_NAME) and word(xbe, FILE) - base == end + 1 - len(EXE_NAME)):
        stop("behind the EXE's path there is something other than the picture")
    if not picture_at + picture_size <= size <= picture_at + picture_size + 3 or decode(xbe[picture_at:picture_at + picture_size]) is None:
        stop(f"the picture isn't one of {WIDE} x {HIGH} pixels at the end")
    if size > first or any(xbe[picture_at + picture_size:first]):
        stop("there is something behind the picture")
    return path, picture_at, picture_size, size, first


def plain(xbe, made_at):
    """The XBE as it goes to a console. Doing it twice changes nothing more."""
    path, _, _, _, first = layout(xbe)
    base, certificate, ours = word(xbe, BASE), word(xbe, CERTIFICATE) - word(xbe, BASE), picture()
    picture_at = (path + len(EXE_NAME) + 3) & ~3
    size = (picture_at + len(ours) + 3) & ~3
    if size > first:
        raise HeaderError("our picture doesn't fit into the XBE's header")
    out = bytearray(xbe)
    out[path:first] = bytes(first - path)
    out[path:path + len(EXE_NAME)] = EXE_NAME
    out[picture_at:picture_at + len(ours)] = ours
    out[SIGNATURE] = bytes(SIGNATURE.stop - SIGNATURE.start)
    for at, value in ((HEADER_SIZE, size), (MADE_AT, made_at), (certificate + 4, made_at), (FILE, base + path), (PICTURE, base + picture_at),
                      (PICTURE_SIZE, len(ours))):
        struct.pack_into("<I", out, at, value)
    out = bytes(out)
    wrong = faults(out, made_at)
    if wrong or len(out) != len(xbe) or out[first:] != xbe[first:]:
        raise HeaderError(f"the new header isn't right: {'; '.join(wrong) or 'a section changed'}. Nothing was changed")
    return out


def faults(xbe, made_at=None):
    """What is in the header and must not be in anything that leaves this computer. For tools/checks and tools/package.py."""
    try:
        path, picture_at, picture_size, _, _ = layout(xbe)
    except HeaderError as error:
        return [str(error)]
    found = []
    if xbe[path:path + len(EXE_NAME)] != EXE_NAME:
        found.append("the full path of the EXE is in the header")
    if any(xbe[SIGNATURE]):
        found.append("imagebld's signature is in the header")
    if xbe[picture_at:picture_at + picture_size] != picture():
        found.append("the picture in the header isn't ours")
    times = {word(xbe, MADE_AT), word(xbe, word(xbe, CERTIFICATE) - word(xbe, BASE) + 4)}
    if len(times) != 1 or (made_at is not None and times != {made_at}):
        found.append("the time in the header isn't the commit's")
    return found


# --- the command ----------------------------------------------------------------------------------------------------

def commit_time(repo=REPO):
    """Of the commit that is checked out, or 0 without git. rev-list, because no setting of git's changes what it prints."""
    try:
        done = subprocess.run(["git", "-C", str(repo), "rev-list", "--timestamp", "--max-count=1", "HEAD"], stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL, text=True)
    except OSError:
        return 0
    return int(done.stdout.split()[0]) if done.returncode == 0 else 0


def rewrite(source, target, made_at):
    """`target` is there and right, or isn't there. `source` has somebody's path in it, so it never stays."""
    try:
        target.unlink(missing_ok=True)
        data = plain(source.read_bytes(), made_at)
        half = target.with_name(target.name + ".new")
        half.write_bytes(data)
        os.replace(half, target)
    finally:
        source.unlink(missing_ok=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("files", nargs="*", type=Path, metavar="IN OUT")
    parser.add_argument("--show", action="store_true")
    args = parser.parse_args(argv)
    if args.show:
        values = pixels()
        print("\n".join("".join("#" if v else "." for v in values[y * WIDE:(y + 1) * WIDE]) for y in range(HIGH)))
        print(f"{len(picture())} bytes")
    elif len(args.files) == 2 and args.files[0] != args.files[1]:
        rewrite(*args.files, commit_time())
    else:
        parser.error("say IN and OUT, two different files, or --show")


if __name__ == "__main__":
    try:
        main()
    except (HeaderError, OSError) as error:
        sys.exit(f"xbe_header.py: {error}")
