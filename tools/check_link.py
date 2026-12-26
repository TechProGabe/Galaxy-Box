#!/usr/bin/env python3
"""Checks on the linked game that only this repo's link can get wrong. The build runs it after every link.

    python3 tools/check_link.py <folder with default.exe and default.map>

1. strings    the game's Japanese strings are Shift-JIS, not UTF-8: it looks names up by those bytes
2. order      constructors that run before the game starts are in the order of the original program
3. range      the game's code lies in one piece between the marks, and nothing else does: src/hw/crash.cpp lets it divide by 0
4. overwrites Overwrite.cpp and OverwriteJAudio.cpp won over the JSystem functions they replace
5. sound      DirectSound's library uses our names for `new` and three kernel calls (cmake/xbe.cmake). With the game's `new` it can't start
"""
import re
import sys
from pathlib import Path

import parse_petari

sys.path.insert(0, str(Path(__file__).resolve().parent / "checks"))
import binary  # noqa: E402

GAME = "third_party/petari/"
# JSystem functions that the game has its own version of. {mangled name: file}. Both exist and both are declared weak.
OVERWRITTEN = {
    r"_Z\d+JPADraw(Line|StripeX?)P.*": "src/Game/System/Overwrite.cpp",
    r"_ZN(7JASBank6noteOnE|8JASTrack12channelStartE|10JASWaveArc4loadE|10JASWaveArc11setFileNameE|12JASInstParamC[12]E).*":
        "src/Game/AudioLib/OverwriteJAudio.cpp",
}
KANA = re.compile(rb"(?:\xe3[\x81-\x83][\x80-\xbf]){2,}")  # two in a row: three bytes alone can be code
NAME = "スターポインタガイダンス"  # a name the game gives an object


def source_of(piece):
    """src/... for a piece of the game, or None. ThinLTO puts 'default.exe.lto.' before the file's name."""
    _, found, path = piece.file.replace("\\", "/").partition(GAME)
    return re.sub(r"default\.exe\.lto\.|\.obj$", "", path) if found else None


def check_strings(exe):
    for match in KANA.finditer(exe):
        yield f"UTF-8 string at file offset 0x{match.start():x}: {match[0].decode()}. It should be Shift-JIS (tools/sjis.py)"
    if NAME.encode("cp932") not in exe:
        yield f"{NAME} is not in the program as Shift-JIS"


def check_order(pieces, wanted):
    """Problems, and the files that have constructors, in the order they are linked."""
    listed = [piece for piece in pieces if piece.section.startswith(".ctors") and piece.size]
    marks = [i for i, piece in enumerate(listed) if re.search(r"ctors_(first|last)\.cpp", piece.file)]
    if len(marks) != 2:
        return ["the marks around the game's constructors are missing (cmake/ctors.cpp)"], []
    problems = [f"{source_of(piece)} has a constructor outside the marks" for i, piece in enumerate(listed)
                if source_of(piece) and not marks[0] < i < marks[1]]
    inside = [source_of(piece) or piece.file for piece in listed[marks[0] + 1:marks[1]]]
    position = {path: i for i, path in enumerate(wanted)}
    problems += [f"{path} is between the game's constructors but isn't the game's" for path in inside if path not in position]
    known = [path for path in inside if path in position]
    problems += [f"constructors of {b} run after those of {a}; the original has them the other way round"
                 for a, b in zip(known, known[1:]) if position[a] > position[b]]
    return problems, list(dict.fromkeys(known))


def check_range(pieces):
    """The game's functions, without the parts that were compiled into others."""
    code = [piece for piece in pieces if re.match(r"\.text(\$|$)", piece.section) and piece.size]
    marks = [i for i, piece in enumerate(code) if re.search(r"gxb_game_ctors_(first|last)$", piece.section)]
    if len(marks) != 2 or not code[marks[0]].start < code[marks[1]].start:
        return ["the marks around the game's code are missing (cmake/ctors_first.cpp)"]
    first, last = code[marks[0]].start, code[marks[1]].start
    outside = [piece for piece in code if source_of(piece) and not first < piece.start < last]
    return [f"{piece.section} of {source_of(piece)} is outside the marks" for piece in outside] + \
        [f"{piece.section} of {piece.file} is between the marks but isn't the game's" for piece in code
         if first < piece.start < last and not source_of(piece) and piece.section != ".text$gxb_divide_test"]


def check_overwrites(pieces):
    for piece in pieces:
        for name, path in OVERWRITTEN.items():
            if piece.size and re.fullmatch(rf"\.text\${name}", piece.section) and source_of(piece) != path:
                yield f"{piece.section} comes from {source_of(piece) or piece.file}, not from {path}"


def check_sound(pieces):
    """The linker drops what nobody uses, so a name that is there is used. llvm-objcopy says nothing about a name that it didn't find."""
    there = {piece.section.partition("$")[2] for piece in pieces if piece.size}
    return [f"DirectSound doesn't use gxb_dsound_{name}: cmake/xbe.cmake renames something that its library no longer has"
            for name in ("new", "delete", "pool", "contiguous", "connect") if f"gxb_dsound_{name}" not in there]


def main(folder):
    pieces = binary.read_map((Path(folder) / "default.map").read_text("utf-8", "replace"))
    problems = list(check_strings((Path(folder) / "default.exe").read_bytes()))
    wrong_order, files = check_order(pieces, [path for _, path in parse_petari.wanted_sources()])
    problems += wrong_order + check_range(pieces) + list(check_overwrites(pieces)) + check_sound(pieces)
    if problems:
        print("\n".join(f"check_link: {problem}" for problem in problems[:20]))
        return 1
    print(f"check_link: strings are Shift-JIS, constructors of {len(files)} files are in the original order")
    return 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
