"""Builds tests/mem/heaps_test.cpp: Petari's heaps, our memory code and the host build's pools as a 32-bit Linux program.

Uses the pinned tools and the Linux libraries that tools/build_host.py installs, so it links on every system.
"""
import concurrent.futures
import os
import subprocess
import sys
from pathlib import Path

import build_host
import parse_petari
import setup

ROOT = Path(__file__).resolve().parents[2]
PETARI = ["src/JSystem/JKernel/JKRHeap.cpp", "src/JSystem/JKernel/JKRExpHeap.cpp", "src/JSystem/JKernel/JKRSolidHeap.cpp",
          "src/JSystem/JKernel/JKRUnitHeap.cpp", "src/JSystem/JKernel/JKRDisposer.cpp", "src/JSystem/JSupport/JSUList.cpp",
          "src/Game/System/HeapMemoryWatcher.cpp", "src/Game/System/Overwrite.cpp"]  # it has the game's versions of three heap functions; the linker drops the rest
OURS = ["src/sdk/mem/pools.cpp", "src/sdk/mem/arena.cpp", "src/sdk/mem/heaps.cpp", "src/sdk/mem/let_go.cpp", "src/sdk/mem/beside.cpp"]


def port_flags(clang_include, sysroot):
    """As in cmake/host.cmake, for files that see Linux's headers."""
    return [*build_host.host_flags(parse_petari.abi_flags(), False), "-std=c++17", "-fgnuc-version=4.2.1", "-Wall", "-Wextra",
            "-isystem", clang_include, "-isystem", sysroot / "include" / "i386-linux-gnu", "-isystem", sysroot / "include",
            "-I", ROOT / "include", "-I", ROOT / "src"]


def build(out):
    """The program, or None if a tool or library isn't installed. A file that doesn't compile is an error."""
    llvm = setup.tool_dir(setup.load_pins(), "llvm")
    exe = ".exe" if os.name == "nt" else ""
    clang, sysroot = llvm / "bin" / f"clang++{exe}", build_host.sysroot_dir()
    if not (clang.exists() and (sysroot / "lib").exists() and (parse_petari.PETARI / PETARI[0]).exists()):
        return None
    game = ["-DGXB_HOST=1", "-I", ROOT / "src", "-Wno-unknown-pragmas"]
    jobs = [(parse_petari.PETARI / path, build_host.petari_flags()) for path in PETARI]
    jobs += [(ROOT / path, [*build_host.sdk_flags(), *game, "-Werror"]) for path in [*OURS, "tests/mem/heaps_test.cpp"]]
    jobs += [(ROOT / "src/host/pools.cpp", [*port_flags(llvm / "lib/clang/24/include", sysroot), "-Werror"]),
             (ROOT / "src/host/runtime.cpp", port_flags(llvm / "lib/clang/24/include", sysroot))]
    folder = out / "heaps"
    folder.mkdir(parents=True, exist_ok=True)

    def run(command):
        result = subprocess.run([str(word) for word in command], capture_output=True, text=True)
        if result.returncode:
            print(result.stdout + result.stderr, file=sys.stderr)
            raise RuntimeError(f"failed: {Path(command[-1]).name}")

    def compile_one(job):
        source, flags = job
        target = folder / f"{source.parent.name}-{source.stem}.o"  # there are two pools.cpp
        run([clang, *flags, "-O1", "-g1", "-c", "-o", target, source])
        return target

    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        objects = list(pool.map(compile_one, jobs))
    lib, program = sysroot / "lib", out / "heaps_test"
    run([clang, "--target=i686-linux-gnu", "-nostdlib", "-no-pie", f"--ld-path={llvm / 'bin' / ('ld.lld' + exe)}",
         f"-Wl,--dynamic-linker={lib / 'ld-linux.so.2'}", f"-Wl,-rpath,{lib}", "-Wl,-z,noexecstack", "-Wl,--error-limit=0", "-Wl,--gc-sections",
         lib / "crt1.o", lib / "crti.o", *objects, lib / "libclang_rt.builtins-i386.a", lib / "libm.so.6", lib / "libc.so.6",
         lib / "libc_nonshared.a", lib / "ld-linux.so.2", lib / "libgcc_s.so.1", lib / "crtn.o", "-o", program])
    return program
