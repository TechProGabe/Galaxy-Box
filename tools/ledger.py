#!/usr/bin/env python3
"""Memory ledger: who owns every byte of the 64 MB. See docs/memory.md, "The ledger".

    python3 tools/ledger.py check              after build.py; CI runs this
    python3 tools/ledger.py check --no-build   only the ledger and the source, without an XBE
    python3 tools/ledger.py budgets            after a change to the ledger: the program's copy of it, src/sdk/mem/budgets.inc, again
    python3 tools/ledger.py show
    python3 tools/ledger.py report boot.log    compare the console's numbers with the ledger
    python3 tools/ledger.py peaks boot.log     write the console's peaks into the ledger

Exit code: 0 fine, 1 a rule is broken, 2 a file can't be read.
"""
import argparse
import ast
import bisect
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent

# The limits are here and not in the ledger, so an edit to the ledger can't move them.
KIB = 1024
TOTAL_KIB = 64 * KIB
FREE_BUDGET_KIB = 2 * KIB
FREE_GATE_KIB = 1536
BIG_STATIC = 16 * KIB
WASTE_KIB = 64  # don't nag about less

KINDS = ("system", "image", "static", "stack", "pool", "group", "free")
BASES = ("estimate", "measured", "fixed")
REQUIRED = {"id": str, "owner": str, "kind": str, "budget_kib": int, "basis": str, "what": str}
OPTIONAL = {"symbol": str, "peak_bytes": int, "peak_where": str, "low_bytes": int}
MAIN_STACK = "system.stack_main"
BUDGETS = "src/sdk/mem/budgets.inc"


class LedgerError(Exception):
    """A file can't be read as what it should be."""


def kib(size):
    return f"{size / KIB:.1f} KiB"


# ---- The ledger ----------------------------------------------------------------------------------------------------
# tomllib needs Python 3.11 and we support 3.10, so this reads the few parts of TOML the ledger uses and refuses the
# rest. The tests compare it with tomllib.

PAIR = re.compile(r'([a-z_]+)[ \t]*=[ \t]*(?:"([^"\\\x00-\x08\x0a-\x1f\x7f]*)"|(0|[1-9][0-9]*))[ \t]*(?:#.*)?')


class Line(dict):
    """One [[line]] table. `at` is its line number in the file, `key_at` the number of each key."""

    def __init__(self, at):
        super().__init__()
        self.at = at
        self.key_at = {}

    @property
    def budget(self):
        return self["budget_kib"] * KIB

    @property
    def parent(self):
        return self["id"].rpartition(".")[0]

    def fits(self, peak):
        """Is the budget enough for this peak? Pools need 10% on top; sizes known exactly don't."""
        if self["basis"] == "fixed" or self["kind"] in ("image", "static", "system"):
            return peak <= self.budget
        return peak * 11 <= self.budget * 10


def parse(text, name="port/ledger.toml"):
    top, lines, table = Line(0), [], None
    for number, raw in enumerate(text.split("\n"), 1):
        row = raw.strip(" \t\r")
        if not row or row.startswith("#"):
            continue
        if re.fullmatch(r"\[\[line\]\][ \t]*(#.*)?", row):
            table = Line(number)
            lines.append(table)
            continue
        pair = PAIR.fullmatch(row)
        if not pair:
            raise LedgerError(f'{name}:{number}: expected [[line]], key = "text" or key = 123')
        key, string, integer = pair.groups()
        target = top if table is None else table
        if key in target:
            raise LedgerError(f"{name}:{number}: {key} is given twice")
        target[key] = string if integer is None else int(integer)
        target.key_at[key] = number
    if dict(top) != {"version": 1}:
        raise LedgerError(f"{name}: must start with version = 1 and nothing else before the first [[line]]")
    for line in lines:
        for key in REQUIRED:
            if line.get(key, "") == "":
                hint = " Every line needs the card that answers for it." if key == "owner" else ""
                raise LedgerError(f"{name}:{line.at}: {key} is missing.{hint}")
        for key, value in line.items():
            kind = REQUIRED.get(key) or OPTIONAL.get(key)
            if kind is None:
                raise LedgerError(f"{name}:{line.key_at[key]}: unknown key {key}")
            if not isinstance(value, kind):
                raise LedgerError(f"{name}:{line.key_at[key]}: {key} must be {'text' if kind is str else 'a number'}")
        if not re.fullmatch(r"[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)*", line["id"]):
            raise LedgerError(f"{name}:{line.at}: id {line['id']!r} must be small letters, digits, _ and dots")
        for key, allowed in (("kind", KINDS), ("basis", BASES)):
            if line[key] not in allowed:
                raise LedgerError(f"{name}:{line.at}: {key} must be one of {', '.join(allowed)}")
    return lines


def load(path):
    try:
        return parse(path.read_bytes().decode("utf-8"), path.name)
    except (OSError, UnicodeDecodeError) as error:
        raise LedgerError(f"can't read {path}: {error}")


def check_ledger(lines, cards=None):
    problems, by_id = [], {}
    for line in lines:
        if line["id"] in by_id:
            problems.append(f"duplicate: {line['id']} is listed twice. Give one of them another id")
        by_id[line["id"]] = line

    total = sum(line["budget_kib"] for line in lines if not line.parent)
    if total > TOTAL_KIB:
        problems.append(f"total: the budgets add up to {total} KiB, {total - TOTAL_KIB} over 64.0 MB. "
                        "Whoever raised a line must lower another; the kept-free line can't pay")
    for line in lines:
        name, kind = line["id"], line["kind"]
        children = sum(c["budget_kib"] for c in lines if c.parent == name)
        if children > line["budget_kib"]:
            problems.append(f"children: the lines inside {name} add up to {children} KiB, its budget is "
                            f"{line['budget_kib']}. Lower a child, or raise {name} and lower another line")
        if line.parent and line.parent not in by_id:
            problems.append(f"parent: {name} has no parent line {line.parent}. Add it or rename the child")
        if cards is not None and line["owner"] not in cards:
            problems.append(f"owner: {name} belongs to {line['owner']}, which is not a card in docs/tasks.md")
        if kind == "static" and name.split(".")[0] != "xbe":
            problems.append(f"static: {name} is inside the XBE, so its id must start with xbe. or it counts twice")
        if (kind == "static") != ("symbol" in line):
            problems.append(f"static: {name}: `symbol` goes with kind static, and only there")
        if line.parent and kind in ("system", "image", "free"):
            problems.append(f"kind: {name} can't be {kind}; only a line without a dot can")
        if line["basis"] == "measured" and "peak_bytes" not in line:
            problems.append(f"basis: {name} says measured but has no peak_bytes. Run `ledger.py peaks` "
                            "or say estimate")
        if "peak_bytes" in line and not line.get("peak_where"):
            problems.append(f"peak: {name} has a peak but peak_where doesn't say where it was measured")
        if not line.fits(line.get("peak_bytes", 0)):
            margin = "" if line["peak_bytes"] > line.budget else " plus 10%"
            problems.append(f"peak: {name} needs {kib(line['peak_bytes'])}{margin}, its budget is "
                            f"{line['budget_kib']} KiB. Use less, or raise it and lower another line")
        if "low_bytes" in line:
            if kind != "free":
                problems.append(f"free: low_bytes only goes on the kept-free line, not on {name}")
            elif line["low_bytes"] < FREE_GATE_KIB * KIB:
                problems.append(f"free: only {kib(line['low_bytes'])} was free at the worst moment; "
                                f"the gate is {FREE_GATE_KIB} KiB")
    for name, kind in (("xbe", "image"), ("free", "free")):
        if [line["id"] for line in lines if line["kind"] == kind] != [name]:
            problems.append(f"missing: the ledger needs exactly one line of kind {kind}, with the id {name}")
    if "free" in by_id and by_id["free"]["budget_kib"] < FREE_BUDGET_KIB:
        problems.append(f"free: the kept-free line is {by_id['free']['budget_kib']} KiB and can't go below "
                        f"{FREE_BUDGET_KIB}. Take the memory from another line")
    if by_id.get(MAIN_STACK, {}).get("kind") != "stack":
        problems.append(f"missing: the main thread's stack must be listed as {MAIN_STACK}, kind stack")
    return problems


# ---- The XBE and its map -------------------------------------------------------------------------------------------

def check_xbe(data, lines):
    def u32(at):
        if at + 4 > len(data):
            raise LedgerError("the XBE is cut short")
        return int.from_bytes(data[at:at + 4], "little")

    if data[:4] != b"XBEH":
        raise LedgerError("not an XBE")
    base, count, headers = u32(0x104), u32(0x11C), u32(0x120) - u32(0x104)
    # Sizes in memory, not in the file: .bss takes no room in the file. The two should agree; believe the larger.
    sections = [(u32(at + 8), u32(at + 4)) for at in range(headers, headers + count * 0x38, 0x38)]
    if not sections:
        raise LedgerError("the XBE has no sections")
    image = max(u32(0x10C), max(size + start for size, start in sections) - base)
    problems = []
    for line in lines:
        if line["kind"] == "image" and image > line.budget:
            problems.append(f"image: the XBE takes {kib(image)} in memory (.bss included), its budget is "
                            f"{line['budget_kib']} KiB. Shrink it, or raise {line['id']} and lower another line")
        if line["id"] == MAIN_STACK and u32(0x130) > line.budget:
            problems.append(f"stack: the XBE gives the main thread {kib(u32(0x130))}, {MAIN_STACK} allows "
                            f"{line['budget_kib']} KiB. Change the linker's --stack or the ledger")
    return image, problems


MAP_HEADER = re.compile(r"Address\s+Size\s+Align\s+Out\s+In\s+Symbol")
MAP_ROW = re.compile(r"([0-9a-f]{8,16}) ([0-9a-f]{8,16}) +([0-9]+)( +)(\S.*)")
MAP_CHUNK = re.compile(r"(.*):\(([^()]*)\)")


def plain(symbol):
    """The name without what ThinLTO adds when it moves or splits a variable: `.llvm.123`, ` (.llvm.123)`, `.7`."""
    return re.sub(r"(\s*\(?\.(llvm\.)?[0-9]+\)?)+$", "", symbol)


def big_statics(text):
    """[(size, names, object file)] for every piece of data over 16 KB in an ld.lld COFF map.

    The map gives sizes for input sections, not for symbols. LTO puts each variable in a section of its own, named
    after it (.bss$_ZL6buffer). Library objects don't, so there a symbol reaches to the next one.
    """
    rows = text.splitlines()
    if not rows or not MAP_HEADER.match(rows[0]):
        raise LedgerError("not a map file from ld.lld")
    chunks = []  # [address, size, object, section, [(address, symbol)]]
    for number, row in enumerate(rows[1:], 2):
        match = MAP_ROW.fullmatch(row.rstrip())
        if not match:
            if row.strip():
                raise LedgerError(f"can't read line {number} of the map: {row[:80]!r}")
            continue
        address, size, indent, rest = int(match[1], 16), int(match[2], 16), len(match[4]), match[5]
        if indent == 1:  # an output section
            continue
        if indent < 16:
            chunk = MAP_CHUNK.fullmatch(rest)
            where, section = chunk.groups() if chunk else (rest, "")
            chunks.append((address, size, re.split(r"[\\/]", where)[-1], section, []))
        elif chunks:
            chunks[-1][4].append((address, rest))
    if not chunks:
        raise LedgerError("the map lists no input sections")

    found = []
    for address, size, where, section, symbols in chunks:
        if size <= BIG_STATIC or section.split("$")[0] == ".text":
            continue
        own_name = section.partition("$")[2]
        starts = sorted({address, *(at for at, _ in symbols if address <= at < address + size)})
        for start, end in zip(starts, starts[1:] + [address + size]):
            if end - start > BIG_STATIC:
                names = {plain(name) for at, name in symbols if at == start}
                names |= {name[1:] for name in names if name.startswith("_")}
                if own_name and len(starts) == 1:
                    names.add(plain(own_name))
                found.append((end - start, names, f"{where}:({section})"))
    return found


def check_map(text, lines):
    problems, sizes = [], {}
    listed = {plain(line["symbol"]): line for line in lines if "symbol" in line}
    for size, names, where in big_statics(text):
        line = next((listed[name] for name in sorted(names) if name in listed), None)
        if line is None:
            shown = min(names, key=lambda name: (name.startswith("_"), len(name), name)) if names else where
            problems.append(f"static: {shown} ({kib(size)}, {where}) is over 16 KB and not in the ledger. "
                            f'Shrink it, or add a line inside xbe with kind = "static" and symbol = "{shown}"')
        else:
            sizes[line["id"]] = sizes.get(line["id"], 0) + size
    for line in lines:
        if sizes.get(line["id"], 0) > line.budget:
            problems.append(f"static: {line['symbol']} is {kib(sizes[line['id']])}, {line['id']} allows "
                            f"{line['budget_kib']} KiB. Shrink it, or raise the line and lower another")
    notes = [f"{line['id']}: {line['symbol']} is not in the map as an array over 16 KB. Remove the line if it is gone"
             for line in lines if "symbol" in line and line["id"] not in sizes]
    return problems, notes


# ---- The source ----------------------------------------------------------------------------------------------------

THREADS = ["CreateThread", "_beginthread", "_beginthreadex", "PsCreateSystemThread", "PsCreateSystemThreadEx",
           "CreateFiber"]
MEMORY = [
    "MmAllocateContiguousMemory", "MmAllocateContiguousMemoryEx", "MmAllocateSystemMemory", "MmClaimGpuInstanceMemory",
    "NtAllocateVirtualMemory", "VirtualAlloc", "VirtualAllocEx", "XPhysicalAlloc", "XPhysicalAllocEx", "XMemAlloc",
    "ExAllocatePool", "ExAllocatePoolWithTag", "HeapCreate", "RtlCreateHeap", "GlobalAlloc", "LocalAlloc",
    "D3D_AllocContiguousMemory", "CreateDevice", "Direct3D_CreateDevice", "SetPushBufferSize",
    "Direct3D_SetPushBufferSize", "IDirect3D8_SetPushBufferSize",
]
MEMORY += [f"{prefix}Create{what}{end}" for prefix in ("", "D3DDevice_") for end in ("", "2") for what in (
    "Texture", "CubeTexture", "VolumeTexture", "VertexBuffer", "IndexBuffer", "RenderTarget", "ImageSurface",
    "DepthStencilSurface", "PushBuffer", "Surface")]
CALL = re.compile(rf"\b({'|'.join(sorted(THREADS + MEMORY, key=len, reverse=True))})\s*\(")
STD_THREAD = re.compile(r"\bstd\s*::\s*(jthread|thread|async)\b(?!\s*::)")
MARK = re.compile(r"\bGXB_POOL\s*\(")
MARK_ID = re.compile(r'GXB_POOL\s*\(\s*"([^"\n]*)"\s*,')
EXCUSE = re.compile(r"GXB_NOT_A_POOL:[ \t]*\w")
TOKEN = re.compile(
    r'(?P<comment>//(?:\\\r?\n|[^\n])*|/\*.*?(?:\*/|\Z))'
    r'|R"(?P<delim>[^()\\\s]{0,16})\(.*?\)(?P=delim)"'
    r'''|"(?:\\.|[^"\\\n])*"|(?<![0-9A-Fa-f])'(?:\\.|[^'\\\n])*\'''', re.S)
SOURCE = {".c", ".cc", ".cpp", ".cxx", ".h", ".hpp", ".hh", ".inc", ".inl"}


def blank(text):
    return re.sub(r"[^\n]", " ", text)


def close_paren(code, start):
    """Where the bracket opened at `start` closes."""
    depth = 0
    for at in range(start, len(code)):
        depth += (code[at] == "(") - (code[at] == ")")
        if not depth:
            return at
    return len(code)


def constant(expression):
    """The value of `5 * 1024 << 2`, or None if it isn't only whole numbers."""
    text = re.sub(r"\b(0[xX][0-9a-fA-F]+|[0-9]+)[uUlL]+\b", r"\1", expression)

    def value(node):
        if isinstance(node, ast.Constant) and type(node.value) is int:
            return node.value
        if not isinstance(node, ast.BinOp):
            raise ValueError
        a, b = value(node.left), value(node.right)
        return {ast.Add: lambda: a + b, ast.Sub: lambda: a - b, ast.Mult: lambda: a * b,
                ast.Div: lambda: a // b, ast.LShift: lambda: a << min(b, 32)}[type(node.op)]()

    try:
        return value(ast.parse(text.strip(), mode="eval").body)
    except (ValueError, KeyError, SyntaxError, ZeroDivisionError):
        return None


def declares(code, at):
    """Is the name at `at` being declared, not called? Then a type stands right before it."""
    start = code.rfind("\n", 0, at) + 1
    if code[start:at].lstrip().startswith("#"):
        return False
    before = code[:at].rstrip()
    row = before[before.rfind("\n") + 1:]
    if row.lstrip().startswith("#"):
        return False
    word = re.search(r"(\w+)[\s*&]*$", row)
    return bool(word) and word[1] not in ("return", "else", "do", "case", "co_return") and not word[1].isdigit()


def scan_text(text, by_id, name, first=1, ours=None):
    """Problems in one piece of source. `ours`: for a patch, whether each row is one we add."""
    code = TOKEN.sub(lambda m: blank(m[0]), text)
    marked = TOKEN.sub(lambda m: blank(m[0]) if m["comment"] else m[0], text)
    starts = [0] + [m.end() for m in re.finditer("\n", text)]
    problems = []

    def row(at):
        return bisect.bisect_right(starts, at) - 1

    def skip(at):
        return ours is not None and not ours[row(at)]

    def say(at, message):
        problems.append(f"{name}:{first + row(at)}: {message}")

    def check_mark(source, at):
        mark = MARK_ID.match(source, at)
        if not mark:
            return say(at, 'pool: GXB_POOL needs the ledger id as plain text: GXB_POOL("audio", bytes)')
        line = by_id.get(mark[1])
        if line is None:
            return say(at, f"pool: {mark[1]} is not in port/ledger.toml. Add a line with an owner and a budget, "
                           "and lower another line")
        if line["kind"] not in ("pool", "stack"):
            return say(at, f"pool: {mark[1]} is a {line['kind']} line, not a pool or a stack. "
                           "Add a child line for this")
        size = constant(source[mark.end():close_paren(source, source.index("(", at))])
        if size == 0:
            say(at, f"pool: {mark[1]} asks for 0 bytes, which means a default size. State the real size")
        elif size is not None and size > line.budget:
            say(at, f"pool: {mark[1]} asks for {kib(size)}, its budget is {line['budget_kib']} KiB")

    for mark in MARK.finditer(code):
        if not skip(mark.start()) and not re.search(r"#\s*(define|undef|ifn?def)\s+$", code[:mark.start()][-40:]):
            check_mark(marked, mark.start())

    calls = [(m.start(), close_paren(code, m.end() - 1), m[1]) for m in CALL.finditer(code)
             if not declares(code, m.start())]
    calls += [(m.start(), m.end(), "std::" + m[1]) for m in STD_THREAD.finditer(code)]
    for at, end, call in sorted(calls):
        if skip(at):
            continue
        # A mark counts inside the call, on its rows, or on the row above, unless it belongs to another call.
        others = [(a, b) for a, b, _ in calls if a != at and not a <= at < b]
        above = row(at) - 1
        low = starts[row(at) if above < 0 or any(row(a) <= above <= row(b) for a, b in others) else above]
        high = starts[row(end) + 1] if row(end) + 1 < len(starts) else len(text)
        if EXCUSE.search(text, low, high):
            continue
        if call.startswith("std::"):
            say(at, f"thread: {call} can't state its stack size, and CreateFile crashes on it. Use CreateThread")
            continue
        marks = [m for m in MARK_ID.finditer(text, low, high) if not any(a < m.start() < b for a, b in others)]
        if not marks:
            say(at, f'unlisted: {call} without a ledger line. Pass its size as GXB_POOL("id", bytes), write that in a '
                    "comment on the line above, or explain with // GXB_NOT_A_POOL: why")
        for mark in marks:
            kind = by_id.get(mark[1], {}).get("kind")
            if code[mark.start()] == " ":  # in a comment, so not checked yet
                check_mark(text, mark.start())
            if kind in ("pool", "stack") and (kind == "stack") != (call in THREADS):
                say(at, f"pool: {mark[1]} is a {kind} line, but {call} makes a "
                        f"{'thread' if call in THREADS else 'pool'}")
    return problems


def scan_patch(text, by_id, name):
    """Only what our patches add. Petari's own lines are there to make sense of a call that spans several."""
    problems, rows, number = [], text.split("\n"), 0
    while number < len(rows):
        hunk = re.match(r"@@ -\d+(?:,(\d+))? \+\d+(?:,(\d+))? @@", rows[number])
        number += 1
        if not hunk:
            continue
        old, new = int(hunk[1] or 1), int(hunk[2] or 1)
        first, body, ours = number + 1, [], []
        while number < len(rows) and (old > 0 or new > 0):
            sign, content = rows[number][:1], rows[number][1:]
            old -= sign in (" ", "-", "")
            new -= sign in (" ", "+", "")
            body.append("" if sign in ("-", "\\") else content)
            ours.append(sign == "+")
            number += 1
        problems += scan_text("\n".join(body), by_id, name, first, ours)
    return problems


def check_source(repo, lines):
    by_id, problems = {line["id"]: line for line in lines}, []
    # src/host is the Linux build; its memory isn't the Xbox's.
    files = [p for folder in ("src", "include/gxb") for p in (repo / folder).rglob("*")
             if p.suffix.lower() in SOURCE and p.relative_to(repo).parts[:2] != ("src", "host")]
    files += (repo / "port" / "patches").rglob("*.patch")
    for path in sorted(p for p in files if p.is_file()):
        text = path.read_bytes().decode("utf-8", "replace").replace("\r\n", "\n")
        scan = scan_patch if path.suffix == ".patch" else scan_text
        problems += scan(text, by_id, path.relative_to(repo).as_posix())
    return problems


# ---- The console's log ---------------------------------------------------------------------------------------------

POOL_ROW = re.compile(r"\[mem\] id=(\S+) size=(\d+) used=(\d+) peak=(\d+) scene=(\S+)\s*")
CHANGE_ROW = re.compile(r"\[mem\] change=(\d+) freed=(\d+) kept=(\d+) scene=(\S+)\s*")


class Log:
    def __init__(self, text):
        self.pools = {}    # id: {"size", "peak": largest seen, "scene": where the peak was}
        self.reports = []  # {id: size in bytes, "free": bytes in use on the whole machine}, one per report
        self.runs = [[]]   # [(change, kept, scene)] for each boot
        self.broken = 0
        for row in text.splitlines():
            at = row.find("[mem] ")
            if at < 0:
                continue
            pool, change = POOL_ROW.fullmatch(row, at), CHANGE_ROW.fullmatch(row, at)
            if pool:
                name, size, used, peak, scene = pool[1], int(pool[2]), int(pool[3]), int(pool[4]), pool[5]
                # Each report ends with id=free, so one cut off by a crash has none and isn't added up.
                if not self.reports or "free" in self.reports[-1]:
                    self.reports.append({})
                self.reports[-1][name] = used if name == "free" else size
                best = self.pools.setdefault(name, {"size": 0, "peak": -1, "scene": scene})
                best["size"] = max(best["size"], size)
                if max(used, peak) > best["peak"]:
                    best["peak"], best["scene"] = max(used, peak), scene
            elif change:
                number = int(change[1])
                if self.runs[-1] and number <= self.runs[-1][-1][0]:
                    self.runs.append([])
                self.runs[-1].append((number, int(change[3]), change[4]))
            else:
                self.broken += 1
        if not self.pools:
            raise LedgerError("the log has no [mem] id= lines. Is it from a build that calls gxb_mem_report()?")


def load_log(path):
    try:
        return Log(path.read_bytes().decode("utf-8", "replace"))
    except OSError as error:
        raise LedgerError(f"can't read {path}: {error}")


def lowest_free(log):
    seen = log.pools.get("free")
    return None if seen is None else seen["size"] - seen["peak"]


def unexplained(lines, sizes):
    """(bytes in use that no logged line accounts for, KiB of budget for lines that weren't logged)"""
    def logged(line):
        inside = [logged(child) for child in lines if child.parent == line["id"]]
        return max(sizes.get(line["id"], 0), sum(inside))

    known, allowed = 0, 0
    for line in lines:
        if not line.parent and line["kind"] != "free":
            size = logged(line)
            known += size
            allowed += 0 if size else line["budget_kib"]
    return sizes["free"] - known, allowed


def compare(lines, log):
    """(problems, notes)"""
    problems, notes = [], []
    by_id = {line["id"]: line for line in lines}
    for name, seen in log.pools.items():
        line = by_id.get(name)
        if line is None:
            problems.append(f"unknown: {name} ({kib(seen['size'])}) is not in the ledger")
        elif line["kind"] in ("static", "group", "system"):
            problems.append(f"unknown: {name} is a {line['kind']} line, which the console should not log")
        elif line["kind"] != "free":
            peak, where = seen["peak"], f"in {seen['scene']}"
            if peak > line.budget:
                problems.append(f"over: {name} peaked at {kib(peak)} {where}, its budget is {line['budget_kib']} KiB")
            elif seen["size"] > line.budget:
                problems.append(f"over: {name} is {kib(seen['size'])} big, its budget is {line['budget_kib']} KiB")
            elif not line.fits(peak):
                problems.append(f"tight: {name} peaked at {kib(peak)} {where}; plus 10% that is over its "
                                f"{line['budget_kib']} KiB")
            elif line["basis"] != "fixed" and line["kind"] != "image":
                spare = line["budget_kib"] - -(-peak * 11 // (10 * KIB))
                if spare >= WASTE_KIB and peak * 2 < line.budget:
                    notes.append(f"wasteful: {name} peaked at {kib(peak)} {where} of {line['budget_kib']} KiB. "
                                 f"{spare} KiB could go to another line")
    for line in lines:
        if line["id"] not in log.pools and line["kind"] in ("image", "stack", "pool") \
                and not any(name.startswith(line["id"] + ".") for name in log.pools):
            notes.append(f"never seen: {line['id']} is in the ledger, but not in this log")

    if "free" not in log.pools:
        problems.append("free: the log has no id=free line, so free memory can't be checked")
    else:
        if lowest_free(log) < FREE_GATE_KIB * KIB:
            problems.append(f"free: only {kib(lowest_free(log))} left in {log.pools['free']['scene']}; "
                            f"the gate is {FREE_GATE_KIB} KiB")
        worst = max((unexplained(lines, sizes) for sizes in log.reports if "free" in sizes),
                    key=lambda pair: pair[0] - pair[1] * KIB)
        text = (f"{kib(worst[0])} in use belongs to no logged line; "
                f"the lines not logged have {worst[1]} KiB between them")
        if worst[0] > worst[1] * KIB:
            problems.append(f"unlisted: {text}. Something is missing from the ledger or from gxb_mem_report()")
        else:
            notes.append(f"kernel: {text}")

    for run in log.runs:
        # The first change also frees what only booting needed. After it, kept must come back to the same number.
        kept = [size for _, size, _ in run[1:]]
        if len(kept) < 4:
            notes.append(f"kept: only {len(run)} scene changes, too few to see a leak")
            continue
        half = len(kept) // 2
        before, after = min(kept[:half]), min(kept[half:])
        if after > before:
            problems.append(f"kept: memory kept after a scene change grew by {kib(after - before)} over {len(run)} "
                            f"changes, from {kib(before)} to {kib(after)}. That is a leak")
    if log.broken:
        notes.append(f"{log.broken} [mem] lines could not be read (a log cut off by a crash has one)")
    return problems, notes


def with_peaks(text, lines, log, log_name, replace):
    """The ledger's text with new peaks, everything else untouched, and what changed."""
    rows, edits, changed = text.split("\n"), [], []
    for line in lines:
        seen = log.pools.get(line["id"])
        if seen is None:
            continue
        key, value = ("low_bytes", lowest_free(log)) if line["kind"] == "free" else ("peak_bytes", seen["peak"])
        old = line.get(key)
        better = old is None or (value < old if key == "low_bytes" else value > old)
        if value == old or not (better or replace):
            continue
        changed.append(f"{line['id']}: {'-' if old is None else kib(old)} -> {kib(value)}")
        where = re.sub(r'["\\\x00-\x1f\x7f]', "?", f"{log_name}, {seen['scene']}")
        last = max(line.key_at.values())
        for name, entry in ((key, str(value)), ("peak_where", f'"{where}"')):
            edits.append((line.key_at.get(name), last, name, entry))
    # From the bottom up, so the row numbers above stay right.
    for at, last, name, entry in sorted(edits, key=lambda e: (e[0] or e[1], e[0] is not None, e[2]), reverse=True):
        if at is None:
            end = "\r" if rows[last - 1].endswith("\r") else ""
            rows.insert(last, f"{name} = {entry}{end}")
        else:
            rows[at - 1] = re.sub(r'=[ \t]*("[^"]*"|[0-9]+)', lambda _: f"= {entry}", rows[at - 1], count=1)
    return "\n".join(rows), changed


# ---- Commands ------------------------------------------------------------------------------------------------------

def finish(title, problems, notes=()):
    for note in notes:
        print(f"note: {note}")
    for problem in problems:
        print(f"FAIL {problem}")
    print(f"{title}: {f'{len(problems)} problems' if problems else 'OK'}")
    return 1 if problems else 0


def read(path):
    try:
        return path.read_bytes()
    except OSError:
        raise LedgerError(f"can't read {path}. Run tools/build.py first, or pass --no-build to check only the "
                          "ledger and the source")


def budgets_text(lines):
    """What src/sdk/mem/budgets.inc has to be: the budgets as the program sees them."""
    ids = [line["id"] for line in lines]
    rows = [f'GXB_MEM_LINE("{line["id"]}", "{line["kind"]}", {line["budget_kib"]}, {ids.index(line.parent) if line.parent else -1})'
            for line in lines]
    return "// Written by `python3 tools/ledger.py budgets` from port/ledger.toml: id, kind, KiB, the line it is in.\n" + "\n".join(rows) + "\n"


def check_budgets(repo, lines):
    """The program goes by its own copy, so a changed ledger does nothing until that is written again."""
    copy = repo / BUDGETS
    if not copy.exists() or copy.read_text(encoding="utf-8") == budgets_text(lines):
        return []
    return [f"budgets: {BUDGETS} isn't what port/ledger.toml says, and the program goes by it. Run: python3 tools/ledger.py budgets"]


def cmd_budgets(args):
    (args.repo / BUDGETS).write_text(budgets_text(load(args.ledger)), encoding="utf-8", newline="\n")
    print(f"wrote {BUDGETS}")
    return 0


def cmd_check(args):
    lines = load(args.ledger)
    tasks = args.repo / "docs" / "tasks.md"
    cards = set(re.findall(r"\*\*([A-Z][0-9]{2})\*\*", tasks.read_text(encoding="utf-8"))) if tasks.exists() else None
    problems, notes = check_ledger(lines, cards), []
    problems += check_source(args.repo, lines) + check_budgets(args.repo, lines)
    total = sum(line["budget_kib"] for line in lines if not line.parent)
    title = f"ledger: {total} of {TOTAL_KIB} KiB"
    if args.no_build:
        notes.append("the XBE and its map were not checked (--no-build)")
    else:
        image, more = check_xbe(read(args.xbe), lines)
        problems += more
        more, notes = check_map(read(args.map).decode("utf-8", "replace"), lines)
        problems += more
        title += f", XBE {kib(image)}"
    return finish(title, problems, notes)


def cmd_show(args):
    lines = load(args.ledger)
    ids = max(len(line["id"]) + 2 * line["id"].count(".") for line in lines)
    print(f"{'id':{ids}}  owner  kind    KiB    peak KiB  basis     what")
    tops = [line for line in lines if not line.parent]
    # Children right under their parent, wherever they are in the file.
    order = {line["id"]: number for number, line in enumerate(lines)}
    paths = {line["id"]: [order.get(".".join(line["id"].split(".")[:n + 1]), len(lines))
                          for n in range(line["id"].count(".") + 1)] for line in lines}
    for line in sorted(lines, key=lambda line: paths[line["id"]]):
        name = "  " * line["id"].count(".") + line["id"]
        peak = line.get("peak_bytes")
        shown = "-" if peak is None else f"{peak / KIB:.1f}"
        print(f"{name:{ids}}  {line['owner']:5}  {line['kind']:6}  {line['budget_kib']:5}  {shown:>8}  "
              f"{line['basis']:8}  {line['what']}")
    total = sum(line["budget_kib"] for line in tops)
    print(f"total {total} of {TOTAL_KIB} KiB ({total / KIB:.1f} MB), {TOTAL_KIB - total} KiB not given out")
    return 0


def cmd_report(args):
    log = load_log(args.log)
    return finish(f"report: {len(log.pools)} lines logged", *compare(load(args.ledger), log))


def cmd_peaks(args):
    log, lines = load_log(args.log), load(args.ledger)
    allowed = {line["id"] for line in lines if line["kind"] in ("image", "stack", "pool", "free")}
    unknown = sorted(set(log.pools) - allowed)
    if unknown:
        return finish("peaks: nothing written", [f"unknown: {name} is not a pool or a stack in the ledger. Add a line "
                                                 "for it first" for name in unknown])
    text, changed = with_peaks(args.ledger.read_bytes().decode("utf-8"), lines, log, args.log.name, args.replace)
    broken = check_ledger(parse(text, args.ledger.name))
    if changed:
        args.ledger.write_bytes(text.encode("utf-8"))
    for change in changed:
        print(change)
    print(f"peaks: {len(changed)} written")
    # The peaks are facts, so they are written even when they show that a budget is too small.
    return finish("ledger", broken)


def main(argv=None):
    parser = argparse.ArgumentParser(description="Memory ledger: who owns every byte of the 64 MB.")
    parser.add_argument("--ledger", type=Path, help="default: port/ledger.toml")
    parser.add_argument("--repo", type=Path, default=REPO, help=argparse.SUPPRESS)
    commands = parser.add_subparsers(dest="command", required=True)
    check = commands.add_parser("check", help="fail if a rule in docs/memory.md is broken")
    check.add_argument("--xbe", type=Path, help="default: build-xbox/default.xbe")
    check.add_argument("--map", type=Path, help="default: build-xbox/default.map")
    check.add_argument("--no-build", action="store_true", help="check only the ledger and the source")
    commands.add_parser("budgets", help=f"write {BUDGETS}")
    commands.add_parser("show", help="print the ledger as a table")
    report = commands.add_parser("report", help="compare a console log with the ledger")
    peaks = commands.add_parser("peaks", help="write a console log's peaks into the ledger")
    peaks.add_argument("--replace", action="store_true", help="also lower peaks that this log doesn't reach")
    for command in (report, peaks):
        command.add_argument("log", type=Path)
    args = parser.parse_args(argv)
    args.ledger = args.ledger or args.repo / "port" / "ledger.toml"
    if args.command == "check":
        args.xbe = args.xbe or args.repo / "build-xbox" / "default.xbe"
        args.map = args.map or args.repo / "build-xbox" / "default.map"
    try:
        return {"check": cmd_check, "budgets": cmd_budgets, "show": cmd_show, "report": cmd_report, "peaks": cmd_peaks}[args.command](args)
    except LedgerError as error:
        print(f"ledger: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
