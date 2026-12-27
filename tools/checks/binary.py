"""Checks on the build in build-xbox/: the EXE the linker wrote, its map file, and the XBE made from it.

Instructions come from the pinned llvm-objdump. The map file says which library or object every address came from,
and the libraries' own headers say which of their sections hold code, so data mixed into a code section isn't decoded.
"""
import bisect
import re
import struct
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path

import common
from common import Finding, ListError, NotRun

IMAGE_BUDGET = 7_864_320  # 7.5 MB, docs/memory.md
PAGE = 4096
CODE = 0x20  # IMAGE_SCN_CNT_CODE
EXECUTE = 0x20000000
READ, WRITE, DISCARDABLE = 0x40000000, 0x80000000, 0x02000000


def page_up(size):
    return (size + PAGE - 1) & -PAGE


# --- reading files ---------------------------------------------------------------------------------

def cstring(data):
    return data.split(b"\0", 1)[0].decode("latin-1")


def coff_sections(data, at, count, strings):
    """(name, virtual size, RVA, raw size, raw offset, flags) for each section header."""
    for i in range(count):
        head = data[at + 40 * i:at + 40 * i + 40]
        name = cstring(head[:8])
        if name.startswith("/") and name[1:].isdigit():
            name = cstring(data[strings + int(name[1:]):strings + int(name[1:]) + 4096])
        yield (name, *struct.unpack_from("<4I", head, 8), struct.unpack_from("<I", head, 36)[0])


@dataclass
class Exe:
    data: bytes
    base: int = 0
    sections: list = field(default_factory=list)

    def __post_init__(self):
        pe = struct.unpack_from("<I", self.data, 0x3C)[0]
        if self.data[:2] != b"MZ" or self.data[pe:pe + 4] != b"PE\0\0":
            raise ValueError("not a PE file")
        count, _, symbols, symbol_count, optional = struct.unpack_from("<HIIIH", self.data, pe + 6)
        self.base = struct.unpack_from("<I", self.data, pe + 24 + 28)[0]
        self.sections = list(coff_sections(self.data, pe + 24 + optional, count, symbols + 18 * symbol_count))

    def read(self, address, size):
        for _, _, rva, raw_size, raw, _ in self.sections:
            offset = address - self.base - rva
            if 0 <= offset <= raw_size - size:
                return self.data[raw + offset:raw + offset + size]
        return b"\xff" * size


@dataclass
class Xbe:
    data: bytes

    def __post_init__(self):
        if self.data[:4] != b"XBEH":
            raise ValueError("not an XBE file")
        self.base, self.header_size, self.image_size = struct.unpack_from("<3I", self.data, 0x104)
        count, table, self.flags = struct.unpack_from("<3I", self.data, 0x11C)
        self.sections = []  # name, flags, address, size, raw offset, raw size
        for i in range(count):
            flags, address, size, raw, raw_size, name = struct.unpack_from("<6I", self.data, table - self.base + 56 * i)
            self.sections.append((cstring(self.data[name - self.base:name - self.base + 64]), flags, address, size, raw, raw_size))

    def loaded(self):
        """Bytes in memory at start: the header and every section with the preload flag (2), in whole pages."""
        return page_up(self.header_size) + sum(page_up(size) for _, flags, _, size, _, _ in self.sections if flags & 2)


def archive_members(path):
    """(name, object file) for each member of a static library."""
    data = path.read_bytes()
    if data[:8] != b"!<arch>\n":
        raise ValueError(f"{path.name} is not a static library")
    at, long_names = 8, b""
    while at + 60 <= len(data):
        name, size = data[at:at + 16].decode("latin-1").rstrip(), int(data[at + 48:at + 58])
        body = data[at + 60:at + 60 + size]
        at += 60 + size + (size & 1)
        if name == "//":
            long_names = body
        elif name not in ("/", "/<XFGHASHMAP>/"):
            if name.startswith("/"):
                start = int(name[1:])
                name = re.split(rb"/?\n|\0", long_names[start:], maxsplit=1)[0].decode("latin-1")
            yield name.rstrip("/"), body


def object_sections(data):
    if len(data) < 20:
        return
    if data[:4] == b"\0\0\xff\xff" and struct.unpack_from("<H", data, 4)[0] >= 2:  # bigobj
        count, symbols, symbol_count = struct.unpack_from("<3I", data, 44)
        yield from coff_sections(data, 56, count, symbols + 20 * symbol_count)
    elif data[:2] == b"\x4c\x01":
        count, _, symbols, symbol_count, optional = struct.unpack_from("<HIIIH", data, 2)
        yield from coff_sections(data, 20 + optional, count, symbols + 18 * symbol_count)


@dataclass
class Libraries:
    """What the pinned SDK and compiler libraries contain, to tell their code from ours."""
    members: dict = field(default_factory=dict)  # member name -> library name
    data_sections: set = field(default_factory=set)  # (member name, section name) that hold no code

    @classmethod
    def read(cls, paths):
        self = cls()
        for path in paths:
            for member, body in archive_members(path):
                self.members.setdefault(member, path.name)
                for name, *_, flags in object_sections(body):
                    if not flags & (CODE | EXECUTE):
                        self.data_sections.add((member, name.replace("\x01", "")))
        return self


@dataclass
class Piece:
    """One input section in the linked image."""
    start: int  # RVA
    size: int
    file: str
    section: str
    symbols: list = field(default_factory=list)  # (RVA, name)


PIECE = re.compile(r"([0-9a-f]{8}) ([0-9a-f]{8}) +\d+ {9}(\S.*):\((.*)\)$")
SYMBOL = re.compile(r"([0-9a-f]{8}) [0-9a-f]{8} +0 {17}(\S.*)$")


def read_map(text):
    if not text.startswith("Address  Size     Align Out     In      Symbol"):
        raise ValueError("not a map file from the pinned linker")
    pieces = []
    for line in text.splitlines():
        match = PIECE.match(line)
        if match:
            pieces.append(Piece(int(match[1], 16), int(match[2], 16), match[3], match[4].replace("\x01", "")))
        elif pieces:
            match = SYMBOL.match(line)
            if match:
                pieces[-1].symbols.append((int(match[1], 16), match[2]))
    return pieces


# --- the build -------------------------------------------------------------------------------------

def tools_dir():
    sys.path.insert(0, str(common.HERE.parent))
    import setup
    return setup, setup.load_pins()


def tool(name):
    setup, pins = tools_dir()
    path = setup.tool_dir(pins, "llvm") / "bin" / (name + (".exe" if sys.platform == "win32" else ""))
    if not path.exists():
        raise NotRun("the pinned toolchain isn't installed. Run 'python3 tools/setup.py'")
    return path


def library_paths():
    """The libraries we may link. Release versions, then the debug and profile ones."""
    setup, pins = tools_dir()
    sdk, llvm = setup.tool_dir(pins, "sdk") / "lib", setup.tool_dir(pins, "llvm") / "lib"
    paths = sorted(sdk.glob("*.lib"), key=lambda p: (p.stem.endswith(("d", "i")), p.name)) + sorted(llvm.glob("clang/*/lib/windows/*.a"))
    if not paths:
        raise NotRun("the pinned SDK isn't installed. Run 'python3 tools/setup.py'")
    return paths


@dataclass
class Instruction:
    address: int
    raw: bytes
    text: str     # without prefixes, one space between words


LINE = re.compile(r"\s*([0-9a-f]+):((?: [0-9a-f]{2})+)\s+(.*)")
PREFIXES = {"lock", "rep", "repe", "repz", "repne", "repnz", "data16", "addr16", "cs", "ds", "es", "fs", "gs", "ss"}


def parse_line(line):
    match = LINE.match(line)
    if not match:
        return None
    words = match[3].split()
    while len(words) > 1 and words[0] in PREFIXES:
        words.pop(0)
    return Instruction(int(match[1], 16), bytes.fromhex(match[2]), " ".join(words))


def disassemble(path):
    process = subprocess.Popen([str(tool("llvm-objdump")), "-d", str(path)], stdout=subprocess.PIPE, text=True,
                               encoding="utf-8", errors="replace")
    with process:
        for line in process.stdout:
            instruction = parse_line(line)
            if instruction:
                yield instruction
    if process.returncode:
        raise ValueError(f"llvm-objdump could not read {path.name}")


class Build:
    """Everything the checks need, read once. Tests make one from parts."""

    def __init__(self, folder):
        self.folder = Path(folder)
        self._cache = {}

    def _once(self, name, make):
        if name not in self._cache:
            self._cache[name] = make()
        return self._cache[name]

    def _file(self, pattern):
        found = sorted(self.folder.glob(pattern))
        if not found:
            raise NotRun(f"no {pattern} in {self.folder}. Run 'python3 tools/build.py'")
        if len(found) > 1:
            raise ValueError(f"more than one {pattern} in {self.folder}")
        return found[0]

    @property
    def xbe(self):
        return self._once("xbe", lambda: Xbe(self._file("default.xbe").read_bytes()))

    @property
    def exe(self):
        return self._once("exe", lambda: Exe(self._file("*.exe").read_bytes()))

    @property
    def pieces(self):
        return self._once("map", lambda: read_map(self._file("default.map").read_text("utf-8", "replace")))

    @property
    def libraries(self):
        return self._once("libraries", lambda: Libraries.read(library_paths()))

    @property
    def scan(self):
        return self._once("scan", lambda: scan(disassemble(self._file("*.exe")), Attribution(self.exe, self.pieces, self.libraries)))


class Attribution:
    """Which library or object, and which function, an address belongs to."""

    def __init__(self, exe, pieces, libraries):
        self.exe, self.libraries = exe, libraries
        self.pieces = sorted((p for p in pieces if p.size), key=lambda p: p.start)
        self.starts = [p.start for p in self.pieces]
        self.code = [(exe.base + s[2], exe.base + s[2] + s[1]) for s in exe.sections if s[5] & (CODE | EXECUTE)]

    def library(self, piece):
        return self.libraries.members.get(piece.file) if piece else None

    def find(self, address):
        rva = address - self.exe.base
        i = bisect.bisect_right(self.starts, rva) - 1
        piece = self.pieces[i] if i >= 0 else None
        return piece if piece and rva < piece.start + piece.size else None

    def is_data(self, piece):
        """Only for libraries: anything of ours inside a code section has to be code."""
        return bool(piece) and (piece.file, piece.section) in self.libraries.data_sections

    def name(self, piece, address):
        """library:function. Unknown addresses count as ours, so nothing escapes by being unknown."""
        if not piece:
            return "ours:?"
        before = [name for rva, name in piece.symbols if rva <= address - self.exe.base]
        # The map spells C++ names out, with spaces; allow.txt separates its columns by them.
        return f"{self.library(piece) or 'ours'}:{before[-1] if before else piece.section}".replace(" ", "")

    def in_code(self, address):
        return any(start <= address < end for start, end in self.code)


# --- instructions ----------------------------------------------------------------------------------

def _all(pattern):
    """'add{ps,ss}' to {'addps', 'addss'}"""
    out = set()
    for word in pattern.split():
        match = re.fullmatch(r"([^{]*)\{(.*)\}", word)
        out.update(match[1] + end for end in match[2].split(",")) if match else out.add(word)
    return out


# Everything a Pentium III can do with an XMM register. A list of what is allowed, so instructions nobody thought of fail.
SSE1_XMM = _all("""add{ps,ss} sub{ps,ss} mul{ps,ss} div{ps,ss} sqrt{ps,ss} rcp{ps,ss} rsqrt{ps,ss} min{ps,ss} max{ps,ss}
 mova{ps} movu{ps} mov{ss,lps,hps,hlps,lhps,mskps,ntps} and{ps,nps} orps xorps shufps unpck{lps,hps} comiss ucomiss cmp{ps,ss}
 cvtpi2ps cvtps2pi cvttps2pi cvtsi2ss{,l} cvtss2si{,l} cvttss2si{,l}""")
SSE1_XMM |= {f"cmp{c}{t}" for c in "eq lt le unord neq nlt nle ord".split() for t in ("ps", "ss")}
# MMX, and the integer instructions SSE1 added for MMX registers.
MMX = _all("""mov{d,q} packss{wb,dw} packuswb padd{b,w,d,sb,sw,usb,usw} psub{b,w,d,sb,sw,usb,usw} pand pandn por pxor
 pcmpeq{b,w,d} pcmpgt{b,w,d} pmaddwd pmulhw pmullw psll{w,d,q} psra{w,d} psrl{w,d,q} punpckl{bw,wd,dq} punpckh{bw,wd,dq}
 pavg{b,w} pextrw pinsrw pmax{sw,ub} pmin{sw,ub} pmovmskb pmulhuw psadbw pshufw maskmovq movntq""")
# Newer instructions without an XMM or MMX register. Not here: tzcnt, because clang writes bsf that way ("rep bsf") for every
# CPU where the result is the same, and an old one ignores the prefix. lzcnt has the same trick but another result than bsr.
NEWER = re.compile(r"""(lfence|mfence|clflush(opt)?|clwb|movnti[lq]?|fisttp(s|l|ll|q)?|monitorx?|mwaitx?|crc32[bwlq]?|(popcnt|lzcnt)[wlq]?
 |rdtscp|rdpid|movbe[wlq]?|andn[lq]?|(bextr|blsi|blsr|blsmsk|bzhi|pdep|pext|mulx|rorx|sarx|shlx|shrx|adcx|adox|rdrand|rdseed)[wlq]?
 |xgetbv|xsetbv|xsave\w*|xrstor\w*|fxsave64|prefetchwt?1?|femms|syscall|sysret[lq]?|vzero\w+|cmpxchg16b)""", re.X)


def newer_than_sse1(text):
    """Why a Pentium III can't run this instruction, or None."""
    name, _, operands = text.partition(" ")
    if "%xmm" in operands:
        if name not in SSE1_XMM:
            return "needs SSE2 or newer"
    elif "%mm" in operands:
        if name not in MMX and name not in SSE1_XMM:
            return "needs SSE2 or newer"
    elif re.search(r"%[yz]mm|%k[0-7]", operands):
        return "needs AVX"
    elif NEWER.fullmatch(name):
        return "is newer than the Pentium III"
    return None


@dataclass
class Scan:
    newer: list = field(default_factory=list)      # (address, library:function, text, why)
    rdtsc: list = field(default_factory=list)
    nowhere: list = field(default_factory=list)
    forever: list = field(default_factory=list)
    count: int = 0


TABLE = re.compile(r"\b0x([0-9a-f]+)\(,%e[a-z]{2},4\)")


def jump_table(exe, piece, address):
    """The addresses a jump table covers: words that point into the function's own section."""
    low, high = exe.base + piece.start, exe.base + piece.start + piece.size
    end = address
    while end + 4 <= high and low <= struct.unpack("<I", exe.read(end, 4))[0] < high:
        end += 4
    return address, end


BRANCH = re.compile(r"(?:calll?|jmpl?|j[a-z]{1,3}) 0x([0-9a-f]+)")


JUMP = re.compile(r"j([a-z]{1,3}) 0x([0-9a-f]+)")
# What gives the same again when it is done again, if it only has registers and constants. Everything else may count or read something.
SAME_AGAIN = re.compile(r"(mov[a-z]*|cmov[a-z]+|set[a-z]+|cmp[bwl]|test[bwl]|and[bwl]|or[bwl]|u?comiss|nop[wl]?|pause) ?(.*)")
ZERO = re.compile(r"xor(?:[bwl]|ps) (%\w+), \1")
LONGEST_LOOP = 400  # bytes


def loops_forever(function):
    """The jumps back in a function that can be reached again from where they go without a call, memory, or anything that counts."""
    at = {one.address: i for i, one in enumerate(function)}
    for one in function:
        back = JUMP.match(one.text)
        if not back or not 0 <= one.address - int(back[2], 16) <= LONGEST_LOOP:
            continue
        ways, seen = [int(back[2], 16)], set()
        while ways:
            address = ways.pop()
            i = at.get(address)
            if i is None or address in seen:
                continue
            seen.add(address)
            text = function[i].text.partition("#")[0].strip()
            if address == one.address:
                yield one
                break
            jump = JUMP.match(text)
            if jump:
                ways.append(int(jump[2], 16))
                if jump[1] == "mp":
                    continue
            elif not ZERO.fullmatch(text):
                same = SAME_AGAIN.fullmatch(text)
                if not same or not same[1].startswith("nop") and re.search(r"\(|:|(?<![$\w])-?0x|(?<![$\w])\d", same[2]):
                    continue
            if i + 1 < len(function):
                ways.append(function[i + 1].address)


def scan(instructions, where):
    result, tables, function = Scan(), [], []
    piece, start, end, skip = None, 0, 0, False

    def ended():
        result.forever += [(one.address, where.name(piece, one.address), one.text) for one in loops_forever(function)]
        function.clear()

    for one in instructions:
        if not start <= one.address < end:
            ended()
            piece = where.find(one.address)
            start = where.exe.base + piece.start if piece else one.address
            end = start + piece.size if piece else one.address + 1
            skip = where.is_data(piece)
        if skip:
            continue
        result.count += 1
        function.append(one)
        text = one.text
        if ",4)" in text and piece:
            table = TABLE.search(text)
            if table and start <= int(table[1], 16) < end:
                tables.append(jump_table(where.exe, piece, int(table[1], 16)))
        library = where.library(piece)
        why = None
        if "<unknown>" in text:
            # RXDK's hand-written assembly may hold tables; ours comes from clang, which puts them in .rdata.
            why = None if library else "can't be decoded (data in a code section, or a newer instruction)"
        elif "mm" in text or NEWER.match(text):
            why = newer_than_sse1(text)
        if why:
            result.newer.append((one.address, where.name(piece, one.address), text, why))
        elif text.startswith("rdtsc") or text.startswith("rdpmc"):
            result.rdtsc.append((one.address, where.name(piece, one.address), text))
        elif not library:
            branch = BRANCH.match(text)
            if branch and not where.in_code(int(branch[1], 16)):
                result.nowhere.append((one.address, where.name(piece, one.address), text))
    ended()
    # Clang puts the jump table of an inline or template function right behind it, in the code section.
    for name in ("newer", "rdtsc", "nowhere", "forever"):
        setattr(result, name, [f for f in getattr(result, name) if not any(low <= f[0] < high for low, high in tables)])
    return result


# --- checks ----------------------------------------------------------------------------------------

def check_cpu(build):
    """instructions a Pentium III doesn't have"""
    for address, name, text, why in build.scan.newer:
        yield Finding("cpu", f"0x{address:08x} {name}", f"'{text}' {why}",
                      "compile with -march=pentium3 and use no newer intrinsics or assembly", name)
    if not build.scan.count:
        yield Finding("cpu", "the EXE", "no code was found to check", "the build or this check is broken", "")


def check_clock(build):
    """cycle counters in the image, and RXDK's QueryPerformanceCounter"""
    for address, name, text in build.scan.rdtsc:
        yield Finding("rdtsc", f"0x{address:08x} {name}", f"'{text}' reads the CPU's cycle counter",
                      "use gxb_time_ns(). In a library: find out what it does on a faster CPU before allowing it", name)
    where = Attribution(build.exe, build.pieces, build.libraries)
    for piece in where.pieces:
        library = where.library(piece)
        for name in sorted({n for _, n in piece.symbols if library and re.fullmatch(r"_QueryPerformance(Counter|Frequency)@4", n)}):
            yield Finding("rxdkclock", f"0x{build.exe.base + piece.start:08x} {library}:{name}",
                          "RXDK's version is linked, which counts CPU cycles and assumes 733 MHz",
                          "link our own (card S02, docs/boot-safety.md)", f"{library}:{name}")


def check_forever(build):
    """loops that nothing can end: they read no memory, call nothing and count nothing"""
    # What an interrupt or another thread changes is read only once if the compiler doesn't know that somebody else writes it. The game waited so for
    # the next picture to be shown, and hung when it had to wait at all.
    for address, name, text in build.scan.forever:
        yield Finding("forever", f"0x{address:08x} {name}", f"'{text}' goes back, and nothing in between reads memory",
                      "wait with a function of the system's in the loop (VIWaitForRetrace(), OSSleepTicks()), or read a volatile", name)


def check_unwind(build):
    """.eh_frame sections"""
    fix = "build with -fno-exceptions -fno-rtti -fno-asynchronous-unwind-tables, and don't link libcpp.lib"
    where = Attribution(build.exe, build.pieces, build.libraries)
    sizes = {}
    for piece in where.pieces:
        if piece.section.startswith(".eh_fram"):
            file = re.split(r"[\\/]", piece.file)[-1]
            name = f"{where.library(piece) or 'ours'}:{file}"
            sizes[name] = sizes.get(name, 0) + piece.size
    for name, size in sorted(sizes.items(), key=lambda item: -item[1]):
        yield Finding("unwind", name, f"{size} bytes of .eh_frame", fix, name)
    for kind, sections in (("EXE", build.exe.sections), ("XBE", build.xbe.sections)):
        for section in sections:
            if section[0].startswith(".eh_fram") and not sizes:
                yield Finding("unwind", kind, f"has a section named {section[0]}", fix, kind)


def check_size(build):
    """the XBE's size in memory"""
    xbe = build.xbe
    total = xbe.loaded()
    if total > IMAGE_BUDGET:
        biggest = ", ".join(f"{name} {size}" for name, _, _, size, _, _ in sorted(xbe.sections, key=lambda s: -s[3])[:4])
        yield Finding("size", "default.xbe", f"{total} bytes in memory, {total - IMAGE_BUDGET} over the {IMAGE_BUDGET} budget "
                      f"(biggest sections: {biggest})", "make code or data smaller; the budget is in docs/memory.md", "default.xbe")


def check_limit64(build):
    """the XBE's 64 MB flag, and that the XBE matches the EXE"""
    if not build.xbe.flags & 4:
        yield Finding("limit64", "default.xbe", "the 64 MB flag is not set", "pass /LIMITMEM to imagebld", "default.xbe")
    # Every other check trusts this: they look at the EXE, the console runs the XBE.
    code = {address: raw for _, _, address, _, raw, _ in build.xbe.sections}
    for name, size, rva, raw_size, raw, flags in build.exe.sections:
        size = min(size, raw_size)
        if flags & (CODE | EXECUTE):
            at = code.get(build.exe.base + rva)
            if at is None or build.xbe.data[at:at + size] != build.exe.data[raw:raw + size]:
                yield Finding("stale", f"default.xbe {name}", "code differs from the EXE it should be made from",
                              "build again from scratch with tools/build.py", "default.xbe")


def check_header(build):
    """the XBE's header: no folder of this computer, no signature, and no picture but ours"""
    if str(common.REPO / "tools") not in sys.path:
        sys.path.append(str(common.REPO / "tools"))
    import xbe_header
    for fault in xbe_header.faults(build.xbe.data):
        yield Finding("header", "default.xbe", fault, "build again with tools/build.py, which runs tools/xbe_header.py", "default.xbe")


STUB = re.compile(r"\.text\$gxbstub\$(\S+)")


def read_stubs(text, name="stubs.txt"):
    listed = set()
    for number, line in enumerate(text.splitlines(), 1):
        words = line.partition("#")[0].split()
        if len(words) > 1 or (words and words[0] in listed):
            raise ListError(f"{name}:{number}: expected one function per line, each once")
        listed.update(words)
    return listed


def linked_stubs(pieces):
    return {match[1] for match in (STUB.fullmatch(p.section) for p in pieces if p.size) if match}


def check_stubs(build, listed=None):
    """stubbed functions that aren't on the list, and calls to functions that don't exist"""
    if listed is None:
        listed = read_stubs(common.STUBS.read_text("utf-8"))
    for name in sorted(linked_stubs(build.pieces) - listed):
        yield Finding("stubs", name, "is a stub in this build but not on the list",
                      "write the function, or add it to tools/checks/stubs.txt", name)
    for address, name, text in build.scan.nowhere:
        yield Finding("undefined", f"0x{address:08x} {name}", f"'{text}' goes outside the program: the function is missing",
                      "define the function; don't tell the linker to ignore missing ones", name)


def check_developer(build):
    """a developer build, which plays a script from D:, can start in any stage, has a list of them and the profiler"""
    where = Attribution(build.exe, build.pieces, build.libraries)
    names = sorted({n for piece in where.pieces for _, n in piece.symbols if re.match(r"_gxb_(autopad|statehash|prof|stage_list)_", n)})
    # The name of the script's file too: link-time optimization can leave a function without a name
    files = [name for name in ("script.txt", "prof.txt", "prof.bin") if name.encode() in build.exe.data]
    if names or files:
        yield Finding("developer", "default.xbe", f"has {', '.join((names or files)[:3])}: a build for developers, not for others",
                      "build again without GXB_DEVELOPER", "default.xbe")


def check_imports(build):
    """import pointers that the linker made itself, to a function of the program instead of the kernel's"""
    # For an __imp__name without a library behind it lld makes a pointer to the program's own `name`, or with --wrap=name to __wrap_name, and only
    # warns. The map says nothing about it, so: words of read-only data that no object put there, with the address of code.
    where = Attribution(build.exe, build.pieces, build.libraries)
    for _, size, rva, raw_size, raw, flags in build.exe.sections:
        if flags & (CODE | EXECUTE | WRITE) or not flags & READ or flags & DISCARDABLE:
            continue
        at, end = rva, rva + min(size, raw_size)
        for piece in [*(p for p in where.pieces if rva <= p.start < end), None]:
            for hole in range(at + 3 & ~3, (piece.start if piece else end) - 3, 4):
                target = struct.unpack_from("<I", build.exe.data, raw + hole - rva)[0]
                if any(low <= target < high for low, high in where.code):
                    to = where.find(target)
                    name = next((n for start, n in to.symbols if start == target - build.exe.base), None) if to else None
                    name = name or f"0x{target:08x}"
                    yield Finding("imports", f"0x{build.exe.base + hole:08x} {name}", "is what the program gets for an import: its own function",
                                  "call the function by its name, or link the library that has it; a --wrap function can't reach the wrapped one "
                                  "through __imp_", name)
                    pointer = struct.pack("<I", build.exe.base + hole)
                    begin = target - build.exe.base
                    stop = min((start for start, _ in to.symbols if start > begin), default=to.start + to.size) if to else begin
                    if pointer in build.exe.read(target, stop - begin):
                        yield Finding("imports", f"0x{target:08x} {name}", "goes through that pointer, so it calls itself for ever",
                                      "end there, or find another way to the kernel's function", f"{name}:itself")
            if piece:
                at = max(at, piece.start + piece.size)


CHECKS = {"cpu": check_cpu, "clock": check_clock, "forever": check_forever, "unwind": check_unwind, "size": check_size, "limit64": check_limit64,
          "header": check_header, "stubs": check_stubs, "developer": check_developer, "imports": check_imports}


def summary(build):
    xbe, stubs = build.xbe, linked_stubs(build.pieces)
    return (f"image {xbe.loaded()} of {IMAGE_BUDGET} bytes ({len(xbe.sections)} sections, "
            f"{sum(1 for s in xbe.sections if not s[1] & 2)} not loaded at start), {build.scan.count} instructions, {len(stubs)} stubs")


def survey(libraries):
    """For --libraries: every cycle counter and too-new instruction in the SDK's own code, linked or not."""
    for path in libraries:
        data = {(member, name) for member, body in archive_members(path)
                for name, *_, flags in object_sections(body) if not flags & (CODE | EXECUTE)}
        yield path.name, library_scan(path, data)


def library_scan(path, data_sections):
    process = subprocess.run([str(tool("llvm-objdump")), "-d", str(path)], capture_output=True, text=True,
                             encoding="utf-8", errors="replace")
    member = section = function = ""
    found = {}
    for line in process.stdout.splitlines():
        if line.endswith("file format coff-i386"):
            member = line.rsplit("\tfile format", 1)[0].rstrip(":")
            member = member[member.index("(") + 1:-1] if "(" in member else member
        elif line.startswith("Disassembly of section "):
            section = line[len("Disassembly of section "):-1]
        elif re.match(r"[0-9a-f]{8} <", line):
            function = line[10:-2].replace("\x01", "")
        elif (member, section) not in data_sections:
            one = parse_line(line)
            if one and (one.text.startswith("rdtsc") or newer_than_sse1(one.text)):
                key = (function, one.text.split()[0])
                found[key] = found.get(key, 0) + 1
    return found
