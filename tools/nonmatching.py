#!/usr/bin/env python3
"""List the Petari objects that are not proven identical to the USA disc, with a scripted risk note.

  list    print the table (Markdown)
  write   put the table between the markers in docs/nonmatching.md; the rest of the file is by hand
  check   fail if docs/nonmatching.md is out of date with the pinned Petari

Everything here is a cheap signal read from text: configure.py, config/*/splits.txt,
config/*/symbols.txt and the sources. Nobody has read a file because it is in this table.
Run `tools/petari.py sync` first.
"""
import argparse
import bisect
import contextlib
import io
import os
import re
import sys
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PETARI = ROOT / "third_party" / "petari"
DOC = ROOT / "docs" / "nonmatching.md"
BEGIN, END = "<!-- nonmatching.py: begin -->", "<!-- nonmatching.py: end -->"
VERSIONS = {"RMGJ01": "JPN", "RMGE01": "USA", "RMGP01": "PAL", "RMGK01": "KOR", "SHIELD": "SHIELD"}
USA, KOR = "RMGE01", "RMGK01"

# docs/toolchain.md, "Drop from the build".
DROPPED = {"bte", "wpad", "wud", "vf", "nwc24", "net", "nand", "fs", "esp", "euart", "usb",
           "MetroTRK", "NDEV", "RVLFaceLib"}
# Everything else from the Wii SDK and Metrowerks: src/sdk, RXDK's libc or a port stub takes its place, or it
# is plain C that can stay (arc, mem, mtx). Whichever, D05 decides; the game never needs these exact files.
PLATFORM = ("RVL_SDK/", "Runtime/", "MSL_C/", "MSL_C++/")
# Inline helpers that a macro or a template defines, so the text search below cannot see their bodies.
GENERATED = re.compile(r"(GX|GD|OS)[A-Z]\w*|for_each|bind2nd|push_front|TalkMessageFunc|V?Panic|countGroupMember")


# --- configure.py ------------------------------------------------------------

def libraries(version):
    """[(library, object name, matches)], from running configure.py up to the point where it writes files."""
    text = (PETARI / "configure.py").read_text(encoding="utf-8")
    head, sep, _ = text.partition('if args.mode == "configure":')
    if not sep:
        sys.exit("configure.py changed shape: cannot find where it starts writing")
    argv, cwd, path, nobyte = sys.argv, os.getcwd(), list(sys.path), sys.dont_write_bytecode
    sys.argv, sys.dont_write_bytecode = ["configure.py", "--version", version], True
    sys.path.insert(0, str(PETARI))
    os.chdir(PETARI)
    try:
        scope = {"__name__": "configure"}
        with contextlib.redirect_stdout(io.StringIO()):
            exec(compile(head, "configure.py", "exec"), scope)
    finally:
        sys.argv, sys.path[:], sys.dont_write_bytecode = argv, path, nobyte
        os.chdir(cwd)
    return [(lib["lib"], obj.name, bool(obj.completed)) for lib in scope["config"].libs for obj in lib["objects"]]


# --- symbols -----------------------------------------------------------------

def functions(version):
    """object name -> {mangled function: size in bytes}, from the address ranges in splits.txt."""
    symbols = []
    for line in (PETARI / "config" / version / "symbols.txt").read_text(encoding="utf-8").splitlines():
        m = re.match(r"(\S+) = \.\w+:0x(\w+); // type:function(?: size:0x(\w+))?", line)
        if m:
            symbols.append((int(m[2], 16), m[1], int(m[3] or "0", 16)))
    symbols.sort()
    at = [s[0] for s in symbols]
    out, name = {}, None
    for line in (PETARI / "config" / version / "splits.txt").read_text(encoding="utf-8").splitlines():
        if line and not line[0].isspace():
            name = line.rstrip(":")
        m = re.match(r"\s+\.(?:text|init)\s+start:0x(\w+) end:0x(\w+)", line)
        if m and name:
            lo, hi = (bisect.bisect_left(at, int(x, 16)) for x in m.groups())
            out.setdefault(name, {}).update((s[1], s[2]) for s in symbols[lo:hi])
    return out


# --- sources -----------------------------------------------------------------

def strip(text, evaluate=True):
    """Blank out comments and string contents, and drop #if branches that the USA build does not take."""
    text = re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'',
                  lambda m: '""' if m[0][0] == '"' else "0" if m[0][0] == "'" else "\n" * m[0].count("\n"),
                  text, flags=re.S)
    if not evaluate:
        return text
    out, stack = [], []         # stack of [this branch is on, some branch was on]
    for line in text.split("\n"):
        m = re.match(r"\s*#\s*(ifdef|ifndef|if|elif|else|endif)\b(.*)", line)
        if m:
            kind, expr = m.groups()
            if kind == "endif":
                stack and stack.pop()
            elif kind == "else":
                stack and stack[-1].__setitem__(slice(None), [not stack[-1][1], True])
            elif kind == "elif":
                on = stack and not stack[-1][1] and truth(expr)
                stack and stack[-1].__setitem__(slice(None), [bool(on), bool(on) or stack[-1][1]])
            else:
                on = {"ifdef": expr.strip() != "NON_MATCHING", "ifndef": False}.get(kind)
                on = truth(expr) if on is None else on
                stack.append([on, on])
        elif all(s[0] for s in stack) and not re.match(r"\s*#", line):
            out.append(line)
    return "\n".join(out)


def truth(expr):
    names = dict(VERSION=1, RMGJ01=0, RMGE01=1, RMGP01=2, RMGK01=3, SHIELD=4)
    expr = re.sub(r"defined\s*\(?\s*\w+\s*\)?", "1", expr).replace("&&", " and ").replace("||", " or ")
    expr = re.sub(r"!(?!=)", " not ", expr)
    expr = re.sub(r"[A-Za-z_]\w*", lambda m: m[0] if m[0] in ("and", "or", "not") else str(names.get(m[0], 1)), expr)
    if not re.fullmatch(r"[\s\d()<>=!andort+-]*", expr):
        return True
    try:
        return bool(eval(expr, {"__builtins__": {}}))
    except (SyntaxError, TypeError):
        return True


def bodies(text):
    """[(plain function name, length of its body without blanks)] for functions defined in the text."""
    out, depth, start, head_at = [], 0, 0, 0
    opens = []                  # True for braces that only group declarations
    for m in re.finditer(r"[{};]", text):
        c, i = m[0], m.start()
        outer = all(opens)
        if c == "{":
            head = text[head_at:i].strip()
            group = outer and bool(re.search(r"\b(namespace|class|struct|union|extern)\b[^()=]*$", head) or head == 'extern ""')
            if outer and not group:
                start, name = i + 1, function_name(head)
                depth = len(opens)
            opens.append(group)
            head_at = i + 1
        elif c == "}":
            if opens:
                opens.pop()
            if all(opens) and len(opens) == depth and start:
                if name:
                    out.append((name, len(re.sub(r"\s", "", text[start:i]))))
                start = 0
            head_at = i + 1
        elif outer:
            head_at = i + 1
    return out


def function_name(head):
    m = re.search(r"((?:operator\s*\S+?)|~?\w+)\s*(?:<[^()]*>)?\s*\(", head)
    if not m or re.search(r"=\s*$", head):
        return None
    return m[1]


def plain(mangled):
    """Unmangled last name of a Metrowerks symbol, or None for ones that no source line names."""
    if "@" in mangled.split("__")[0]:
        return None
    m = re.match(r"(__\w{2,3}|.+?)__(?=[FQ\d])", mangled)
    if not m:
        return None if mangled.startswith("__sinit") else mangled
    if m[1].startswith("__"):
        return None             # constructors, destructors, operators
    return re.sub(r"<.*", "", m[1])


def differ(names):
    return "1 function differs" if len(names) == 1 else f"{len(names)} functions differ"


def describe(name, lib, matches, usa, kor, known):
    """(risk word, note) for one object. known: every function name with a body somewhere in Petari."""
    path = PETARI / "src" / name
    exists = path.exists()
    raw = path.read_text(encoding="utf-8", errors="replace") if exists else ""
    code = strip(raw)
    note = []
    size = sum((usa or {}).values())
    switches = len(re.findall(r"^\s*#\s*(?:el)?if\b.*(?:VERSION|RMG\w01|SHIELD)", raw, re.M))

    if usa is None:
        note.append("no address range on the USA disc, so it may not be linked there")
    same = usa is not None and kor is not None and usa == kor
    changed = [] if same or not usa or not kor else sorted(k for k in set(usa) | set(kor) if usa.get(k) != kor.get(k))
    if KOR in matches and same:
        note.append("identical on KOR, and every USA function has the same size")
    elif KOR in matches and changed:
        note.append(f"identical on KOR; {differ(changed)} on USA, "
                    + (f"the .cpp has {switches} version switch{'es' * (switches > 1)}" if switches else "**but the .cpp has no version switch** (a header may)"))
    elif KOR in matches:
        note.append("identical on KOR")
    others = [VERSIONS[v] for v in matches if v != KOR]
    if others:
        note.append("also " * (KOR in matches) + ("identical on " if KOR not in matches else "") + ", ".join(others))
    if not matches:
        note.append("matches no version")
        if changed:
            note.append(f"{differ(changed)} between USA and KOR"
                        + ("" if switches else ", **no version switch in the .cpp**"))

    missing, thin = [], []
    if not exists:
        note.append("**no source file**")
    elif usa:
        have = Counter()
        for fn, length in bodies(code):
            have[fn] += length
        want = Counter()
        for sym, length in usa.items():
            fn = plain(sym)
            if fn and "<" not in sym.split("__")[0] and not GENERATED.fullmatch(fn):
                want[fn] += length
        for fn, length in want.items():
            if fn in have:
                # A PowerPC instruction is 4 bytes and rarely needs less than 2 characters of C++.
                if length >= 48 and 0 < have[fn] * 12 < length or length > 8 and not have[fn]:
                    thin.append(fn)
            elif fn not in known and length > 8:
                missing.append(fn)
    if missing:
        note.append(f"{len(missing)} function{'s'[:len(missing) > 1]} with no body found: " + ", ".join(f"`{f}`" for f in missing[:2]))
    if thin:
        note.append("much less source than machine code: " + ", ".join(f"`{f}`" for f in thin[:2]))
    marks = len(re.findall(r"\b(?:TODO|FIXME|HACK|NON_?MATCHING)\b", raw))
    if marks:
        note.append(f"{marks} TODO/FIXME")
    if "decomp.me/scratch" in raw:
        note.append("links a decomp.me scratch")
    asm = len(re.findall(r"\b(?:__asm__|__asm|asm)\b", code))
    if asm:
        note.append(f"{asm} inline assembly")
    if switches and KOR not in matches:
        note.append(f"{switches} version switch{'es' * (switches > 1)}")

    if lib in DROPPED:
        risk = "irrelevant"
    elif name.startswith(PLATFORM):
        risk = "replaced"
    elif missing or thin or not exists or (changed and not switches):
        risk = "look"
    elif KOR in matches:
        risk = "low"
    else:
        risk = "look" if marks and size >= 4096 else "unknown"
    return risk, size, "; ".join(note)


# --- output ------------------------------------------------------------------

def table():
    per = {v: libraries(v) for v in VERSIONS}
    good = {v: {n for _, n, ok in per[v] if ok} for v in VERSIONS}
    usa, kor = functions(USA), functions(KOR)
    known = set()
    for top in ("src", "include", "libs"):
        for path in sorted((PETARI / top).rglob("*")):
            if path.suffix in (".c", ".cpp", ".h", ".hpp", ".inc"):
                known.update(fn for fn, _ in bodies(strip(path.read_text(encoding="utf-8", errors="replace"))))
    rows, order = {}, []
    for lib, name, ok in per[USA]:
        if ok:
            continue
        if lib not in rows:
            order.append(lib)
        matches = [v for v in VERSIONS if name in good[v]]
        rows.setdefault(lib, []).append((name, *describe(name, lib, matches, usa.get(name), kor.get(name), known)))
    flat = [r for lib in rows for r in rows[lib]]
    count = Counter(r[1] for r in flat)
    out = [f"{len(flat)} of {len(per[USA])} objects. By risk word: "
           + ", ".join(f"{count[w]} {w}" for w in ("look", "unknown", "low", "replaced", "irrelevant")) + ".", ""]
    rank = {"look": 0, "unknown": 1, "low": 2, "replaced": 3, "irrelevant": 4}
    order.sort(key=lambda lib: (min(rank[r[1]] for r in rows[lib]) // 3, -len(rows[lib]), lib))
    for lib in order:
        objs = sorted(rows[lib], key=lambda r: (rank[r[1]], -r[2], r[0]))
        prefix = os.path.commonprefix([r[0].rsplit("/", 1)[0] + "/" for r in objs])
        prefix = prefix[:prefix.rfind("/") + 1]
        out += [f"### {lib} ({len(objs)})" + (", dropped from the build" if lib in DROPPED else ""), "",
                f"`{prefix}`", "", "| object | risk | USA code, bytes | script's note |", "|---|---|---|---|"]
        out += [f"| {n[len(prefix):]} | {risk} | {size:,} | {note} |" for n, risk, size, note in objs]
        out.append("")
    return "\n".join(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=["list", "write", "check"])
    command = parser.parse_args().command
    if not (PETARI / "configure.py").exists():
        sys.exit("third_party/petari is missing: run tools/petari.py sync")
    text = table()
    if command == "list":
        sys.stdout.reconfigure(encoding="utf-8")
        print(text)
        return
    doc = DOC.read_text(encoding="utf-8")
    head, _, rest = doc.partition(BEGIN)
    _, sep, tail = rest.partition(END)
    if not sep:
        sys.exit(f"{DOC} has lost its markers")
    new = f"{head}{BEGIN}\n{text}\n{END}{tail}"
    if command == "write":
        DOC.write_bytes(new.encode("utf-8"))     # LF on Windows too
    elif new != doc:
        sys.exit("docs/nonmatching.md is out of date: run tools/nonmatching.py write")


if __name__ == "__main__":
    main()
