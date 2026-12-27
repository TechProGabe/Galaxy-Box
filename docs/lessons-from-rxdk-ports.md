# Lessons from Team Resurgent's ports

Read from the source of Majoras-X (`05f60eb9`), Banjo-Kazooie-X (`64a80fe2`), Ocarina-Of-Time-X, Dethrace-X, Star-Fox-64-X, SSB-X,
Diddy-Kong-Racing-X, Mario-Kart-64-X and Flycast-X on 2026-12-26. Numbers are theirs unless marked **ours**. Several of these repos have no
license file, so take the idea and write our own code.

## Memory

| lesson | from | what we do |
|---|---|---|
| Pools inherited from the original are far too big. An audio pool of 755 KB used 49 to 53 KB; they cut it to 192 KB | Majoras-X `session_config.c` | Log the peak of every pool, then size it from the peak (M04) |
| Free at every scene change whatever nothing holds, and log KB freed and KB kept | Banjo `ResourceMgr_XboxFreeUnused` | Same line in our log at each change; "kept" must not creep up (M02, M05) |
| That sweep once freed sound data the music thread was still reading, and crashed | Banjo `audio_instruments.c` | Sound and GPU both hold references; free only when both let go (M05, A04) |
| A thread's whole stack is committed. Helper threads get 16 KB, the main thread 256 KB | Banjo `lhx_thread.h`, `build.py` | Every thread names its stack size; measure use with a fill pattern (S04) |
| Debug buffers are allocated only when logging is on; menu fonts and shapes are freed when the menu closes | Majoras-X `lusx_debug.cpp`, `lusx_overlay.cpp` | Same rule for anything not needed every frame |
| Rarely used data stays packed in RAM and is unpacked on use | Dethrace-X `xbox_lz.c` | Option for always-loaded files (M03) |
| The access-violation handler can commit pages on first touch and continue | Flycast-X `xbox_fault_handler.cpp` | Shows that M08's disc-backed pages can work under RXDK |
| Reading each small file separately cost hundreds of reads a scene; one shared block cache made it a few dozen | Majoras-X `lusx_zip.c` | The pack is laid out in load order and read in big blocks (P01, S05) |

## Image size

| lesson | from | what we do |
|---|---|---|
| ThinLTO import limit 10. The default 100 grew Prime-X's code by 37% | all three Zelda/Banjo builds | 10. **Ours**, on 1,142 Petari files: 1,023 KB at 10, 1,168 KB at 30, 1,279 KB at 100 |
| Exception tables can dwarf the code: 18.5 MB in Ocarina, 17.5 of it for functions the linker had already dropped | Ocarina-Of-Time-X `build.py` | No exceptions or RTTI anywhere. **Ours**: Petari then has no `.eh_frame` at all. CI fails if one appears |
| Cold C++ at `-Os`, normal code at `-O2`, only the renderer at `-O3` | all | Same |

## Speed

| lesson | from | what we do |
|---|---|---|
| RXDK's `memcmp`, `memmove` and `memset` are one `rep` byte instruction. So is the pinned RXDK's `memcpy`, which that port calls good | Majoras-X `lusx_string.c` | Our own four (O12), integer-only because D3D and DirectSound call them too |
| `-ffreestanding` or `-fno-builtin` turns every `sqrtf`, `fabsf` and small copy into a call | `build.py` | Never on game code. Add `-fno-math-errno` |
| Shader constants were the biggest part of drawing: 3 to 3.75 ms a frame on a 733 MHz machine | `gfx_direct3d8.cpp` | Keep a copy, send only what changed (G03) |
| With the default 512 KB push buffer the CPU waited up to 5.7 ms a frame for room | `gfx_xbox.cpp` | 1 MB, and log time spent waiting (G03) |
| Vertices were read from main memory at a cache miss per 32 bytes: the Pentium III doesn't prefetch by itself | same | `prefetchnta` one draw ahead; better, don't touch vertices on the CPU |
| Big faint smoke quads took one scene from 50 to 94 ms with the CPU idle | same | Alpha test drops pixels too faint to see, on every blended particle (G09, O10) |
| Reading back depth stalled everything | same | Take the last frame's answer; wait only every eighth time (G14) |
| Frame buffers may not be tiled. Turning it on gave +11% at 720p on Melee-X | same | Log the tile setup at boot and fail the test build if color or depth isn't tiled (G03) |
| One `DrawVerticesUP` call that nears the push buffer's size hangs the GPU | Mario-Kart-64-X `gfx_nv2a.cpp` | We use buffers; any immediate draw is split at 6,144 vertices |
| Heap calls per tick are counted and timed | Majoras-X `xbox_glue.cpp` | Test builds show the count. Target: zero in steady play |

## Traps with this toolchain

- Functions the compiler calls by itself (`memcpy`, `memset`) must be built **without** LTO, or the linker drops them.
- Pass `-Wl,-mllvm,-emulated-tls` at link time too. Without it LTO silently switches to a kind of thread-local storage the Xbox lacks.
- `-mno-ms-bitfields` gives GCC's bit-field layout; this target's default is Microsoft's. Pick one in D07 and use it everywhere.
- **Ours**: RXDK's threads have no exception handler, and `SetUnhandledExceptionFilter` does nothing. A crash in a thread that doesn't start in
  `gxb_crash_guard()` (S01) is a silent freeze.
- **Ours**: Direct3D takes one vertical blank callback. Whoever sets it must also call `gxb_clock_vblank()` (S02).
- **Ours**: never call in the push buffer. The chip comes back once and stops at the second call; only the console shows it
  ([renderer.md](renderer.md), "The GPU can't call"). Jumps are fine.
- `CreateFile` crashes on a `std::thread` thread. Do file work only on `CreateThread` threads.
- **Ours**: RXDK's `libcpp.lib` carries about 200 KB of exception tables; `libcppnothrow.lib` and every other library we link has none. Link only
  the second. It has only `new` and `delete`; `cmake/cxxabi.cpp` supplies the few other C++ symbols the USB pad code needs (F02).
- `imagebld` keeps every section. The training build has to clear the preload flag on the profile's name and record sections, or they eat RAM.

## Finding hangs

Majoras-X keeps a one-sector "black box" on disk, rewritten in place every second without caching, with the last step and free memory.
After a hard lock it still says where the game was. S01 does this too. Its watchdog also flashes the front LED after 10 seconds without a frame; ours
did until December 2026, and no longer does, because that got in the way of modchips.

## Changing the frame rate smoothly

For the 60 fps mode (O11), Majoras-X's rule works: step down only after 20 ticks that are 20% over budget, step up after 10 that would
fit, and if the GPU was the cause don't try again for 5 seconds.
