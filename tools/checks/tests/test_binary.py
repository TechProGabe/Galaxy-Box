"""Every build check, on small programs built here with the pinned compiler and on made-up XBE headers.

Without the toolchain the compiled tests are skipped, except in CI, where that is a failure.
"""
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(1, str(Path(__file__).resolve().parents[2]))
import binary
import common
import xbe_header
from binary import Build, Libraries, Xbe, newer_than_sse1

TARGET = ["-target", "i686-pc-windows-gnu", "-march=pentium3"]


def make_xbe(sections, flags=4):
    """sections: (name, preload, address, size, contents)"""
    base, table = 0x10000, 0x200
    head = bytearray(0x1000)
    head[:4] = b"XBEH"
    struct.pack_into("<3I", head, 0x104, base, len(head), 0)
    struct.pack_into("<3I", head, 0x11C, len(sections), base + table, flags)
    # What tools/xbe_header.py looks at: a certificate, the EXE's path, our picture, and nothing behind it
    path, picture = 0xA00, xbe_header.picture()
    struct.pack_into("<I", head, 0x108, (path + 12 + len(picture) + 3) & ~3)
    struct.pack_into("<I", head, 0x110, 0x178)
    struct.pack_into("<I", head, 0x118, base + 0x178)
    struct.pack_into("<3I", head, 0x14C, base + path, base + path, base + 0x9E0)
    struct.pack_into("<4I", head, 0x164, base + 0x9F8, 0, 0, base + path + 12)
    struct.pack_into("<I", head, 0x174, len(picture))
    head[path:path + 12] = b"default.exe\0"
    head[path + 12:path + 12 + len(picture)] = picture
    body, name_at = b"", 0x800
    for i, (name, preload, address, size, contents) in enumerate(sections):
        struct.pack_into("<9I", head, table + 56 * i, 4 | (2 if preload else 0), address, size, len(head) + len(body),
                         len(contents), base + name_at, 0, base + 0x9F0, base + 0x9F2)
        head[name_at:name_at + len(name)] = name.encode()
        name_at += len(name) + 1
        body += contents
    return bytes(head) + body


class Header(unittest.TestCase):
    def check(self, check, sections, flags=4):
        build = Build("nowhere")
        build._cache = {"xbe": Xbe(make_xbe(sections, flags)), "exe": type("NoExe", (), {"sections": []})}
        return [f.rule for f in check(build)]

    def test_size(self):
        room = binary.IMAGE_BUDGET - 4096
        self.assertEqual(self.check(binary.check_size, [(".text", True, 0x11000, room, b"")]), [])
        self.assertEqual(self.check(binary.check_size, [(".text", True, 0x11000, room, b""), (".data", True, 0x900000, 1, b"")]), ["size"])
        self.assertEqual(self.check(binary.check_size, [(".text", True, 0x11000, room, b""), ("notes", False, 0x900000, 9999, b"")]), [])

    def test_limit64(self):
        self.assertEqual(self.check(binary.check_limit64, [], flags=5), [])
        self.assertEqual(self.check(binary.check_limit64, [], flags=1), ["limit64"])

    def test_header(self):
        good = make_xbe([(".text", True, 0x11000, 4, b"code")])
        path = struct.unpack_from("<I", good, 0x14C)[0] - 0x10000
        for planted, wanted in ((None, None), ((0x10, b"signed"), "signature"), ((path, b"/home/me/default.exe\0"), "isn't laid out"),
                                ((path + 12, b"\x11"), "isn't laid out|picture"), ((0xFF0, b"more"), "isn't laid out")):
            data = bytearray(good)
            if planted:
                data[planted[0]:planted[0] + len(planted[1])] = planted[1]
            build = Build("nowhere")
            build._cache = {"xbe": Xbe(bytes(data))}
            found = list(binary.check_header(build))
            self.assertEqual([f.rule for f in found], ["header"] if planted else [])
            if planted:
                self.assertRegex(found[0].problem, wanted)

    def test_not_an_xbe(self):
        with self.assertRaises(ValueError):
            Xbe(b"MZ" + bytes(500))


class Instructions(unittest.TestCase):
    def test_newer(self):
        for text in ("xorpd %xmm0, %xmm0", "pshufd $0x0, %xmm0, %xmm1", "pxor %xmm0, %xmm0", "movd %eax, %xmm0", "movsd (%eax), %xmm0",
                     "cvtss2sd %xmm0, %xmm0", "movdqa (%eax), %xmm1", "paddq %mm0, %mm1", "pmuludq %mm0, %mm1", "pshufb %mm0, %mm1",
                     "cvtpi2pd %mm0, %xmm0", "pfadd %mm0, %mm1", "vaddps %ymm0, %ymm1, %ymm2", "vaddss %xmm0, %xmm1, %xmm2",
                     "movntil %eax, (%ecx)", "mfence", "lfence", "clflush (%eax)", "popcntl %eax, %ecx", "lzcntl %eax, %ecx",
                     "fisttpll (%edx)", "rdtscp", "movdq2q %xmm0, %mm0", "pmaxsw %xmm0, %xmm1"):
            self.assertIsNotNone(newer_than_sse1(text), text)

    def test_pentium3(self):
        for text in ("xorps %xmm0, %xmm0", "pshufw $0x0, %mm0, %mm1", "pxor %mm0, %mm0", "movd %eax, %mm0", "movss (%eax), %xmm0",
                     "cvtsi2ssl (%eax), %xmm0", "cvttss2si %xmm0, %eax", "cmpneqss %xmm0, %xmm1", "movntq %mm0, (%eax)", "sfence",
                     "prefetchnta (%eax)", "movntps %xmm0, (%eax)", "pmaxsw %mm0, %mm1", "movsl (%esi), %es:(%edi)", "tzcntl %eax, %ecx",
                     "cmovel %eax, %ecx", "fucomi %st(1), %st", "movups 0x10(%eax), %xmm7", "pause", "emms", "ldmxcsr (%eax)"):
            self.assertIsNone(newer_than_sse1(text), text)

    def test_lines(self):
        long = binary.parse_line("     67c: f3 0f c2 8c 24 04 01 00 00 06\tcmpnless\t0x104(%esp), %xmm1\n")
        self.assertEqual((long.address, long.raw[-1], long.text), (0x67C, 6, "cmpnless 0x104(%esp), %xmm1"))
        self.assertEqual(binary.parse_line("  10: f3 a5   \trep\t\tmovsl\t(%esi), %es:(%edi)").text, "movsl (%esi), %es:(%edi)")
        self.assertIsNone(binary.parse_line("00000010 <_main>:"))


class Compiled(unittest.TestCase):
    """Links real programs. `library` source goes into an archive the checks are told is RXDK's."""

    @classmethod
    def setUpClass(cls):
        try:
            cls.clang = binary.tool("clang++")
        except common.NotRun as reason:
            if common.in_ci():
                raise AssertionError(f"in CI these tests must run: {reason}")
            raise unittest.SkipTest(f"compiled tests skipped: {reason}")

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)

    def run_tool(self, name, *args):
        done = subprocess.run([str(binary.tool(name)), *map(str, args)], cwd=self.folder, capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stderr)

    def build(self, code, library="", compile=("-O2", "-fno-exceptions", "-fno-asynchronous-unwind-tables"), link=()):
        libraries = Libraries()
        objects = ["ours.o"]
        for name, text in (("ours", code), ("theirs", library)):
            (self.folder / f"{name}.cpp").write_text(text, "utf-8")
            self.run_tool("clang++", *TARGET, "-std=c++17", *compile, "-c", f"{name}.cpp", "-o", f"{name}.o")
        if library:
            self.run_tool("llvm-ar", "rcs", "libtheirs.lib", "theirs.o")
            libraries = Libraries.read([self.folder / "libtheirs.lib"])
            objects.append("libtheirs.lib")
        self.run_tool("clang++", *TARGET, "-nostdlib", "-nostartfiles", *compile, *objects, "-Wl,--image-base=0x10000", "-Wl,--gc-sections",
                      *link, "-Wl,-Map=default.map", f"--ld-path={binary.tool('ld.lld')}", "-e", "start", "-o", "main.exe")
        build = Build(self.folder)
        build._cache["libraries"] = libraries
        exe = build.exe
        sections = [(name, True, exe.base + rva, size, exe.data[raw:raw + raw_size]) for name, size, rva, raw_size, raw, _ in exe.sections]
        (self.folder / "default.xbe").write_bytes(make_xbe(sections))
        return build

    def found(self, check, build, **options):
        return [(f.rule, f.key) for f in check(build, **options)]

    def test_clean_program_passes_everything(self):
        build = self.build('extern "C" float start(float a, float b) { return a * b + 1.5f; }')
        for name, check in binary.CHECKS.items():
            self.assertEqual(self.found(check, build), [], name)
        self.assertGreater(build.scan.count, 3)

    def test_sse2(self):
        code = ('extern "C" __attribute__((target("sse2"))) double twice(double a) { return a * 2; }\n'
                'extern "C" double start(double a) { asm("xorps %xmm0, %xmm0; pshufw $0, %mm0, %mm1"); return twice(a) + 1; }')
        found = self.found(binary.check_cpu, self.build(code))
        self.assertTrue(found)
        self.assertEqual({key for _, key in found}, {"ours:_twice"})

    def test_sse2_after_lto(self):
        code = 'extern "C" void start() { asm volatile("pxor %xmm0, %xmm0"); }'
        found = self.found(binary.check_cpu, self.build(code, compile=("-O2", "-fno-exceptions", "-flto=thin")))
        self.assertEqual(found, [("cpu", "ours:_start")])

    def test_bytes_that_are_no_instruction(self):
        code = 'extern "C" void start() { asm volatile(".byte 0x0f, 0xff, 0xff, 0xff"); }'
        self.assertIn(("cpu", "ours:_start"), self.found(binary.check_cpu, self.build(code)))

    def test_jump_table_in_code_is_not_code(self):
        # An inline function's jump table sits behind it in .text. At -O0 it is read with a mov instead of a jmp.
        cases = "".join(f"case {n}: return g({n * 7}) * {n + 3};" for n in range(40))
        code = ("__attribute__((noinline)) int g(int x) { return x ^ 5; }\n"
                f"template<class T> __attribute__((noinline)) int pick(T x) {{ switch (x) {{ {cases} }} return 0; }}\n"
                'extern "C" int start(int x) { return pick(x); }')
        for level in ("-O2", "-O0"):
            build = self.build(code, compile=(level, "-fno-exceptions", "-fno-asynchronous-unwind-tables"))
            instructions = list(binary.disassemble(self.folder / "main.exe"))
            where = binary.Attribution(build.exe, build.pieces, build.libraries)
            tables = {t[1] for t in (binary.TABLE.search(i.text) for i in instructions) if t}
            self.assertEqual(len(tables), 1, level)
            start = int(tables.pop(), 16)
            low, high = binary.jump_table(build.exe, where.find(start), start)
            self.assertEqual(high - low, 160, level)
            # Pretend the table's words decoded as SSE2; the code around it still counts.
            fake = [binary.Instruction(a, b"", "pxor %xmm0, %xmm0") for a in (low, high - 4)]
            fake.append(binary.Instruction(where.starts[0] + build.exe.base, b"", "pxor %xmm0, %xmm0"))
            self.assertEqual(len(binary.scan(instructions + fake, where).newer), 1, level)

    def test_library_data_in_a_code_section(self):
        library = ('extern "C" __attribute__((section("D3D_RD$x"))) const unsigned char table[16] = {0x66, 0x0f, 0xef, 0xc0, 0x0f, 0x31};\n'
                   'extern "C" __attribute__((section("D3D_RD"))) int read(int i) { return table[i]; }')
        code = 'extern "C" int read(int); extern "C" int start(int x) { return read(x) + 1; }'
        build = self.build(code, library)
        self.assertEqual(self.found(binary.check_cpu, build) + self.found(binary.check_clock, build), [])

    def test_cycle_counter(self):
        code = 'extern "C" unsigned long long theirs(); extern "C" unsigned long long start() { return __builtin_ia32_rdtsc() + theirs(); }'
        library = 'extern "C" unsigned long long theirs() { return __builtin_ia32_rdtsc(); }'
        found = self.found(binary.check_clock, self.build(code, library))
        self.assertEqual(found, [("rdtsc", "ours:_start"), ("rdtsc", "libtheirs.lib:_theirs")])

    def test_rxdk_clock(self):
        clock = 'extern "C" int __stdcall QueryPerformanceFrequency(long long* f) { *f = 5; return 1; }\n'
        use = 'extern "C" int __stdcall QueryPerformanceFrequency(long long*);\nextern "C" int start() { long long f; return QueryPerformanceFrequency(&f); }'
        self.assertEqual(self.found(binary.check_clock, self.build(use, clock)),
                         [("rxdkclock", "libtheirs.lib:_QueryPerformanceFrequency@4")])
        self.assertEqual(self.found(binary.check_clock, self.build(clock + use)), [])

    def test_loops_forever(self):
        shown = "static int shown; __attribute__((noinline)) int now() { return shown; }\nextern \"C\" void blank() { ++shown; }\n"
        wait = 'extern "C" int start(int next) { %s while (next == now()) %s; return next; }'
        for start, body, bad in (("", "", True), ("", "blank()", False), ("volatile int n = 0;", "++n", False)):
            found = self.found(binary.check_forever, self.build(shown + wait % (start, body), compile=("-O2", "-fno-finite-loops")))
            self.assertEqual(found, [("forever", "ours:_start")] if bad else [], body)
        several = 'extern "C" int start(int* p, int n) { int s = 0; for (int i = 0; i < n; ++i) s += p[i] ^ s; while (n > 1) n = n & 1 ? 3 * n + 1 : n / 2; return s + n; }'
        self.assertEqual(self.found(binary.check_forever, self.build(several)), [])
        self.assertEqual(self.found(binary.check_forever, self.build("extern \"C\" void start() { for (;;) asm volatile(\"pause\"); }")), [("forever", "ours:_start")])
        self.assertEqual(self.found(binary.check_forever, self.build("volatile int go; extern \"C\" void start() { while (!go) {} }")), [])

    def test_unwind_tables(self):
        code = 'void g(); extern "C" void start() { g(); }\n__attribute__((noinline)) void g() { asm volatile(""); }'
        build = self.build(code, compile=("-O2", "-fdwarf-exceptions", "-fasynchronous-unwind-tables"))
        self.assertEqual(self.found(binary.check_unwind, build), [("unwind", "ours:ours.o")])

    def test_xbe_from_another_build(self):
        build = self.build('extern "C" int start() { return 1; }')
        old = bytearray(build.xbe.data)
        old[0x1000] ^= 1
        build._cache["xbe"] = Xbe(bytes(old))
        self.assertEqual(self.found(binary.check_limit64, build), [("stale", "default.xbe")])

    def test_stubs(self):
        code = ('extern "C" __attribute__((noinline, section(".text$gxbstub$DVDOpen"))) int DVDOpen(int x) { asm volatile(""); return x; }\n'
                'extern "C" __attribute__((noinline, section(".text$gxbstub$NotCalled"))) int NotCalled(int x) { return x; }\n'
                'extern "C" int start(int x) { return DVDOpen(x) + 1; }')
        build = self.build(code)  # without LTO the linker keeps a stub nobody calls
        self.assertEqual(self.found(binary.check_stubs, build, listed=set()), [("stubs", "DVDOpen"), ("stubs", "NotCalled")])
        build = self.build(code, compile=("-O2", "-fno-exceptions", "-flto=thin"))
        self.assertEqual(self.found(binary.check_stubs, build, listed=set()), [("stubs", "DVDOpen")])
        self.assertEqual(self.found(binary.check_stubs, build, listed={"DVDOpen"}), [])

    def test_undefined(self):
        code = 'extern "C" void missing(); extern "C" int start() { missing(); return 1; }'
        build = self.build(code, link=("-Wl,-Xlink=/force:unresolved",))
        self.assertEqual(self.found(binary.check_stubs, build, listed=set()), [("undefined", "ours:_start")])

    def test_imports(self):
        hook = ('extern "C" int __wrap_say(int); extern "C" __declspec(dllimport) int say(int);\n'
                'extern "C" __attribute__((noinline, used)) int __wrap_say(int x) {{ return {}; }}\n'
                'extern "C" int start(int x) {{ return say(x) + 1; }}')
        real = 'extern "C" int say(int x) { return x; }'
        wrapped = {"library": real, "link": ("-Wl,--wrap=say",)}
        self.assertEqual(self.found(binary.check_imports, self.build(hook.format("0"), **wrapped)), [("imports", "___wrap_say")])
        self.assertEqual(self.found(binary.check_imports, self.build(hook.format("x ? say(x - 1) + 2 : 0"), **wrapped)),
                         [("imports", "___wrap_say"), ("imports", "___wrap_say:itself")])
        # A table of functions in read-only data is no import
        table = ('extern "C" int one(int x) { return x; } extern "C" int two(int x) { return x + 2; }\n'
                 'extern "C" int (*const table[])(int) = {one, two}; extern "C" int start(int x) { return table[x & 1](x); }')
        self.assertEqual(self.found(binary.check_imports, self.build(table)), [])

    def test_developer(self):
        named = 'extern "C" __attribute__((noinline)) int gxb_autopad_step(int x) { asm volatile(""); return x; }\n'
        build = self.build(named + 'extern "C" int start(int x) { return gxb_autopad_step(x) + 1; }')
        self.assertEqual(self.found(binary.check_developer, build), [("developer", "default.xbe")])
        for name in ("D:\\\\script.txt", "D:\\\\prof.txt", "E:\\\\UDATA\\\\47580001\\\\prof.bin"):
            build = self.build(f'extern "C" const char* start() {{ return "{name}"; }}')
            self.assertEqual(self.found(binary.check_developer, build), [("developer", "default.xbe")])
        build = self.build(named.replace("autopad_step", "prof_start") + 'extern "C" int start(int x) { return gxb_prof_start(x) + 1; }')
        self.assertEqual(self.found(binary.check_developer, build), [("developer", "default.xbe")])
        self.assertEqual(self.found(binary.check_developer, self.build('extern "C" int start(int x) { return x; }')), [])


class StubList(unittest.TestCase):
    def test_format(self):
        self.assertEqual(binary.read_stubs("# note\nDVDOpen  # why\n\nOSReport\n"), {"DVDOpen", "OSReport"})
        for bad in ("two names", "Same\nSame"):
            with self.assertRaises(common.ListError):
                binary.read_stubs(bad)


if __name__ == "__main__":
    unittest.main()
