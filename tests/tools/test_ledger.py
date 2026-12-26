"""Tests for tools/ledger.py, with made-up ledgers, maps, XBEs, source and logs.

    python3 -m unittest discover -s tests/tools
"""
import contextlib
import io
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import ledger  # noqa: E402

LEDGER = '''# A comment that must survive
version = 1

[[line]]
id = "kernel"
owner = "S03"
kind = "system"
budget_kib = 3072
basis = "estimate"
what = "Kernel"

[[line]]  # the image
id = "xbe"
owner = "D05"
kind = "image"
budget_kib = 7680
basis = "estimate"
what = "XBE"

[[line]]
id = "xbe.table"
owner = "D05"
kind = "static"
budget_kib = 32
basis = "fixed"
symbol = "_ZL5table"
what = "A listed array"

[[line]]
id = "system"
owner = "S04"
kind = "group"
budget_kib = 1536
basis = "estimate"
what = "Stacks"

[[line]]
id = "system.stack_main"
owner = "F02"
kind = "stack"
budget_kib = 256
basis = "estimate"
what = "Main stack"

[[line]]
id = "audio"
owner = "A04"
kind = "pool"
budget_kib = 5120  # was 14 MB
basis = "estimate"
what = "Samples"

[[line]]
id = "scene"
owner = "M07"
kind = "pool"
budget_kib = 46080
basis = "estimate"
what = "Scene"

[[line]]
id = "free"
owner = "S03"
kind = "free"
budget_kib = 2048
basis = "fixed"
what = "Kept free"
'''
CARDS = {"S03", "S04", "D05", "F02", "A04", "M07"}

MAP = """Address  Size     Align Out     In      Symbol
00001000 00020000  4096 .text
00001000 00010000    16         /b/main.exe.lto.main.obj:(.text$_Z4hugev)
00001000 00000000     0                 huge()
00013000 00010000  4096 .rdata
00013000 00008000     4         /b/main.exe.lto.main.obj:(.rdata$_ZL5table.llvm.8812)
00013000 00000000     0                 table (.llvm.8812)
00024000 00010000  4096 .data
00024000 00004000     4         /b/main.exe.lto.main.obj:(.bss$_ZL5exact)
00024000 00000000     0                 exact
00028000 00006000     4         D:\\Git\\libs\\many.o:(.bss)
00028000 00000000     0                 _one
0002a000 00000000     0                 _two
0002c000 00000000     0                 _three
"""


def make_xbe(size_of_image=0x40000, stack=0x10000, sections=((0x11000, 0x20000),)):
    data = bytearray(0x200 + 0x38 * len(sections))
    data[:4] = b"XBEH"
    for at, value in ((0x104, 0x10000), (0x10C, size_of_image), (0x11C, len(sections)),
                      (0x120, 0x10200), (0x130, stack)):
        struct.pack_into("<I", data, at, value)
    for number, (address, size) in enumerate(sections):
        # The raw size is 0: like .bss, it takes memory but no room in the file.
        struct.pack_into("<IIIII", data, 0x200 + 0x38 * number, 0, size, address, 0, 0)
    return bytes(data)


def pool(name, size, peak=None, scene="Title"):
    return f"12.5 [mem] id={name} size={size} used={peak or size} peak={peak or size} scene={scene}\n"


def report(scene="Title", used=None, **sizes):
    """One report. Unless told otherwise, the kernel takes 2.5 MB more than what is logged."""
    sizes = {"xbe": 7000 << 10, "system.stack_main": 200 << 10, "audio": 4 << 20, "scene": 40 << 20, **sizes}
    used = used or sum(sizes.values()) + (2560 << 10)
    return "".join(pool(name, size, scene=scene) for name, size in sizes.items()) \
        + f"[mem] id=free size={64 << 20} used={used} peak={used} scene={scene}\n"


def changes(*kept, first=1):
    return "".join(f"[mem] change={first + n} freed=1000 kept={size} scene=S{n}\n" for n, size in enumerate(kept))


class Case(unittest.TestCase):
    def assertProblem(self, problems, *words):
        self.assertTrue(any(all(word in problem for word in words) for problem in problems), (words, problems))


class Ledger(Case):
    def problems(self, *edits, text=LEDGER):
        for old, new in edits:
            self.assertIn(old, text)
            text = text.replace(old, new, 1)
        return ledger.check_ledger(ledger.parse(text), CARDS)

    def test_good(self):
        self.assertEqual(self.problems(), [])

    def test_real_ledger(self):
        lines = ledger.load(ROOT / "port" / "ledger.toml")
        self.assertEqual(ledger.check_ledger(lines), [])

    def test_same_as_tomllib(self):
        try:
            import tomllib
        except ImportError:
            self.skipTest("tomllib needs Python 3.11")
        for text in (LEDGER, (ROOT / "port" / "ledger.toml").read_text(encoding="utf-8")):
            self.assertEqual([dict(line) for line in ledger.parse(text)], tomllib.loads(text)["line"])

    def test_parser_refuses(self):
        for old, new, words in (
                ('id = "audio"', 'id = "au\\\\dio"', "expected"),
                ("budget_kib = 5120", "budget_kib = 5120.5", "expected"),
                ("budget_kib = 5120", "budget_kib = 05120", "expected"),
                ("budget_kib = 5120", "budget_kib = -5120", "expected"),
                ("budget_kib = 5120", 'budget_kib = "5120"', "a number"),
                ("budget_kib = 5120", "budget_kib = 5120\nbudget_kib = 1", "twice"),
                ("budget_kib = 5120", "budget = 5120", "budget_kib is missing"),
                ('what = "Samples"', 'what = "Samples"\npeek_bytes = 1', "unknown key"),
                ('kind = "pool"', 'kind = "heap"', "kind must be"),
                ('basis = "fixed"', 'basis = "guess"', "basis must be"),
                ('id = "audio"', 'id = "Audio"', "small letters"),
                ("version = 1", "version = 2", "version"),
                ('owner = "A04"\n', "", "owner is missing"),
                ('owner = "A04"', 'owner = ""', "owner is missing")):
            with self.subTest(new=new), self.assertRaisesRegex(ledger.LedgerError, words):
                self.problems((old, new))

    def test_total_over_64_mb(self):
        self.assertProblem(self.problems(("budget_kib = 5120", "budget_kib = 5121")), "total", "1 over 64.0 MB")

    def test_raise_paid_by_another_line(self):
        self.assertEqual(self.problems(("budget_kib = 5120", "budget_kib = 5121"),
                                       ("budget_kib = 46080", "budget_kib = 46079")), [])

    def test_kept_free_cannot_pay(self):
        problems = self.problems(("budget_kib = 5120", "budget_kib = 5121"), ("budget_kib = 2048", "budget_kib = 2047"))
        self.assertProblem(problems, "free", "can't go below 2048")

    def test_child_counts_once_and_must_fit(self):
        self.assertEqual(self.problems(("budget_kib = 256", "budget_kib = 1536")), [])
        self.assertProblem(self.problems(("budget_kib = 256", "budget_kib = 1537")), "children", "system")

    def test_structure(self):
        for edits, words in (
                ([('id = "audio"', 'id = "scene"')], "duplicate"),
                ([('id = "audio"', 'id = "sound.audio"')], "no parent"),
                ([('owner = "A04"', 'owner = "Z99"')], "not a card"),
                ([('id = "xbe.table"', 'id = "system.table"')], "must start with xbe."),
                ([('symbol = "_ZL5table"\n', "")], "symbol"),
                ([('id = "free"', 'id = "spare"')], "with the id free"),
                ([('kind = "image"', 'kind = "pool"')], "with the id xbe"),
                ([('id = "system.stack_main"', 'id = "system.main"')], "main thread's stack"),
                ([('basis = "estimate"\nwhat = "Samples"', 'basis = "measured"\nwhat = "Samples"')], "no peak_bytes")):
            with self.subTest(words=words):
                self.assertProblem(self.problems(*edits), words)

    def with_peak(self, peak, basis="measured", where='\npeak_where = "boot.log, Title"'):
        return self.problems(('basis = "estimate"\nwhat = "Samples"',
                              f'basis = "{basis}"\nwhat = "Samples"\npeak_bytes = {peak}{where}'))

    def test_peak_plus_ten_percent(self):
        most = 5120 * 1024 * 10 // 11
        self.assertEqual(self.with_peak(most), [])
        self.assertProblem(self.with_peak(most + 1), "audio", "plus 10%")
        self.assertEqual(self.with_peak(5120 * 1024, "fixed"), [])
        self.assertProblem(self.with_peak(5120 * 1024 + 1, "fixed"), "audio needs")
        self.assertProblem(self.with_peak(100, where=""), "peak_where")

    def test_lowest_free(self):
        good = ('what = "Kept free"', f'what = "Kept free"\nlow_bytes = {1536 * 1024}')
        self.assertEqual(self.problems(good), [])
        self.assertProblem(self.problems((good[0], f'{good[0]}\nlow_bytes = {1536 * 1024 - 1}')), "free", "gate")
        self.assertProblem(self.problems(('what = "Samples"', 'what = "Samples"\nlow_bytes = 1')), "only goes on")


class Build(Case):
    lines = ledger.parse(LEDGER)

    def test_image_size_in_memory(self):
        budget = 7680 * 1024
        self.assertEqual(ledger.check_xbe(make_xbe(budget), self.lines), (budget, []))
        self.assertProblem(ledger.check_xbe(make_xbe(budget + 1), self.lines)[1], "image", ".bss")
        # A big .bss counts even if the header's total leaves it out.
        problems = ledger.check_xbe(make_xbe(0x1000, sections=((0x11000, budget),)), self.lines)[1]
        self.assertProblem(problems, "image")

    def test_main_stack(self):
        self.assertProblem(ledger.check_xbe(make_xbe(stack=0x40001), self.lines)[1], "stack", "system.stack_main")

    def test_broken_xbe(self):
        for data in (b"MZ", make_xbe()[:0x208], make_xbe(sections=())):
            with self.assertRaises(ledger.LedgerError):
                ledger.check_xbe(data, self.lines)

    def test_map_good(self):
        # Code isn't an array, exactly 16 KB isn't over it, and many.o is three small arrays, not a big one.
        self.assertEqual(ledger.check_map(MAP, self.lines), ([], []))

    def test_unlisted_static(self):
        extra = MAP + "00030000 00004001     1         /b/x.obj:(.bss$_ZZ2fniE5inner)\n" \
                      "00030000 00000000     0                 fn(int)::inner\n"
        problems, _ = ledger.check_map(extra, self.lines)
        self.assertEqual(len(problems), 1)
        self.assertProblem(problems, "fn(int)::inner", "not in the ledger")
        for symbol in ("fn(int)::inner", "_ZZ2fniE5inner"):
            listed = LEDGER.replace("[[line]]  # the image", f'[[line]]\nid = "xbe.inner"\nowner = "D05"\n'
                                    'kind = "static"\n'
                                    f'budget_kib = 17\nbasis = "fixed"\nsymbol = "{symbol}"\nwhat = "x"\n\n[[line]]')
            self.assertEqual(ledger.check_map(extra, ledger.parse(listed))[0], [])

    def test_unlisted_static_in_a_library(self):
        problems, _ = ledger.check_map(MAP.replace("0002a000 00000000     0                 _two\n", "")
                                       .replace("0002c000 0", "0002d000 0"), self.lines)
        self.assertProblem(problems, "one", "many.o:(.bss)")

    def test_c_name(self):
        extra = MAP + "00030000 00008000     1         /b/x.obj:(COMMON)\n" \
                      "00030000 00000000     0                 _cbuf\n"
        self.assertProblem(ledger.check_map(extra, self.lines)[0], 'symbol = "cbuf"')

    def test_static_over_its_line(self):
        problems, _ = ledger.check_map(MAP.replace("00013000 00008000", "00013000 00008001"), self.lines)
        self.assertProblem(problems, "xbe.table", "32 KiB")

    def test_static_gone(self):
        self.assertProblem(ledger.check_map(MAP.replace("5table", "5other").replace("table (", "other ("),
                                            self.lines)[1], "xbe.table")

    def test_not_a_map(self):
        for text in ("", "hello", MAP + "what is this\n", MAP.splitlines()[0]):
            with self.assertRaises(ledger.LedgerError):
                ledger.check_map(text, self.lines)


class Source(Case):
    by_id = {line["id"]: line for line in ledger.parse(LEDGER)}

    def scan(self, text):
        return ledger.scan_text(text, self.by_id, "x.cpp")

    def test_allowed(self):
        for text in (
                'void* p = VirtualAlloc(0, GXB_POOL("audio", 5 * 1024 * 1024u), MEM_COMMIT, PAGE_READWRITE);',
                'const size_t n = GXB_POOL("audio", kSize);\nvoid* p = MmAllocateContiguousMemory(n);',
                '// GXB_POOL("audio", 4096)\nd3d->CreateDevice(0, D3DDEVTYPE_HAL, 0, 0, &pp, &dev);',
                'CreateThread(0,\n    GXB_POOL("system.stack_main", 16 << 10),\n    run, 0, 0, 0);',
                "// GXB_NOT_A_POOL: the caller names the line\nreturn VirtualAlloc(0, bytes, a, b);",
                'extern "C" void* MmAllocateContiguousMemory(unsigned long);\nHANDLE WINAPI CreateThread(int);',
                '// VirtualAlloc(0, 1)\n/* std::thread */ const char* s = "VirtualAlloc(0)"; int n = 1\'000;',
                '#define GXB_POOL(id, bytes) (bytes)\n// Use GXB_POOL("your.id", bytes)\nint x;',
                "std::thread::id me; myVirtualAlloc(3);"):
            with self.subTest(text=text):
                self.assertEqual(self.scan(text), [])

    def test_raw_calls(self):
        for name in ("CreateThread", "PsCreateSystemThreadEx", "MmAllocateContiguousMemoryEx", "VirtualAlloc",
                     "XPhysicalAlloc", "HeapCreate", "dev->CreateTexture", "D3DDevice_CreateVertexBuffer2",
                     "::NtAllocateVirtualMemory"):
            for text in (f"p = {name}(0, n);", f"  {name}(0,\n n);", f"#define GET(n) {name}(0, n)\n",
                         f"#endif\n{name}(n);", f"if (x) return {name}(n);"):
                with self.subTest(text=text):
                    self.assertProblem(self.scan(text), "unlisted", name.split(">")[-1].split(":")[-1])

    def test_std_thread(self):
        self.assertProblem(self.scan("\nstd::thread t(run);"), "x.cpp:2", "thread", "stack size")

    def test_excuse_needs_a_reason(self):
        self.assertProblem(self.scan("// GXB_NOT_A_POOL:\nVirtualAlloc(0, n);"), "unlisted")

    def test_mark_is_not_shared(self):
        # The second call must not pass on the first one's mark, on the row above or on the same row.
        first = 'VirtualAlloc(0, GXB_POOL("audio", 64), a);'
        self.assertProblem(self.scan(f"{first}\nVirtualAlloc(0, n);"), "x.cpp:2", "unlisted")
        self.assertProblem(self.scan(f"{first} HeapCreate(0, n);"), "HeapCreate", "unlisted")
        self.assertProblem(self.scan(f"x = VirtualAlloc(0, n); // GXB_NOT_A_POOL: y\nHeapCreate(0, n);"), "HeapCreate")

    def test_bad_marks(self):
        for text, words in (
                ('n = GXB_POOL("nobody", 64);', "nobody is not in port/ledger.toml"),
                ('// GXB_POOL("nobody", 64)\nVirtualAlloc(0, 64);', "nobody is not in port/ledger.toml"),
                ("n = GXB_POOL(kId, 64);", "plain text"),
                ('n = GXB_POOL("system", 64);', "group line"),
                ('n = GXB_POOL("audio", (5 * 1024 + 1) * 1024);', "5121.0 KiB"),
                ('CreateThread(0, GXB_POOL("system.stack_main", 0), f);', "real size"),
                ('CreateThread(0, GXB_POOL("audio", 64), f);', "pool line"),
                ('// GXB_POOL("system.stack_main", 64)\nVirtualAlloc(0, 64);', "stack line")):
            with self.subTest(text=text):
                self.assertProblem(self.scan(text), words)

    def test_constant(self):
        for text, value in (("16 * 1024", 16384), ("(1u << 4) + 0x10UL", 32), ("7/2 - 1", 2), ("kSize", None),
                            ("sizeof(int)", None), ("2 ** 9", None), ("1 / 0", None), ("", None), ("1.5", None)):
            self.assertEqual(ledger.constant(text), value, text)

    def test_patch(self):
        patch = ("diff --git a/x.cpp b/x.cpp\n--- a/x.cpp\n+++ b/x.cpp\n@@ -1,4 +1,4 @@ void f()\n"
                 " p = VirtualAlloc(0, 1);\n\n-HeapCreate(0, 1);\n+CreateThread(0,\n     n, f);\n"
                 "@@ -9 +9 @@\n-a\n+b = GXB_POOL(\"nobody\", 1);\n")
        problems = ledger.scan_patch(patch, self.by_id, "x.patch")
        self.assertEqual(len(problems), 2, problems)
        self.assertProblem(problems, "x.patch:8", "CreateThread")
        self.assertProblem(problems, "x.patch:12", "nobody")


class Console(Case):
    lines = ledger.parse(LEDGER)

    def compare(self, text):
        return ledger.compare(self.lines, ledger.Log(text))

    def test_good(self):
        problems, notes = self.compare(report() + changes(900, 500, 510, 500, 505, 500, 520))
        self.assertEqual(problems, [])
        self.assertEqual(len(notes), 1, notes)  # what the kernel takes

    def test_over_budget(self):
        self.assertProblem(self.compare(report(audio=(5 << 20) + 1))[0], "over: audio", "Title")
        text = report().replace(pool("audio", 4 << 20), pool("audio", 6 << 20, 1 << 20))
        self.assertProblem(self.compare(text)[0], "over: audio", "big")

    def test_tight(self):
        self.assertProblem(self.compare(report(audio=5 << 20))[0], "tight: audio")

    def test_unknown(self):
        self.assertProblem(self.compare(report() + pool("mystery", 4096))[0], "unknown: mystery")
        self.assertProblem(self.compare(report() + pool("kernel", 4096))[0], "unknown: kernel")

    def test_never_seen(self):
        text = report().replace(pool("audio", 4 << 20), "")
        self.assertProblem(self.compare(text)[1], "never seen: audio")

    def test_wasteful(self):
        self.assertProblem(self.compare(report(audio=1 << 20))[1], "wasteful: audio", "3993 KiB")

    def test_free_gate(self):
        self.assertProblem(self.compare(report(used=(64 << 20) - (1536 << 10) + 1))[0], "free: only")
        self.assertProblem(self.compare(pool("audio", 4 << 20))[0], "no id=free")

    def test_memory_nobody_listed(self):
        # About 51 MB is logged and only the kernel's 3 MB isn't, so 60 MB in use has a hole in it.
        self.assertProblem(self.compare(report(used=60 << 20))[0], "unlisted", "3072 KiB")
        # A report cut off by a crash is not added up.
        self.assertEqual(self.compare(report() + pool("audio", 4 << 20))[0], [])

    def test_kept_grows(self):
        self.assertProblem(self.compare(report() + changes(900, *range(1024, 9 * 1024, 1024)))[0], "leak", "4.0 KiB")
        self.assertProblem(self.compare(report() + changes(1, 2))[1], "too few")
        # A new boot starts again from its own baseline.
        self.assertEqual(self.compare(report() + changes(9, 5, 5, 5, 5) + changes(9, 7, 7, 7, 7))[0], [])

    def test_broken_row(self):
        self.assertProblem(self.compare(report() + "[mem] id=audio size=12")[1], "1 [mem] lines")
        with self.assertRaises(ledger.LedgerError):
            ledger.Log("nothing here")


class Commands(Case):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.repo = Path(temporary.name)
        for name, data in (("port/ledger.toml", LEDGER), ("build-xbox/default.map", MAP), ("src/a.cpp", "int a;\n"),
                           ("build-xbox/default.xbe", make_xbe()), ("docs/tasks.md", "**S03** **S04** **D05** **F02** "
                                                                    "**A04** **M07**")):
            self.write(name, data)

    def write(self, name, data):
        path = self.repo / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data if isinstance(data, bytes) else data.encode())
        return path

    def run_tool(self, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = ledger.main(["--repo", str(self.repo), *map(str, args)])
        return code, out.getvalue()

    def test_check(self):
        code, out = self.run_tool("check")
        self.assertEqual((code, out), (0, "ledger: 65536 of 65536 KiB, XBE 256.0 KiB: OK\n"))

    def test_the_programs_copy(self):
        path = self.write("src/sdk/mem/budgets.inc", "")
        self.assertEqual(self.run_tool("budgets"), (0, "wrote src/sdk/mem/budgets.inc\n"))
        self.assertEqual(path.read_text(encoding="utf-8").count("GXB_MEM_LINE("), LEDGER.count("[[line]]"))
        self.assertEqual(self.run_tool("check")[0], 0)
        path.write_text(path.read_text(encoding="utf-8").replace("5120", "5121"), encoding="utf-8")
        code, out = self.run_tool("check")
        self.assertEqual(code, 1)
        self.assertIn("FAIL budgets: src/sdk/mem/budgets.inc", out)

    def test_check_fails(self):
        for name, data, words in (
                ("port/ledger.toml", LEDGER.replace("= 5120", "= 5121"), "FAIL total"),
                ("src/hw/a.cpp", "void f() { VirtualAlloc(0, 1); }", "src/hw/a.cpp:1"),
                ("include/gxb/a.h", "inline void f() { VirtualAlloc(0, 1); }", "include/gxb/a.h:1"),
                ("port/patches/a.patch", "@@ -1 +1 @@\n-a\n+VirtualAlloc(0, 1);\n", "port/patches/a.patch:3"),
                ("build-xbox/default.map", MAP.replace("_ZL5table", "_ZL4news").replace("table", "news"),
                 "FAIL static"),
                ("build-xbox/default.xbe", make_xbe(8 << 20), "FAIL image")):
            with self.subTest(name=name):
                path = self.repo / name
                old = path.read_bytes() if path.exists() else b""
                self.write(name, data)
                code, out = self.run_tool("check")
                self.assertEqual(code, 1, out)
                self.assertIn(words, out)
                self.write(name, old)

    def test_host_code_is_not_the_consoles(self):
        self.write("src/host/a.cpp", "std::thread t;")
        self.assertEqual(self.run_tool("check")[0], 0)

    def test_missing_build_is_not_a_pass(self):
        (self.repo / "build-xbox/default.map").unlink()
        self.assertEqual(self.run_tool("check")[0], 2)
        self.assertEqual(self.run_tool("check", "--no-build")[0], 0)

    def test_show(self):
        code, out = self.run_tool("show")
        self.assertEqual(code, 0)
        self.assertIn("\n  system.stack_main  F02", out)
        self.assertIn("total 65536 of 65536 KiB (64.0 MB)", out)

    def test_report(self):
        self.assertEqual(self.run_tool("report", self.write("boot.log", report()))[0], 0)
        self.assertEqual(self.run_tool("report", self.write("boot.log", report(audio=9 << 20)))[0], 1)
        self.assertEqual(self.run_tool("report", self.repo / "none.log")[0], 2)

    def peaks(self, log, *options):
        code, out = self.run_tool("peaks", *options, self.write("boot.log", log))
        return code, out, (self.repo / "port/ledger.toml").read_bytes().decode()

    def test_peaks(self):
        code, out, text = self.peaks(report())
        self.assertEqual(code, 0, out)
        added = [row for row in text.splitlines() if row.startswith(("peak_", "low_"))]
        self.assertEqual(len(added), 10)
        self.assertIn('what = "Samples"\npeak_bytes = 4194304\npeak_where = "boot.log, Title"\n\n[[line]]', text)
        low = (64 - 44) * 1024 * 1024 - (7000 + 200 + 2560) * 1024
        self.assertIn(f'low_bytes = {low}\npeak_where = "boot.log, Title"\n', text)
        # Nothing else moved: comments, order and spacing are as they were.
        self.assertEqual("".join(row for row in text.splitlines(True) if row.rstrip() not in added), LEDGER)

        self.assertEqual(self.peaks(report())[2], text)  # the same log again changes nothing
        smaller = report(scene="Small", audio=1 << 20)
        self.assertEqual(self.peaks(smaller)[2], text)  # a smaller scene doesn't hide the peak
        self.assertIn('peak_bytes = 1048576\npeak_where = "boot.log, Small"', self.peaks(smaller, "--replace")[2])

    def test_peaks_keep_crlf_and_row_comments(self):
        self.write("port/ledger.toml", LEDGER.replace("budget_kib = 5120", "peak_bytes = 7  # hm\nbudget_kib = 5120")
                   .replace('what = "Samples"', 'peak_where = "x"\nwhat = "Samples"').replace("\n", "\r\n"))
        text = self.peaks(report())[2]
        self.assertIn("peak_bytes = 4194304  # hm\r\n", text)
        self.assertEqual(text.count("\n"), text.count("\r\n"))

    def test_peaks_over_budget_are_written_and_fail(self):
        code, out, text = self.peaks(report(audio=5 << 20))
        self.assertEqual(code, 1)
        self.assertIn("FAIL peak: audio", out)
        self.assertIn(f"peak_bytes = {5 << 20}", text)

    def test_peaks_refuse_unknown(self):
        code, _, text = self.peaks(report() + pool("mystery", 4096))
        self.assertEqual((code, text), (1, LEDGER))


if __name__ == "__main__":
    unittest.main()
