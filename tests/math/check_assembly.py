#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fails if a function in the game has PowerPC assembly and no other body, or calls SDK math that src/math/ lacks.

    python3 tests/math/check_assembly.py       needs tools/petari.py sync. test_math.py runs it too

Such a function compiles quietly and does nothing, because the assembly is inside #ifdef __MWERKS__.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PETARI = ROOT / "third_party" / "petari"
FOLDERS = ["src/Game", "src/JSystem", "src/nw4r", "include", "libs/JSystem/include", "libs/nw4r/include", "libs/RVL_SDK/include", "libs/Runtime/include",
           "libs/MSL_C/include", "libs/MSL_C++/include"]

# Where doing nothing is right. An entry that no longer matches anything is an error.
HARMLESS = {
    "libs/RVL_SDK/include/revolution/os/OSFastCast.h": "sets up the Wii's quantization registers",
    "src/JSystem/J3DGraphBase/J3DSys.cpp": "the same setup again",
    "libs/JSystem/include/JSystem/J3DGraphBase/J3DTransform.hpp": "operator=: the compiler's own does the same",
    "src/nw4r/db/db_assert.cpp": "reads the stack pointer for a PowerPC stack trace",
    "libs/Runtime/include/runtime.h": "declares Metrowerks' run-time functions; clang has its own",
}

KNOWN = {"__MWERKS__": 0, "GXB_PORT": 1, "__cplusplus": 201703, "VERSION": 1, "RMGJ01": 0, "RMGE01": 1, "RMGP01": 2, "RMGK01": 3, "SHIELD": 4}
ASSEMBLY = re.compile(r"\b(__asm|asm|__asm__)\b")
SDK_MATH = re.compile(r"\b((?:PS|C_)(?:MTX|VEC|QUAT)\w+|VEC[A-Z][a-z]\w+|MTX[A-Z][a-z]\w+)\s*\(")
WORDS = {"if", "for", "while", "switch", "return", "sizeof", "asm", "__asm"}


def condition(kind, text):
    """True, False, or None when it depends on something we don't know."""
    if kind in ("ifdef", "ifndef"):
        text = ("" if kind == "ifdef" else "!") + f"defined({text.split()[0]})"
    results = set()
    for unknown in (0, 1):
        value = re.sub(r"defined\s*\(?\s*(\w+)\s*\)?", lambda m: str(int(bool(KNOWN[m[1]]))) if m[1] in KNOWN else str(unknown), text)
        value = re.sub(r"\b[A-Za-z_]\w*\b", lambda m: str(KNOWN.get(m[0], unknown)), value)
        value = value.replace("&&", " and ").replace("||", " or ")
        value = re.sub(r"!(?!=)", " not ", value)
        try:
            results.add(bool(eval(value, {"__builtins__": {}})))
        except Exception:
            return None
    return results.pop() if len(results) == 1 else None


def without_comments(text):
    return re.sub(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"', lambda m: "\n" * m[0].count("\n") if m[0][0] == "/" else '""', text, flags=re.DOTALL)


def defined_functions(text):
    """Names of the functions with a body in this text."""
    found = set()
    for match in re.finditer(r"([\w~]+|operator\s*[^\s\w(]+)\s*\(", text):
        if match[1] in WORDS:
            continue
        depth, at = 1, match.end()
        while depth and at < len(text):
            depth += {"(": 1, ")": -1}.get(text[at], 0)
            at += 1
        if re.match(r"[\s\w]*\{", text[at:]):
            found.add(match[1])
    return found


class Group:
    """One #if ... #endif."""

    def __init__(self, line):
        self.line, self.taken = line, False
        self.hidden, self.visible, self.on = [], [], True


def scan(text):
    """(lines our compiler sees, [(line, problem)])"""
    seen, problems, stack = [], [], []
    for number, line in enumerate(without_comments(text).replace("\\\n", " ").splitlines(), 1):
        directive = re.match(r"\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b\s*(.*)", line)
        if directive:
            kind, rest = directive.groups()
            if kind.startswith("if"):
                stack.append(Group(number))
            if kind == "endif":
                if stack:
                    problems += judge(stack.pop())
                continue
            if not stack:
                continue
            group = stack[-1]
            value = None if kind == "else" else condition("if" if kind == "elif" else kind, rest)
            group.on = not group.taken if kind == "else" else value is not False and not group.taken
            group.taken |= value is True
            continue
        outer = all(group.on for group in stack[:-1])
        if outer and stack:
            (stack[-1].visible if stack[-1].on else stack[-1].hidden).append(line)
        for depth, group in enumerate(stack[:-1]):
            if all(g.on for g in stack[:depth]):
                (group.visible if all(g.on for g in stack[depth:]) else group.hidden).append(line)
        if all(group.on for group in stack):
            seen.append(line)
            if ASSEMBLY.search(line) and not re.search(r"#\s*(define|undef)", line):
                problems.append((number, "assembly that is not inside #ifdef __MWERKS__"))
    return "\n".join(seen), problems


def judge(group):
    hidden, visible = "\n".join(group.hidden), "\n".join(group.visible)
    if not ASSEMBLY.search(hidden):
        return []
    if not re.sub(r"^\s*#.*$", "", visible, flags=re.MULTILINE).strip():
        return [(group.line, "assembly and nothing for other compilers")]
    lost = defined_functions(hidden) - defined_functions(visible)
    return [(group.line, f"{name} has a body only for Metrowerks") for name in sorted(lost)]


def check(petari=PETARI, kernels=ROOT / "src/math", folders=FOLDERS, harmless=HARMLESS):
    problems, used, seen = [], set(), {}
    for folder in folders:
        for path in sorted((petari / folder).rglob("*")):
            if path.suffix not in (".cpp", ".c", ".hpp", ".h", "") or not path.is_file():
                continue
            name = path.relative_to(petari).as_posix()
            seen[name], found = scan(path.read_text(encoding="utf-8", errors="replace"))
            if found and name in harmless:
                used.add(name)
            else:
                problems += [f"{name}:{line}: {text}" for line, text in found]
    problems += [f"{name}: listed in HARMLESS, but there is nothing to excuse" for name in sorted(set(harmless) - used)]

    bodies = {}
    for name, text in seen.items():
        if SDK_MATH.search(text):
            bodies[name] = {function for function in defined_functions(text) if SDK_MATH.match(function + "(")}
    have = set().union(*bodies.values()) if bodies else set()
    for path in kernels.glob("*.c"):
        have |= defined_functions(without_comments(path.read_text(encoding="utf-8")))
    macros = dict(re.findall(r"#\s*define\s+(\w+)\s+(\w+)\s*$", seen.get("libs/RVL_SDK/include/revolution/mtx.h", ""), re.MULTILINE))
    missing = {}
    for name, text in seen.items():
        if name.startswith("libs/RVL_SDK/"):
            continue  # declarations
        for call in SDK_MATH.findall(text):
            if macros.get(call, call) not in have:
                missing.setdefault(call, name)
    problems += [f"{name}: calls {call}, which src/math/ doesn't have" for call, name in sorted(missing.items())]
    return problems


def main():
    if not (PETARI / "src").is_dir():
        sys.exit("third_party/petari is missing. Run tools/petari.py sync first.")
    problems = check()
    print("\n".join(problems) if problems else "Every function with PowerPC assembly has another body.")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
