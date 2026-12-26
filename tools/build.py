#!/usr/bin/env python3
"""Build build-xbox/default.xbe with the pinned tools. Run tools/setup.py first.

For now this builds the proven example in tests/toolchain/. F02 replaces the inside with CMake.
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
from pathlib import Path

import setup

REPO = Path(__file__).resolve().parent.parent
TARGET = ["-target", "i686-pc-windows-gnu", "-march=pentium3", "-flto=thin"]
COMPILE = [
    *TARGET, "-std=c++17", "-O2", "-mlong-double-64", "-fdwarf-exceptions", "-fno-exceptions", "-fcheck-new",
    "-fno-rtti", "-fno-stack-protector", "-fms-extensions", "-fms-compatibility", "-femulated-tls", "-nostdinc",
    "-include", "picolibc.h", "-D_XBOX", "-DXBOX",
]
# Not libcpp.lib: it carries about 200 KB of exception tables. libcppnothrow.lib is the same library without them.
LIBRARIES = ["cppnothrow", "c", "xapi", "d3d8", "xgraphics", "kernel"]


def run(command, **options):
    result = subprocess.run([str(c) for c in command], **options)
    if result.returncode:
        sys.exit(f"build failed: {Path(command[0]).name} returned {result.returncode}")


def build(source, out):
    pins = setup.load_pins()
    tools = {name: setup.tool_dir(pins, name) for name in ("llvm", "rxdk", "dotnet", "sdk")}
    missing = [name for name, path in tools.items() if not path.exists()]
    if missing:
        sys.exit(f"missing tools: {', '.join(missing)}. Run tools/setup.py first.")
    exe = ".exe" if os.name == "nt" else ""
    clang = tools["llvm"] / "bin" / f"clang++{exe}"
    clang_lib = tools["llvm"] / "lib" / "clang" / "24"
    lib = tools["sdk"] / "lib"

    # Start clean, so a failed build can't leave an old XBE that looks new.
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)

    # Relative source path: absolute ones would make the XBE differ between computers.
    run([clang, *COMPILE, "-isystem", tools["sdk"] / "include", "-isystem", clang_lib / "include",
         "-c", source.relative_to(REPO).as_posix(), "-o", out / "main.o"], cwd=REPO)
    run([clang, *TARGET, "-nostdlib", "-nostartfiles", out / "main.o",
         "-Wl,--whole-archive", lib / "libcompat.lib", "-Wl,--no-whole-archive",
         "-Wl,--start-group", *(lib / f"lib{name}.lib" for name in LIBRARIES),
         clang_lib / "lib" / "windows" / "libclang_rt.builtins-i386.a", "-Wl,--end-group",
         "-Wl,--image-base=0x10000", "-Wl,--gc-sections", "-Wl,--no-insert-timestamp", "-Wl,--build-id=none",
         # Without this, ThinLTO silently uses a kind of thread-local storage the Xbox lacks.
         "-Wl,-mllvm,-emulated-tls",
         f"-Wl,-Map={out / 'default.map'}", f"--ld-path={tools['llvm'] / 'bin' / f'ld.lld{exe}'}",
         "-e", "start", "-o", out / "main.exe"])
    xbe = out / "default.xbe"
    # /LIMITMEM sets the XBE's 64 MB flag. Never build without it.
    run([tools["rxdk"] / "tools" / f"imagebld{exe}", f"/in:{out / 'main.exe'}", f"/out:{xbe}", "/LIMITMEM", "/nologo"],
        env={**os.environ, "DOTNET_ROOT": str(tools["dotnet"])})
    data = xbe.read_bytes()
    if data[:4] != b"XBEH":
        sys.exit("build failed: imagebld did not write an XBE")
    if not int.from_bytes(data[0x124:0x128], "little") & 4:
        sys.exit("build failed: the XBE's 64 MB flag is not set")
    print(f"{xbe}: {len(data)} bytes, SHA-256 {hashlib.sha256(data).hexdigest()}")


if __name__ == "__main__":
    argparse.ArgumentParser(description="Build build-xbox/default.xbe.").parse_args()
    try:
        build(REPO / "tests" / "toolchain" / "main.cpp", REPO / "build-xbox")
    except setup.SetupError as error:
        sys.exit(f"build failed: {error}")
