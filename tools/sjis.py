#!/usr/bin/env python3
"""Give narrow string and character literals the Shift-JIS (CP932) bytes the game was built with.

    python3 tools/sjis.py --tree third_party/petari --out build/sjis [--depfile build/sjis.d]
    python3 tools/sjis.py in.cpp out.cpp

Petari's source is UTF-8, but the game used `-enc SJIS` and looks things up by these strings. Clang only
does UTF-8, so each non-ASCII character in a narrow literal is rewritten as three-digit octal escapes.
Line numbers stay the same. Wide, u, U and u8 literals and comments are left alone.

--tree writes to <out>:

    tree/          converted copies of the files that had to change, and no others
    overlay.yaml   compile with -ivfsoverlay <out>/overlay.yaml: clang then reads the copy whenever it
                   opens the original. Include paths, quoted includes, __FILE__, diagnostics, debug
                   info and depfiles all keep the original paths, so the command line needs nothing else
    converter.id   changes only when this script does. Make every game object depend on it: a depfile
                   names the originals, so it can't see that the converter would now write other bytes
    sjis.stamp     touched on every run: the output of the build step

Run it before any game file compiles. A file is rewritten only when its content changes, and a copy
whose original no longer needs one is removed.
"""
import argparse
import bisect
import hashlib
import json
import os
import re
import sys
from pathlib import Path

# Characters that have two Unicode forms, one per decoder. Both give the same bytes, which are what the game
# holds, whichever decoder turned them into Petari's UTF-8. Petari has U+2212 (minus), the form a JIS
# decoder gives for 817C; a Windows one gives U+FF0D. Listed here so no Python version decides this for us.
FIXED = {
    0x301C: b"\x81\x60", 0xFF5E: b"\x81\x60",  # wave dash, fullwidth tilde
    0x2212: b"\x81\x7c", 0xFF0D: b"\x81\x7c",  # minus sign, fullwidth hyphen-minus
    0x2016: b"\x81\x61", 0x2225: b"\x81\x61",  # double vertical line, parallel to
    0x2014: b"\x81\x5c", 0x2015: b"\x81\x5c",  # em dash, horizontal bar
    0x00A2: b"\x81\x91", 0xFFE0: b"\x81\x91",  # cent
    0x00A3: b"\x81\x92", 0xFFE1: b"\x81\x92",  # pound
    0x00AC: b"\x81\xca", 0xFFE2: b"\x81\xca",  # not
    0x00A5: b"\x5c", 0x203E: b"\x7e",          # yen and overline: what JIS X 0201 has at 5C and 7E
}

SUFFIXES = {".c", ".cpp", ".h", ".hpp", ".hh", ".inc", ".ipp", ""}
FOLDERS = ("src", "include", "libs")

SPLICE = re.compile(r"\\[ \t]*\r?\n")
TOKEN = re.compile(r"""
      (?P<newline>\n) | (?P<space>[^\S\n]+) | (?P<line_comment>//[^\n]*) | (?P<block_comment>/\*(?s:.*?)(?:\*/|\Z))
    | (?P<number>\.?[0-9](?:[eEpP][+-]|'\w|[\w.])*) | (?P<word>(?:[A-Za-z_$]|[^\x00-\x7f])(?:[\w$]|[^\x00-\x7f])*)
    | (?P<quote>["']) | (?P<other>%:|.)""", re.VERBOSE)
QUOTED = {q: re.compile(rf"{q}(?:\\.|[^\\\n{q}])*{q}") for q in "\"'"}
RAW = re.compile(r'"([^ ()\\\t\n\r]{0,16})\(')
ESCAPE = re.compile(r"\\(?:u([0-9a-fA-F]{4})|U([0-9a-fA-F]{8})|(.))|([^\x00-\x7f])", re.DOTALL)
HEADER_NAME = re.compile(r'[ \t]*(?:[0-9]+[ \t]*)?(?:<[^>\n]*>|"[^"\n]*")')  # the number is #line's
RAW_PREFIXES = {"R", "LR", "uR", "UR", "u8R"}
WIDE_PREFIXES = {"L", "u", "U", "u8"}


class Error(Exception):
    pass


def encode(character):
    """The CP932 bytes of one character, or None."""
    code = ord(character)
    if code in FIXED:
        return FIXED[code]
    # Python maps these to bytes that mean nothing in the game.
    if 0x80 <= code <= 0x9F or 0xE000 <= code <= 0xF8FF:
        return None
    try:
        return character.encode("cp932")
    except UnicodeEncodeError:
        return None


def octal(data):
    return "".join(f"\\{byte:03o}" for byte in data)


class Source:
    """A file's text, and the same with backslash-newlines removed (what the compiler splits into tokens)."""

    def __init__(self, text, name):
        self.text, self.name = text, name
        pieces, self.at, self.removed = [], [], [0]  # at: logical positions of the splices
        last = logical = 0
        for match in SPLICE.finditer(text):
            pieces.append(text[last:match.start()])
            logical += match.start() - last
            self.at.append(logical)
            self.removed.append(self.removed[-1] + len(match[0]))
            last = match.end()
        pieces.append(text[last:])
        self.logical = "".join(pieces)

    def original(self, position):
        return position + self.removed[bisect.bisect_right(self.at, position)]

    def to_logical(self, position):
        low, high = 0, len(self.logical)
        while low < high:
            middle = (low + high) // 2
            if self.original(middle) < position:
                low = middle + 1
            else:
                high = middle
        return low

    def where(self, position):
        line = self.text.count("\n", 0, position) + 1
        return f"{self.name}:{line}"


def literals(source):
    """Groups of adjacent literals: [(prefix, start, end, raw)]. Positions are logical, or original if raw."""
    text, position, groups, group = source.logical, 0, [], []
    line_start, directive, outside = True, False, []
    while position < len(text):
        match = TOKEN.match(text, position)
        kind, start, position = match.lastgroup, position, match.end()
        if kind == "newline":
            if directive:  # a directive line is apart from the code around it
                groups.append(group)
                group, directive = outside, False
            line_start = True
            continue
        if kind in ("space", "line_comment", "block_comment"):
            continue
        token, first, line_start = match[0], line_start, False
        if first and token in ("#", "%:"):
            directive, outside, group = True, group, []
            name = re.compile(r"[ \t]*([A-Za-z_]*)").match(text, position)
            position = name.end()
            if name[1] in ("include", "include_next", "import", "line"):
                header = HEADER_NAME.match(text, position)
                if header:  # a file name, not a string
                    position = header.end()
            continue
        prefix = ""
        if kind == "word" and position < len(text) and text[position] in "\"'":
            if token in RAW_PREFIXES and text[position] == '"':
                opening = source.original(position)
                raw = RAW.match(source.text, opening)  # splices don't apply inside a raw string
                if raw:
                    close = source.text.find(f"){raw[1]}\"", raw.end())
                    if close < 0:
                        raise Error(f"{source.where(opening)}: error: raw string has no end")
                    end = close + len(raw[1]) + 2
                    group.append((token[:-1], source.original(start), end, raw))
                    position = source.to_logical(end)
                    continue
            if token in WIDE_PREFIXES:
                prefix, kind, start = token, "quote", position
                token = text[position]
        if kind == "quote":
            quoted = QUOTED[token].match(text, start)
            if quoted:  # otherwise a lone apostrophe, as in "#error can't"
                position = quoted.end()
                if token == '"':
                    group.append((prefix, start, position, None))
                else:
                    groups.append([(prefix, start, position, None)])
                continue
            position = start + 1
        groups.append(group)
        group = []
    groups.append(group)
    if directive:
        groups.append(outside)
    return [group for group in groups if group]


def converted_escapes(source, start, end):
    """Edits to the original text for one narrow literal between two logical positions."""
    for match in ESCAPE.finditer(source.logical, start, end):
        short, long, escaped, plain = match.groups()
        first = source.original(match.start())
        last = source.original(match.end() - 1) + 1
        if escaped is not None:
            if escaped.isascii():
                continue
            raise Error(f"{source.where(first)}: error: backslash before the non-ASCII character {escaped!r}")
        code = int(short or long, 16) if plain is None else ord(plain)
        if code < 0x80:
            continue
        data = encode(chr(code)) if code < 0x110000 else None
        if data is None:
            raise Error(f"{source.where(first)}: error: U+{code:04X} has no CP932 mapping")
        if "\n" in source.text[first:last]:
            raise Error(f"{source.where(first)}: error: backslash-newline inside an escape")
        yield first, last, octal(data)


def converted_raw(source, start, end, prefix, raw):
    """A raw string can't hold escapes, so write it as ordinary strings, one per line."""
    body = source.text[raw.end():end - len(raw[1]) - 2]
    if body.isascii():
        return
    lines = []
    for line in body.replace("\r\n", "\n").split("\n"):
        out = []
        for character in line:
            if character in '\\"':
                out.append("\\" + character)
            elif " " <= character <= "~":
                out.append(character)
            else:
                data = encode(character)
                if data is None:
                    raise Error(f"{source.where(start)}: error: U+{ord(character):04X} has no CP932 mapping")
                out.append(octal(data))
        lines.append("".join(out))
    yield start, end, prefix + '"' + '\\n"\\\n"'.join(lines) + '"'


def convert(text, name="<text>"):
    """(converted text, number of literals changed)"""
    source = Source(text, name)
    edits, changed = [], 0
    for group in literals(source):
        # "a" L"b" is one wide string: clang gets that right from UTF-8, and escapes would break it.
        if any(prefix in WIDE_PREFIXES for prefix, *_ in group):
            continue
        for prefix, start, end, raw in group:
            found = list(converted_raw(source, start, end, prefix, raw) if raw else converted_escapes(source, start, end))
            edits += found
            changed += bool(found)
    pieces, last = [], 0
    for start, end, replacement in sorted(edits):
        pieces += [text[last:start], replacement]
        last = end
    return "".join(pieces) + text[last:], changed


def convert_bytes(data, name):
    """(converted bytes or None if nothing changes, number of literals changed)"""
    if data.isascii() and b"\\u" not in data and b"\\U" not in data:
        return None, 0
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError as error:
        line = data.count(b"\n", 0, error.start) + 1
        raise Error(f"{name}:{line}: error: not UTF-8") from None
    result, changed = convert(text, name)
    return (result.encode("utf-8") if changed else None), changed


def write_if_changed(path, data):
    try:
        if path.read_bytes() == data:
            return False
    except FileNotFoundError:
        pass
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + ".tmp")
    temporary.write_bytes(data)
    os.replace(temporary, path)
    return True


def scan(tree):
    """(files to look at, folders walked), sorted"""
    files, folders = [], [tree]
    for top in FOLDERS:
        for folder, names, found in os.walk(tree / top):
            names.sort()
            folders.append(Path(folder))
            files += [Path(folder) / name for name in sorted(found) if os.path.splitext(name)[1].lower() in SUFFIXES]
    return files, folders


def escape_dependency(path):
    return path.as_posix().replace(" ", "\\ ").replace("#", "\\#").replace("$", "$$")


def convert_tree(tree, out, depfile=None):
    """Bring <out> up to date with <tree>. Returns counts; on an error nothing is written."""
    tree, out = Path(tree).resolve(), Path(out).resolve()
    if not (tree / "src").is_dir():
        raise Error(f"{tree}: no src folder. Run tools/petari.py sync first.")
    if out == tree or out.is_relative_to(tree) or tree.is_relative_to(out):
        raise Error(f"{out}: the output must be outside the tree")
    copies, marker = out / "tree", out / "converter.id"
    if copies.exists() and not marker.exists():
        raise Error(f"{copies}: exists but this script did not make it; files in it would be removed")
    files, folders = scan(tree)
    results, literal_count, errors = {}, 0, []
    for path in files:
        try:
            data, changed = convert_bytes(path.read_bytes(), path.as_posix())
        except Error as error:
            errors.append(str(error))
            continue
        if data is not None:
            results[path.relative_to(tree).as_posix()] = data
            literal_count += changed
    if errors:
        raise Error("\n".join(errors))

    # The marker goes first, so an interrupted run can be continued.
    write_if_changed(marker, (hashlib.sha256(Path(__file__).read_bytes().replace(b"\r\n", b"\n")).hexdigest() + "\n").encode())
    written = sum(write_if_changed(copies / name, data) for name, data in results.items())
    removed = 0
    for folder, _, found in os.walk(copies, topdown=False):
        for name in found:
            path = Path(folder) / name
            if path.relative_to(copies).as_posix() not in results:
                path.unlink()
                removed += 1
        if Path(folder) != copies and not os.listdir(folder):
            os.rmdir(folder)
    overlay = {"version": 0, "use-external-names": False, "roots": [
        {"type": "file", "name": (tree / name).as_posix(), "external-contents": (copies / name).as_posix()} for name in results]}
    write_if_changed(out / "overlay.yaml", (json.dumps(overlay, indent=1) + "\n").encode())
    stamp = out / "sjis.stamp"
    if depfile:
        # Folders too, so that a new or deleted file reruns the step.
        needs = [Path(__file__).resolve(), *folders, *files]
        text = f"{escape_dependency(stamp)}: " + " \\\n ".join(map(escape_dependency, needs)) + "\n"
        write_if_changed(Path(depfile), text.encode())
    stamp.write_bytes(b"")
    return {"scanned": len(files), "files": len(results), "literals": literal_count, "written": written, "removed": removed}


def main(argv=None):
    parser = argparse.ArgumentParser(description="Convert narrow string literals to Shift-JIS (CP932) bytes.")
    parser.add_argument("paths", nargs="*", metavar="IN OUT", help="one file to read and one to write")
    parser.add_argument("--tree", help="a source tree such as third_party/petari")
    parser.add_argument("--out", help="with --tree: the folder to write")
    parser.add_argument("--depfile", help="with --tree: write what the result depends on, for Ninja")
    args = parser.parse_args(argv)
    try:
        if args.tree and args.out and not args.paths:
            counts = convert_tree(args.tree, args.out, args.depfile)
            print("sjis: {files} of {scanned} files hold {literals} converted literals; "
                  "{written} written, {removed} removed".format(**counts))
        elif len(args.paths) == 2 and not (args.tree or args.out or args.depfile):
            source, target = map(Path, args.paths)
            data = source.read_bytes()
            result, _ = convert_bytes(data, source.as_posix())
            write_if_changed(target, data if result is None else result)
        else:
            parser.error("give IN OUT, or --tree with --out")
    except (Error, OSError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
