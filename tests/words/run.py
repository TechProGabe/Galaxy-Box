#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests src/port/words.cpp, our own lines in the game's messages (U08), with messages that are made up. Python 3.10+ and clang++.

  python3 tests/words/run.py
  python3 tests/words/run.py --pack FOLDER --out FOLDER [--said]     for whoever has a pack: what the lines do to the real messages

The second writes ours.txt there: for each message that changes, its shape and the width of its lines before and after, as in tools/owner/words.py.
"TOO WIDE" is a line of ours that is longer than any the game has in that message, and also longer than 455, which its talks reach.
--said adds the words themselves. That file is partly FROM YOUR DISC: for looking and telling, never for the repository.
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
LANGUAGES = {"english": 0, "french": 1, "spanish": 2}
PICTURE, WIDE = 34, 455


def check_lines():
    """What is wrong with our lines as they are written: a message that a language leaves out, and marks that don't follow the language's rules."""
    names, wrong = {}, []
    for language in LANGUAGES:
        source = (ROOT / "src/port/words" / f"{language}.h").read_text(encoding="utf-8")
        names[language] = set(re.findall(r'^    \{"(\w+)", ', source, re.M))
        code = re.sub(r"//.*", "", source)
        code = re.sub(r'"\s*[A-Z][A-Z_0-9]*\s*"', "", code)  # a picture in the middle of a line
        for words in re.findall(r'"((?:[^"\\]|\\.)*)"', code):
            words = re.sub(r"\{[^}]*\}", "", words.replace("\\n", "\n"))
            words = re.sub(r"\\u([0-9A-F]{4})", lambda m: chr(int(m[1], 16)), words)
            if language == "french" and re.search(r"[^\s][!?:;]", words):
                wrong.append(f"french: no space before a mark: {words!r}")
            if language == "spanish" and (words.count("!"), words.count("?")) != (words.count("\u00a1"), words.count("\u00bf")):
                wrong.append(f"spanish: a mark that isn't opened or closed: {words!r}")
            if any(ord(c) > 0xFF for c in words):
                wrong.append(f"{language}: a letter beyond U+00FF: {words!r}")
    for language, there in names.items():
        wrong += [f"{language}: nothing for {name}" for name in sorted(names["english"] ^ there)]
    return wrong


def build(folder):
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        sys.exit("clang++ is needed. Or set CXX")
    program = folder / "test_words"
    subprocess.run([cxx, "-std=c++17", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    f"-I{ROOT / 'include'}", f"-I{ROOT / 'src'}", HERE / "test_words.cpp", ROOT / "src/port/words.cpp", "-o", program], check=True)
    return program


def change(program, folder, language, messages):
    """messages: [(name, UTF-16 with its end)]. The texts as they are afterwards, and what the program said."""
    entries, texts = b"", b""
    for _, data in messages:
        entries += struct.pack("<I8x", len(texts))
        texts += data
    given, made = folder / "in", folder / "out"
    given.write_bytes(struct.pack("<3I", len(messages), 12, len(texts)) + entries + texts + b"".join(name.encode() + b"\0" for name, _ in messages))
    said = subprocess.run([program, str(LANGUAGES[language]), given, made], check=True, capture_output=True, text=True, env={**os.environ, "ASAN_OPTIONS": "symbolize=0"})
    data = made.read_bytes()
    entries, texts = data[12:12 + 12 * len(messages)], data[12 + 12 * len(messages):]
    return [texts[struct.unpack_from("<I", entries, 12 * i)[0]:] for i in range(len(messages))], said.stdout.splitlines()


def whole(data, at):
    """The bytes of the text there, with its end"""
    begin = at
    while struct.unpack_from("<H", data, at)[0]:
        at += max(data[at + 2], 6) if data[at:at + 2] == b"\x1a\0" else 2
    return data[begin:at + 2]


def compare(program, folder, language, messages, words, font, said):
    after, log = change(program, folder, language, messages)
    out = [f"{language}: {log[-1]}", *("  " + line for line in log[:-1])]
    for (name, data), new in zip(messages, after):
        if whole(new, 0) == data:
            continue
        both = [words.Text(text, 0) for text in (data, new)]
        out.append(name)
        widths = [[words.width(line, font) + PICTURE * line.count("\ufffc") for line in text.lines] if font else [] for text in both]
        for title, text, wide in zip(("before", "ours"), both, widths):
            most = max([WIDE, *widths[0]])
            out.append(f"  {title:6} {text.shape}; wide {' '.join(map(str, wide))}"
                       + ("  TOO WIDE" if title == "ours" and max(wide, default=0) > most else ""))
            if said:
                out.append(f"         {text.said}")
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--pack", type=Path)
    parser.add_argument("--out", type=Path)
    parser.add_argument("--said", action="store_true")
    options = parser.parse_args()
    if bool(options.pack) != bool(options.out):
        parser.error("--pack and --out go together")
    with tempfile.TemporaryDirectory() as temporary:
        folder = Path(temporary)
        program = build(folder)
        if not options.pack:
            wrong = check_lines()
            print("\n".join(wrong) or "lines: every message in each language, and the marks as each has them: OK")
            if wrong:
                return 1
            return subprocess.run([program], env={**os.environ, "ASAN_OPTIONS": "symbolize=0"}).returncode
        sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools" / "owner")]
        import prompts
        import words
        pack = words.Pack(options.pack)
        font = None
        if words.FONT in pack.files:
            font = prompts.Font(pack.read(*pack.files[words.FONT][1:]), pack.read(*pack.files[words.FONT + "/pixels"][1:]))
        files = {}
        for path, name, data, at in prompts.messages(pack):
            if not path.startswith("programdata/"):
                files.setdefault(path, []).append((name, whole(data, at)))
        options.out.mkdir(parents=True, exist_ok=True)
        lines = []
        for path, messages in files.items():
            language = words.language_of(path)[1]
            if language in LANGUAGES:
                lines += [path.split("/")[0], *compare(program, folder, language, messages, words, font, options.said), ""]
        (options.out / "ours.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
        print("\n".join(line for line in lines if "changed" in line or line.startswith("  words:") or "TOO WIDE" in line))
        print(options.out / "ours.txt")
    return 0


if __name__ == "__main__":
    sys.exit(main())
