"""Tests for tools/sjis.py. All source text here is made up.

    python3 -m unittest discover -s tests/tools

The tests that compile need the pinned clang (tools/setup.py) and are skipped without it.
"""
import contextlib
import io
import json
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import parse_petari  # noqa: E402
import setup  # noqa: E402
import sjis  # noqa: E402


def find_clang():
    try:
        exe = ".exe" if os.name == "nt" else ""
        clang = setup.tool_dir(setup.load_pins(), "llvm") / "bin" / f"clang++{exe}"
    except setup.SetupError:
        return None
    return clang if clang.exists() else None


CLANG = find_clang()


def conv(text):
    return sjis.convert(text, "t.cpp")[0]


class Convert(unittest.TestCase):
    def test_trailing_backslash_bytes(self):
        # Both end in 0x5C, which raw bytes would turn into an escape.
        self.assertEqual(conv('"表" "ソ"'), r'"\225\134" "\203\134"')

    def test_cannot_merge_with_what_follows(self):
        self.assertEqual(conv('"あ1" "\\x41い7"'), r'"\202\2401" "\x41\202\2427"')

    def test_trigraph_like_and_escaped_quotes(self):
        self.assertEqual(conv(r'"??/ \" あ \\" "??="'), r'"??/ \" \202\240 \\" "??="')

    def test_left_alone(self):
        for text in ('// "あ"\n', "/* 'あ \"い\" */\n", '// one \\\n"あ" still a comment\n', 'L"あ" u"あ" U"あ" u8"あ" L\'あ\'',
                     '"a" L"あ" "い"', '"あ" /* c */\n L"b"', '#include "あ.h"\n', '#include <あ.h>\n', '#line 5 "あ.cpp"\n',
                     '#error can\'t use あ\n', "int x = 1'000'000; // あ\n", 'LR"(あ)"', 'int 名前 = 1;\n', '"plain ascii \\n"'):
            self.assertEqual(sjis.convert(text), (text, 0), text)

    def test_quotes_in_comments_and_lone_apostrophes(self):
        self.assertEqual(conv("/* don't */ \"あ\" // it's\n#error isn't\n'い'"), "/* don't */ \"\\202\\240\" // it's\n#error isn't\n'\\202\\242'")
        self.assertEqual(conv("int x = 0x1'F; char c = 'あ';"), "int x = 0x1'F; char c = '\\202\\240';")
        self.assertEqual(conv('"// /*" "あ"'), '"// /*" "\\202\\240"')

    def test_define_does_not_take_the_next_lines_prefix(self):
        self.assertEqual(conv('#define K "あ"\nL"x";'), '#define K "\\202\\240"\nL"x";')
        self.assertEqual(conv('L"x"\n#define K "あ"\n;'), 'L"x"\n#define K "\\202\\240"\n;')

    def test_splices_keep_their_lines(self):
        self.assertEqual(conv('"あ\\\nい" x\n'), '"\\202\\240\\\n\\202\\242" x\n')
        self.assertEqual(conv('"a\\\r\n\\\nあ"\r\n'), '"a\\\r\n\\\n\\202\\240"\r\n')
        self.assertEqual(conv('L\\\n"あ" /\\\n/ "い"\n'), 'L\\\n"あ" /\\\n/ "い"\n')

    def test_universal_character_names(self):
        self.assertEqual(conv(r'"\u3042\U00003044\u0041" "\\u3042"'), r'"\202\240\202\242\u0041" "\\u3042"')
        self.assertEqual(sjis.convert_bytes(rb'"\u3042"', "t")[0], rb'"\202\240"')

    def test_raw_strings(self):
        self.assertEqual(conv('R"x(表\\n"\n??)x" y'), '"\\225\\134\\\\n\\"\\n"\\\n"??" y')
        self.assertEqual(conv('R"(a\\\nb)"'), 'R"(a\\\nb)"')  # ASCII: untouched
        self.assertEqual(conv('R"(a\\\nあ)"'), '"a\\\\\\n"\\\n"\\202\\240"')  # no splices inside raw

    def test_ambiguous_characters(self):
        for pair, data in (("\u301c\uff5e", "8160"), ("\u2212\uff0d", "817c"), ("\u2016\u2225", "8161"), ("\u2014\u2015", "815c"),
                           ("\u00a2\uffe0", "8191"), ("\u00a3\uffe1", "8192"), ("\u00ac\uffe2", "81ca")):
            for character in pair:
                self.assertEqual(sjis.encode(character).hex(), data, hex(ord(character)))
        self.assertEqual(sjis.encode("\u00a5"), b"\x5c")

    def test_no_mapping_names_file_and_line(self):
        for text in ('int a;\n"é€"', 'int a;\n\'\U0001f600\'', 'int a;\n"\ue000"', 'int a;\nR"(é)"'):
            with self.assertRaisesRegex(sjis.Error, r"^t\.cpp:2: error: U\+"):
                conv(text)
        with self.assertRaisesRegex(sjis.Error, "backslash before"):
            conv('"\\あ"')
        with self.assertRaisesRegex(sjis.Error, r"^t:2: error: not UTF-8"):
            sjis.convert_bytes(b'\n"\x82\xa0"', "t")


class Tree(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.tree = Path(folder.name).resolve() / "pet ari"
        self.out = Path(folder.name).resolve() / "out"
        self.write("src/a.cpp", '"あ"\n')
        self.write("include/sub/b.hpp", '"い"\n')
        self.write("include/plain.h", "// う\n")

    def write(self, name, text):
        path = self.tree / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode("utf-8"))

    def run_tree(self):
        return sjis.convert_tree(self.tree, self.out, self.out / "d")

    def copies(self):
        return sorted(p.relative_to(self.out / "tree").as_posix() for p in (self.out / "tree").rglob("*"))

    def test_incremental(self):
        self.assertEqual(self.run_tree()["written"], 2)
        self.assertEqual(self.copies(), ["include", "include/sub", "include/sub/b.hpp", "src", "src/a.cpp"])
        kept = [self.out / "tree/src/a.cpp", self.out / "overlay.yaml", self.out / "converter.id", self.out / "d"]
        for path in kept:
            os.utime(path, (1, 1))
        self.assertEqual(self.run_tree()["written"], 0)
        self.assertEqual([p.stat().st_mtime for p in kept], [1] * len(kept))
        self.assertGreater((self.out / "sjis.stamp").stat().st_mtime, 1)
        self.write("include/sub/b.hpp", '"ascii now"\n')
        self.assertEqual(self.run_tree()["removed"], 1)
        self.assertEqual(self.copies(), ["src", "src/a.cpp"])
        roots = json.loads((self.out / "overlay.yaml").read_text())["roots"]
        self.assertEqual([r["name"] for r in roots], [(self.tree / "src/a.cpp").as_posix()])
        (self.tree / "src/a.cpp").unlink()
        self.assertEqual(self.run_tree()["removed"], 1)
        self.assertEqual(self.copies(), [])

    def test_depfile(self):
        self.run_tree()
        text = (self.out / "d").read_text(encoding="utf-8")
        self.assertIn("sjis.stamp: ", text)
        for name in ("pet\\ ari/include/plain.h", "pet\\ ari/include/sub ", "tools/sjis.py"):
            self.assertIn(name, text)

    def test_errors_change_nothing(self):
        self.write("src/bad.cpp", '\n"é"')
        self.write("src/worse.cpp", '"€"')
        with self.assertRaises(sjis.Error) as caught:
            self.run_tree()
        self.assertIn("bad.cpp:2:", str(caught.exception))
        self.assertIn("worse.cpp:1:", str(caught.exception))
        self.assertFalse(self.out.exists())

    def test_will_not_delete_a_folder_it_did_not_make(self):
        (self.out / "tree").mkdir(parents=True)
        (self.out / "tree/mine").write_text("x")
        with self.assertRaises(sjis.Error):
            self.run_tree()
        with self.assertRaises(sjis.Error):
            sjis.convert_tree(self.tree, self.tree / "out")
        self.assertTrue((self.out / "tree/mine").exists())

    def test_command_line(self):
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(sjis.main(["--tree", str(self.tree), "--out", str(self.out)]), 0)
        self.assertEqual(sjis.main([str(self.tree / "src/a.cpp"), str(self.out / "one.cpp")]), 0)
        self.assertEqual((self.out / "one.cpp").read_bytes(), b'"\\202\\240"\n')


def coff_symbols(data):
    """{symbol name: the bytes of its section from the symbol on}, for a COFF object."""
    _, sections, _, table, count = struct.unpack_from("<HHIII", data)
    strings = table + 18 * count
    found, index = {}, 0
    while index < count:
        raw, value, section, _, _, extra = struct.unpack_from("<8sIhHBB", data, table + 18 * index)
        if raw[:4] == b"\0\0\0\0":
            start = strings + struct.unpack_from("<I", raw, 4)[0]
            raw = data[start:data.index(b"\0", start)]
        if section > 0:
            size, offset = struct.unpack_from("<II", data, 20 + 40 * (section - 1) + 16)
            if offset:
                found[raw.rstrip(b"\0").decode().removeprefix("_")] = data[offset + value:offset + size]
        index += 1 + extra
    return found


HEADER = """#pragma once
#define GREETING "こんにちは"   // "quoted" comment, isn't code
#define JOIN(a, b) a b
#define STR(x) #x
#define XSTR(x) STR(x)
"""

# name, how the made-up source writes it, the string a Shift-JIS compiler would be given
STRINGS = [
    ("trail", '"表ソ能"', "表ソ能"),
    ("trail_end", '"表"', "表"),
    ("then_digits", '"あ123abc"', "あ123abc"),
    ("trigraph", '"??=??/??) え"', "??=??/??) え"),
    ("quotes", r'"\"お\\" "\'"', "\"お\\'"),
    ("adjacent", '"か" "0" /* " */ "き"', "か0き"),
    ("macro", 'JOIN(GREETING, "世界")', "こんにちは世界"),
    ("spliced", '"く\\\nけ"', "くけ"),
    ("kana", '"ｱｲｳ ①～−"', "ｱｲｳ ①～−"),
    ("raw", 'R"(こ\\n"\nさ)"', 'こ\\n"\nさ'),
    ("ucn", r'"\u3057"', "し"),
    ("stringified_name", "STR(plain)", "plain"),
]
CHARS = [("c_two", "'表'"), ("c_one", "'ｱ'"), ("c_mixed", "'aあ'")]


@unittest.skipUnless(CLANG, "the pinned clang is not installed (tools/setup.py)")
class Compiled(unittest.TestCase):
    """What clang makes of converted files is what a Shift-JIS compiler would have made of the originals."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        self.tree, self.out = self.root / "tree", self.root / "out"

    def write(self, name, text):
        path = self.tree / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")
        return path

    def compile(self, source, *extra, language="c++"):
        target = self.root / "t.o"
        standard = ["-std=c++17"] if language == "c++" else ["-std=gnu11"]
        command = [str(CLANG), "-x", language, *parse_petari.abi_flags(language == "c"), *standard, "-w", *extra,
                   "-c", "-o", str(target), source.as_posix()]
        result = subprocess.run(command, capture_output=True, encoding="utf-8", errors="replace")
        self.assertEqual(result.returncode, 0, result.stderr)
        return coff_symbols(target.read_bytes())

    def test_byte_identical(self):
        for language, suffix in (("c++", "cpp"), ("c", "c")):
            strings = [s for s in STRINGS if language == "c++" or s[0] != "ucn"]
            link = 'extern "C" ' if language == "c++" else ""
            lines = ['#include "h.h"']
            # sizeof catches a string that is too long, which comparing a prefix would miss.
            assertion = "static_assert" if language == "c++" else "_Static_assert"
            for name, written, meant in strings:
                lines.append(f"{link}const char {name}[] = {written};")
                lines.append(f'{assertion}(sizeof({name}) == {len(meant.encode("cp932")) + 1}, "{name}");')
            lines += [f"{link}const int {name} = {written};" for name, written in CHARS]
            wchar = "wchar_t" if language == "c++" else "__WCHAR_TYPE__"
            lines.append(f"{link}const {wchar} wide[] = L\"表あ\" \"い\";")
            lines.append(f"{link}const unsigned line = __LINE__;")
            self.write("src/h.h", HEADER)
            source = self.write(f"src/t.{suffix}", "\n".join(lines) + "\n")
            sjis.convert_tree(self.tree, self.out)
            symbols = self.compile(source, "-ivfsoverlay", (self.out / "overlay.yaml").as_posix(), language=language)
            for name, _, meant in strings:
                expected = meant.encode("cp932") + b"\0"
                self.assertEqual(symbols[name][:len(expected)], expected, f"{language} {name}")
            # Metrowerks puts the first byte highest, as clang does for 'ab'.
            for name, value in (("c_two", 0x955C), ("c_one", -79), ("c_mixed", 0x6182A0)):
                self.assertEqual(struct.unpack_from("<i", symbols[name])[0], value, f"{language} {name}")
            self.assertEqual(symbols["wide"][:8], "表あい\0".encode("utf-16-le"))
            self.assertEqual(struct.unpack_from("<I", symbols["line"])[0], "\n".join(lines).count("\n") + 1)

    def test_stringified_literal_keeps_its_bytes_when_expanded(self):
        # #x gives the literal's spelling, so it holds the escapes as text, not the characters.
        self.write("src/h.h", HEADER)
        source = self.write("src/t.cpp", '#include "h.h"\nextern "C" const char s[] = XSTR(GREETING);\n')
        sjis.convert_tree(self.tree, self.out)
        symbols = self.compile(source, "-ivfsoverlay", (self.out / "overlay.yaml").as_posix())
        self.assertTrue(symbols["s"].startswith(rb'"\202\261'))

    def test_overlay_reaches_every_kind_of_include(self):
        # Converted and unconverted files next to each other, found by quoted, "../" and <> includes.
        self.write("src/dir/main.cpp", '#include "plain.h"\n#include "../up.h"\n#include <lib.h>\n'
                   'extern "C" const char own[] = "あ";\nextern "C" const char file[] = __FILE__;\n')
        self.write("src/dir/plain.h", '#include "nested.h"\n')
        self.write("src/dir/nested.h", 'extern "C" const char nested[] = "い";\n')
        self.write("src/up.h", 'extern "C" const char up[] = "う";\n')
        self.write("include/lib.h", '#include "beside.h"\n// "え"\nextern "C" const char lib[] = "え";\n')
        self.write("include/beside.h", 'extern "C" const char beside[] = "ascii";\n')
        sjis.convert_tree(self.tree, self.out)
        source = self.tree / "src/dir/main.cpp"
        deps = self.root / "t.d"
        symbols = self.compile(source, "-ivfsoverlay", (self.out / "overlay.yaml").as_posix(),
                               "-I" + (self.tree / "include").as_posix(), "-MD", "-MF", deps.as_posix())
        for name, meant in (("own", "あ"), ("nested", "い"), ("up", "う"), ("lib", "え"), ("beside", "ascii")):
            self.assertTrue(symbols[name].startswith(meant.encode("cp932") + b"\0"), name)
        self.assertTrue(symbols["file"].startswith(source.as_posix().encode() + b"\0"))
        listed = deps.read_text(encoding="utf-8").replace("\\", "/")
        self.assertIn("src/dir/nested.h", listed)
        self.assertNotIn(self.out.as_posix() + "/tree", listed)


if __name__ == "__main__":
    unittest.main()
