#!/usr/bin/env python3
"""Write src/sdk/stubs.cpp: a stand-in for every function the game calls that nobody has written yet.

    python3 tools/stubs.py            link the debug build without stubs, take the linker's list of missing symbols, and
                                      write src/sdk/stubs.cpp and tools/checks/stubs.txt again
    python3 tools/stubs.py --check    both files agree, and what is left to write, by card

Stubs are weak, so a real function anywhere in src/ wins without any change here. Run this from time to time to drop the
stubs that lost. Signatures come from Petari's headers through clang. Don't edit stubs.cpp by hand: what a stub returns, and
which card replaces it, is decided in the tables below.
"""
import argparse
import collections
import json
import os
import re
import subprocess
import sys
from pathlib import Path

import parse_petari
import setup

REPO = Path(__file__).resolve().parent.parent
STUBS = REPO / "src" / "sdk" / "stubs.cpp"
LIST = REPO / "tools" / "checks" / "stubs.txt"

HEADERS = ["revolution.h", "revolution/aralt.h", "revolution/dsp.h", "revolution/dsp/dsp_task.h", "revolution/gd/GDTransform.h",
           "revolution/gx/GXRegs.h", "revolution/mem.h", "revolution/nwc24.h", "revolution/rso.h", "revolution/sc.h",
           "revolution/thp.h", "revolution/tpl.h", "revolution/vf.h", "RVLFaceLib.h", "nw4r/lyt/pane.h"]

# (card, what it covers, pattern for the names). The first match counts.
GROUPS = [
    ("Wii only", "Miis, mail, system settings, loadable modules, the Wii's menu and power button. D09 and S07 decide what stays",
     r"RFL|NWC24|SC[A-Z]|RSO|VF|OSReturnToMenu|OSRestart|OSRebootSystem|OSShutdownSystem|OSSetPowerCallback|OSGetResetButtonState"
     r"|OSRegisterVersion"),
    ("S01", "log and crash handler", r"OSReport|OSVReport|OSPanic|OSSetErrorHandler|OSFillFPUContext|PPCHalt|__OSFpscrEnableBits"),
    ("S03", "memory and caches", r"OS(Get|Set)(MEM2)?Arena|OSInitAlloc|OSProtectRange|MEM[A-Z]|DC[A-Z]|LC[A-Z]"),
    ("S04", "threads, messages, alarms, time", r"OS|PPC"),
    ("S06", "disc and archives", r"DVD|ARC"),
    ("S07", "saves", r"NAND"),
    ("S08", "video", r"VI"),
    ("G05", "GX", r"GX|gxfifo"),
    ("G06", "display lists written by the CPU", r"GD|__GD"),
    ("G07", "texture palettes", r"TPL"),
    ("G15", "movies", r"THP"),
    ("A02", "sound chip and its memory", r"AI|AR|DSP|__DSP"),
    ("A05", "sound for the Remote's speaker", r"WENC"),
    ("I02", "Remote and Nunchuk", r"KPAD|WPAD"),
    ("nobody", "game code Petari has no body for, and the meaning isn't established", r"_ZN"),
]

NO_CONTROLLER = "return WPAD_ERR_NO_CONTROLLER;"
NEVER = "__builtin_trap();  // never returns on the Wii"
# Bodies for the functions where doing nothing and returning 0 would hang, crash or lie. {name pattern: body}
BODIES = {
    r"OSGetTime": "static OSTime now; return now += OS_TIMER_CLOCK / 1000;  // moves 1 ms per call, so loops that wait end",
    r"OSGetTick": "static OSTick now; return now += OS_TIMER_CLOCK / 1000;  // the same",
    r"VIGetRetraceCount": "static u32 count; return ++count;  // loops wait for it to change",
    r"OSGetCurrentThread": "static OSThread thread; return &thread;  // callers look inside",
    r"OSGetCurrentContext": "static OSContext context; return &context;  // callers copy it",
    r"OSGetThreadPriority": "return 16;  // the usual priority",
    r"OSIsThreadTerminated": "return TRUE;  // no thread was ever started",
    r"OSReceiveMessage": "if ({1}) *{1} = nullptr; return FALSE;  // the queue is empty",
    r"OSInitAlloc": "return {0};  // the start of what is left; the game uses its own heaps",
    r"OSTicksToCalendarTime": "*{1} = OSCalendarTime();",
    r"OSPanic|PPCHalt|OSExitThread|OSRestart|OSRebootSystem|OSReturnToMenu|OSShutdownSystem": NEVER,
    r"DVDReadPrio": "return -3;  // canceled: with any other error the game tries again forever",
    r"DVDConvertPathToEntrynum|ARCConvertPathToEntrynum": "return -1;  // not found; 0 is the root folder",
    r"NANDGetLength": "*{1} = 0; return NAND_RESULT_NOEXISTS;",
    r"NAND(?!InitBanner)\w+": "return NAND_RESULT_NOEXISTS;  // 0 would mean it worked",
    r"NWC24GetErrorCode": "return 0;",
    r"NWC24\w+": "return NWC24_ERR_DISABLED;  // 0 would mean it worked",
    r"RFL(Init\w+|MakeIcon|GetAdditionalInfo|GetAsyncStatus)": "return RFLErrcode_NotAvailable;  // 0 would mean it worked",
    r"SCGetLanguage": "return SC_LANG_ENGLISH;  // 0 is Japanese",
    r"SCGetSoundMode": "return SC_SOUND_MODE_STEREO;  // 0 is mono",
    r"GXGetYScaleFactor": "return 1.0f;",
    r"GXGetNumXfbLines": "return {0};  // as many lines as were drawn",
    r"GXGetGPStatus": "*{0} = *{1} = *{4} = GX_FALSE; *{2} = *{3} = GX_TRUE;  // idle",
    r"GXReadXfRasMetric": "*{0} = *{1} = *{2} = *{3} = 0;",
    r"GXPeekZ": "*{2} = 0xFFFFFF;  // nothing in front",
    r"GXPeekARGB": "*{2} = 0;",
    r"GXGetFifoPtrs": "*{1} = *{2} = nullptr;",
    r"GXGetTexObjAll": "*{1} = nullptr; *{2} = *{3} = 0; *{4} = GX_TF_I4; *{5} = *{6} = GX_CLAMP; *{7} = GX_FALSE;",
    r"GXGetTexObjLODAll": "*{1} = *{2} = GX_NEAR; *{3} = *{4} = *{5} = 0.0f; *{6} = *{7} = GX_FALSE; *{8} = GX_ANISO_1;",
    r"GXGetProjectionv": "for (int i = 0; i < 7; ++i) {0}[i] = 0.0f;",
    r"GXGetViewportv": "for (int i = 0; i < 6; ++i) {0}[i] = 0.0f;",
    r"GXProject": "*{6} = *{7} = *{8} = 0.0f;",
    r"GDInitGDLObj": "{0}->start = {0}->ptr = static_cast<u8*>({1}); {0}->length = {2}; {0}->top = {0}->start + {2};  // inline code writes there",
    r"THPVideoDecode": "return -1;  // 0 would mean a picture came out",
    r"DSPCheckMailFromDSP": "return 1;  // loops wait for mail; there is always some",
    r"WPADProbe": "if ({1}) *{1} = WPAD_DEV_NOT_FOUND; " + NO_CONTROLLER,
    r"WPAD(GetInfoAsync|ControlSpeaker|SendStreamData)": NO_CONTROLLER,
}

# Variables, by hand. {name: definition}
DATA = {
    "__OSFpscrEnableBits": "u32 __OSFpscrEnableBits;",
    "__GDCurrentDL": "GDLObj* __GDCurrentDL;",
    "__DSP_first_task": "DSPTaskInfo* __DSP_first_task;",
    "__DSP_curr_task": "DSPTaskInfo* __DSP_curr_task;",
    "gxfifo": "volatile PPCWGPipe gxfifo;  // only written to",
    "GXNtsc480Int": """GXRenderModeObj GXNtsc480Int = {  // not a stub: the SDK's values
    VI_TVMODE_NTSC_INT, 640, 480, 480, 40, 0, 640, 480, VI_XFBMODE_DF, GX_FALSE, GX_FALSE,
    {{6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}},
    {8, 8, 10, 12, 10, 8, 8}};""",
}

# C++ functions, by hand. {mangled name: definition}
CPLUSPLUS = {
    "_ZN4nw4r3lyt4PaneC2Ev": """// Only two Picture constructors use it. Neither is on the disc, and nothing calls them.
#ifndef GXB_HOST  // it needs the rest of the class, and the host build has no game yet
GXB_STUB(_ZN4nw4r3lyt4PaneC2Ev) nw4r::lyt::Pane::Pane() { said__ZN4nw4r3lyt4PaneC2Ev(); Init(); }
#endif""",
}

HEAD = """// Stand-ins for the functions the game calls that nobody has written yet. Written by tools/stubs.py; don't edit.
//
// A stub logs its name the first time and does nothing. It returns 0 unless its line says why not. Every one is weak: define
// the real function in any other file and it replaces the stub. That only works in an object file without LTO, which
// cmake/petari.cmake takes care of.
//
// Each sits in a section named after it, which is how tools/checks finds stubs in a build (docs/toolchain.md, "Checks").
"""

MACROS = """
#ifdef GXB_HOST
namespace gxb::host { void log_line(const char* format, ...); }  // src/host/log.cpp
extern "C" __attribute__((weak)) void gxb_log_stub(const char* name) { gxb::host::log_line("stub: %s", name); }
#else
extern "C" void gxb_log_stub(const char* name);  // src/hw/main.cpp
#endif

// said_X() is a function of its own because the linker only drops unused code that is inline or in a section named by the
// compiler. So a stub that lost to a real function leaves nothing behind.
#define GXB_STUB(name)                                                                      \\
    inline __attribute__((noinline, section(".text$gxbstub$" #name))) void said_##name() {  \\
        static bool said;                                                                   \\
        if (!said) {                                                                        \\
            said = true;                                                                    \\
            gxb_log_stub(#name);                                                            \\
        }                                                                                   \\
    }                                                                                       \\
    __attribute__((weak, noinline))
#define GXB_DATA __attribute__((weak))

extern "C" {
"""


def missing_symbols():
    """What the linker can't find when there are no stubs."""
    kept = STUBS.read_bytes() if STUBS.exists() else None
    STUBS.parent.mkdir(parents=True, exist_ok=True)
    STUBS.write_text("// tools/stubs.py is at work\n", encoding="utf-8", newline="\n")
    try:
        result = subprocess.run([sys.executable, str(REPO / "tools" / "build.py"), "--debug"], capture_output=True,
                                encoding="utf-8", errors="replace")
    finally:
        if kept is not None:
            STUBS.write_bytes(kept)
    output = result.stdout + result.stderr
    # C names have one underscore more in the object files. C++ names are printed the way they are written in the source.
    names = {name[1:] if name.startswith("_") else name for name in re.findall(r"error: undefined symbol: (.+)", output)}
    other = [line for line in re.findall(r"^.*error: .*$", output, re.MULTILINE)
             if "undefined symbol: " not in line and "linker command failed" not in line]
    if other or (result.returncode and not names):
        sys.exit("the build fails for another reason:\n" + "\n".join(other[:10] or output.splitlines()[-10:]))
    return {CPLUSPLUS_NAMES.get(name, name) for name in names}


CPLUSPLUS_NAMES = {"nw4r::lyt::Pane::Pane()": "_ZN4nw4r3lyt4PaneC2Ev"}


def declarations(names):
    """{name: (return type, [(parameter type, parameter name)])} as Petari's headers write them."""
    source = "".join(f"#include <{header}>\n" for header in HEADERS)
    clang = setup.tool_dir(setup.load_pins(), "llvm") / "bin" / ("clang++.exe" if os.name == "nt" else "clang++")
    result = subprocess.run([str(clang), "-x", "c++", *parse_petari.flags_for(), "-fsyntax-only", "-Xclang", "-ast-dump=json", "-"],
                            input=source, capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode:
        sys.exit(result.stderr)
    found, todo = {}, [json.loads(result.stdout)]
    while todo:
        node = todo.pop()
        if node.get("kind") in ("TranslationUnitDecl", "LinkageSpecDecl"):
            todo += node.get("inner", [])
        elif node.get("kind") == "FunctionDecl" and node["name"] in names and node["name"] not in found:
            # "int (const char *, ...)": the return type is what stands before the parameters.
            text = node["type"]["qualType"]
            parameters = [(p["type"]["qualType"], p.get("name")) for p in node.get("inner", []) if p["kind"] == "ParmVarDecl"]
            if text.endswith("...)"):
                parameters.append(("...", None))
            depth = 0
            for at in range(len(text) - 1, -1, -1):
                depth += {")": 1, "(": -1}.get(text[at], 0)
                if depth == 0:
                    break
            found[node["name"]] = text[:at].strip(), parameters
    return found


def declare(kind, name):
    """'type name' in C's order, for pointers to functions and arrays too."""
    kind = re.sub(r"(?<=\w) (?=[*&])", "", kind)
    pointer = re.search(r"\(\*+(?=\))", kind)
    if pointer:
        return kind[:pointer.end()] + name + kind[pointer.end():]
    return f"{kind} {name}".rstrip()


def write_function(name, returns, parameters):
    body = next((body for pattern, body in BODIES.items() if re.fullmatch(pattern, name)), None)
    names = [given or f"arg{i}" for i, (_, given) in enumerate(parameters)]
    if body:
        for i, given in enumerate(names):
            body = body.replace("{%d}" % i, given)
    elif returns == "void":
        body = ""
    else:
        body = "return nullptr;" if returns.endswith("*") or "Callback" in returns or "Handler" in returns or "Ptr" in returns else "return 0;"
    code, comment, why = body.partition("  // ")
    # Parameters the body doesn't use stay unnamed.
    listed = ", ".join(kind if kind == "..." else declare(kind, given if re.search(rf"\b{given}\b", code) else "")
                       for (kind, _), given in zip(parameters, names))
    text = f"GXB_STUB({name}) {declare(returns, name)}({listed}) {{ said_{name}(); {code}".rstrip() + " }"
    return text + (f"  // {why}" if comment else "")


def group_of(name):
    for group in GROUPS:
        if re.match(group[2], name):
            return group
    sys.exit(f"{name} belongs to no card: add it to GROUPS in tools/stubs.py")


def write(names):
    known = declarations(names)
    lost = sorted(name for name in names if name not in known and name not in DATA and name not in CPLUSPLUS)
    if lost:
        sys.exit("not in the headers tools/stubs.py reads, so their signatures are unknown: " + ", ".join(lost))
    groups = collections.OrderedDict((group, []) for group in GROUPS)
    for name in sorted(names):
        groups[group_of(name)].append(name)
    text = [HEAD + "".join(f"#include <{header}>\n" for header in HEADERS) + MACROS]
    listed = ["# Functions that may be stubs in the XBE. One per line, as the linker spells them; # starts a comment.",
              "# Written by tools/stubs.py with src/sdk/stubs.cpp. docs/toolchain.md says how the check finds them in a build."]
    for (card, what, _), members in groups.items():
        functions = [name for name in members if name not in DATA]
        if members:
            text.append(("\n}  // extern \"C\"\n" if card == GROUPS[-1][0] else "") + f"\n// --- {card}: {what} ({len(functions)}) ---\n")
            listed += ["", f"# {card}: {what}"] if functions else []
        for name in members:
            if name in DATA:
                text.append("GXB_DATA " + DATA[name])
            else:
                text.append(CPLUSPLUS.get(name) or write_function(name, *known[name]))
        listed += functions
    STUBS.write_text("\n".join(text) + "\n", encoding="utf-8", newline="\n")
    LIST.write_text("\n".join(listed) + "\n", encoding="utf-8", newline="\n")
    report()


def report():
    """How many stubs each card has left. Fails if the two files don't agree."""
    text = STUBS.read_text(encoding="utf-8")
    made = re.findall(r"^GXB_STUB\((\w+)\) ", text, re.MULTILINE)
    listed = [line for line in LIST.read_text(encoding="utf-8").splitlines() if line and not line.startswith("#")]
    counts = collections.Counter(group_of(name)[0] for name in made)
    print(f"{len(made)} stubs: " + ", ".join(f"{card} {counts[card]}" for card, *_ in GROUPS if counts[card]))
    if sorted(made) != sorted(listed):
        sys.exit("src/sdk/stubs.cpp and tools/checks/stubs.txt differ. Run tools/stubs.py.")


def main():
    parser = argparse.ArgumentParser(description="Write src/sdk/stubs.cpp from the linker's list of missing functions.")
    parser.add_argument("--check", action="store_true", help="only compare the two files and count")
    if parser.parse_args().check:
        report()
    else:
        write(missing_symbols())


if __name__ == "__main__":
    try:
        main()
    except (setup.SetupError, OSError) as error:
        sys.exit(f"stubs: {error}")
