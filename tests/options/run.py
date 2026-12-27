#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Tests the settings file (U02) and the options screen (U03), for this computer.

    python3 tests/options/run.py            about a minute; needs clang++ (or CXX=...)
    python3 tests/options/run.py --quick    fewer power cuts
    python3 tests/options/run.py --pack FOLDER    for whoever has a pack: only whether the game's font has every letter of ours, and whether the
                                            options' words have room in it, in each language. It prints nothing from the disc but widths

settings   src/port/settings.cpp on the made-up FATX drive of tests/nand/: every value there and back, files damaged at every
           byte and cut at every length, and the power going at every step of a save
menu       src/port/options/ driven by scripted pads through every row and value, and what it draws: inside the TV-safe
           borders of 640x480. Once with today's rows and once with all of them
stages     the list of stages of developer builds, src/port/stage_list*.cpp, with a made-up game behind it
All with address and undefined-behaviour checks.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
OPTIONS = ["menu", "hold", "draw", "words", "apply"]
FLAGS = ["-std=c++17", "-O2", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
         "-DGXB_SETTINGS_TEST=1", '-DGXB_TITLE_ID_TEXT="47580001"', f"-I{ROOT / 'include'}", f"-I{ROOT / 'src'}",
         f"-I{ROOT / 'tests' / 'nand'}"]
ENVIRONMENT = {**os.environ, "ASAN_OPTIONS": "symbolize=0:detect_leaks=0", "UBSAN_OPTIONS": "symbolize=0"}


def run(command):
    result = subprocess.run([str(part) for part in command], capture_output=True, encoding="utf-8", errors="replace",
                            env=ENVIRONMENT, timeout=900)
    if result.returncode:
        sys.exit(f"{Path(str(command[0])).name} failed:\n{(result.stdout + result.stderr)[-6000:]}")
    return result.stdout


def menu(cxx, folder, name="menu", extra=()):
    sources = [HERE / "test_menu.cpp", ROOT / "src" / "port" / "settings.cpp", ROOT / "src" / "port" / "language.cpp",
               *(ROOT / "src" / "port" / "options" / f"{n}.cpp" for n in OPTIONS)]
    run([cxx, *FLAGS, *extra, *sources, "-o", folder / name])
    return folder / name


# As in src/port/options/skin.cpp, in units of a layout: how wide a letter is set, and the room
EDGE, GAP, TITLE, ROW, SMALL = 222, 14, 22, 19, 15
HINT, START, HINT_GAPS, HINT_ROOM = 25.5, 37.5, 14, 472
NARROWEST = 0.85  # what is too wide is drawn narrower. Below this it looks squeezed


def check_font(cxx, folder, pack):
    """Our words in the game's own font. Returns how many are wrong."""
    sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools" / "owner")]
    import prompts
    import words
    files = words.Pack(pack)
    font = prompts.Font(files.read(*files.files[words.FONT][1:]), files.read(*files.files[words.FONT + "/pixels"][1:]))

    def wide(text, letters):
        return words.width(text.replace("\xa0", " "), font) * letters / font.width

    wrong = 0
    ours = "".join((ROOT / "src" / path).read_text(encoding="utf-8")
                   for path in ("port/words/english.h", "port/words/french.h", "port/words/spanish.h", "port/options/words.cpp", "sdk/nand/text.cpp"))
    ours = re.sub(r"\\u([0-9A-F]{4})", lambda m: chr(int(m[1], 16)), re.sub(r"//.*", "", ours))
    missing = sorted({c for c in ours if ord(c) > 0x7E and c != "\xa0" and ord(c) not in font.glyphs})
    print(f"letters that the font doesn't have: {' '.join(missing) or 'none'}")
    wrong += len(missing)
    said = [line.split("\t") for line in run([menu(cxx, folder), "words"]).splitlines()]
    for language, name in enumerate(("English", "French", "Spanish")):
        most, hint = {}, 0.0
        its = [line[1:] for line in said if line[0] == str(language)]
        title = next(wide(text[0], TITLE) for place, *text in its if place == "title")
        pages = sum(wide(text[0], SMALL) for place, *text in its if place == "page")
        parts = [("page names", pages, 2 * (EDGE + 8) - title - 4 * GAP, "")]
        for place, *text in its:
            if place == "row":
                parts.append(("row", wide(text[0], ROW), 2 * EDGE - GAP - wide(text[1], ROW), " ".join(text)))
            elif place == "help":
                lines, line = [], ""
                for word in text[0].split(" "):
                    if line and wide(line + " " + word, SMALL) > 2 * EDGE:
                        lines, line = [*lines, line], word
                    else:
                        line += (" " if line else "") + word
                if len(lines) > 1:
                    wrong += 1
                    print(f"{name}: {len(lines) + 1} lines of help, there is room for 2: {text[0]}")
            elif place in ("line", "keys"):
                parts.append((place, wide(text[0], SMALL), 2 * EDGE, text[0]))
            elif place in ("hold", "to_skip"):
                hint += wide(text[0], HINT)
        parts.append(("skip hint", hint + START + HINT_GAPS, HINT_ROOM, ""))
        for place, width, room, text in parts:
            most[place] = max(most.get(place, 0), width / room)
            if room <= 0 or width * NARROWEST > room:
                wrong += 1
                print(f"{name}: {place} is {width:.0f} wide, the room is {room:.0f}: {text}")
        english = next(wide(line[2], TITLE) for line in said if line[:2] == ["0", "title"])
        print(f"{name}: of its room the widest uses " + ", ".join(f"{place} {100 * part:.0f}%" for place, part in most.items())
              + f"; the button's words are {100 * title / english:.0f}% of the English ones")
    return wrong


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--quick", action="store_true")
    parser.add_argument("--screens", type=Path, help="a folder for pictures of the screen (PPM) from each build of the menu, in each language")
    parser.add_argument("--pack", type=Path, help="a folder with a real pack: only looks whether our words fit in the game's font")
    args = parser.parse_args()
    cxx = os.environ.get("CXX") or shutil.which("clang++") or sys.exit("clang++ is missing: set CXX")
    with tempfile.TemporaryDirectory() as temporary:
        folder = Path(temporary)
        if args.pack:
            return 1 if check_font(cxx, folder, args.pack) else 0
        settings = ROOT / "src" / "port" / "settings.cpp"
        run([cxx, *FLAGS, HERE / "test_settings.cpp", settings, ROOT / "tests" / "nand" / "fatx.cpp", "-o", folder / "settings"])
        print(run([folder / "settings", *(["quick"] if args.quick else [])]), end="")
        shaders = [ROOT / "src" / "port" / "shaders.cpp", ROOT / "src" / "sdk" / "gx" / "shader_list.cpp"]
        run([cxx, *FLAGS, HERE / "test_shaders.cpp", *shaders, ROOT / "tests" / "nand" / "fatx.cpp", "-o", folder / "shaders"])
        print(run([folder / "shaders", *(["quick"] if args.quick else [])]), end="")
        stages = [ROOT / "src" / "port" / f"{name}.cpp" for name in ("stage_list", "stage_list_draw")]
        run([cxx, *FLAGS, "-DGXB_DEVELOPER=1", "-DGXB_HOST=1", HERE / "test_stages.cpp", *stages, "-o", folder / "stages"])
        print(run([folder / "stages"]), end="")
        for name, extra in (("menu", []), ("menu_all", ["-DGXB_OPTIONS_ALL_ROWS"])):
            program = menu(cxx, folder, name, extra)
            picture = [args.screens.resolve() / name] if args.screens else []
            if args.screens:
                args.screens.mkdir(parents=True, exist_ok=True)
            print(run([program, *picture]), end="")


if __name__ == "__main__":
    sys.exit(main())
