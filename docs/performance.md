# Performance

## Target

Locked 30 fps drawn at 480 on a stock 733 MHz console, with 60 game steps a second. "Locked" means 99% of
frames within 33.3 ms over a scripted run. Measured on a console only.

| in 33.3 ms | budget |
|---|---|
| Two game steps: actors, collision, player, camera | 14 ms |
| Animation and bone matrices | 5 ms |
| Building the draw | 7 ms |
| Sound, files, pads | 2 ms |
| Spare | 5 ms |
| GPU, in parallel | 28 ms |

These are targets, not measurements. Prime-X, for scale, draws 39 to 51 fps at 480i on stock consoles.

## Compiler: everything on

Release builds use all of this. Each step lands as its own commit with size and speed before and after.

| what | how | note |
|---|---|---|
| **ThinLTO** | `-flto=thin`, `-Wl,-mllvm,-import-instr-limit=10`, `-Wl,-mllvm,-emulated-tls`, bitcode cached in CI | Tested on 1,142 Petari files: 1,023 KB of code at limit 10, 1,168 at 30, 1,279 at the default 100. Team Resurgent's ports use 10 too |
| **PGO** | instrument, play a fixed route, `-fprofile-use` | +11.6% on Melee-X. Details below |
| **Whole-program devirtualization** | `-fwhole-program-vtables -fsplit-lto-unit`, hidden visibility | The game is thousands of virtual calls. Tested: links with ThinLTO and turned 1,649 calls into direct ones in 1,142 files. That link's code was also 63% bigger, so judge it on the full game, and never on a partial link: it assumes it sees every class |
| **Per-file levels** | `-O3` for the hot list, `-O2` default, `-Os` for cold files | PGO also picks cold code by itself; keep the XBE under 7.5 MB |
| **SSE math** | `-march=pentium3 -mfpmath=sse` | `float` only. `double` still uses the slow x87 path; Game and JSystem mention it on just 17 lines, so check each |
| **Math flags** | `-fno-math-errno -fno-trapping-math -fno-signed-zeros` | not `-ffast-math` in game logic: it can change physics |
| **Flush denormals** | set FTZ in every thread's `MXCSR` | the usual setup on this PowerPC family, and avoids huge stalls |
| **Fold identical data** | `--icf=safe` | Tested: saves 33 KB of strings in 1,142 files. It folds **no code** on this target, even with `=all`. `-enable-merge-functions` saved only 4 KB |
| **Function order** | link order from the profile | Melee-X saw no gain once PGO was on; test, don't assume |
| **Calls** | `-mregparm=3` or `fastcall` on hot internal functions, `-fomit-frame-pointer` | not across RXDK library calls |
| **Alignment** | 16-byte stacks and matrices; loops aligned in hot files only | SSE faults on unaligned data |
| **Dead code** | `-ffunction-sections -fdata-sections`, `--gc-sections` | |
| **No exceptions, no RTTI** | `-fno-exceptions -fno-rtti` everywhere, libraries included | no unwind tables in RAM; CI fails if `.eh_frame` appears |
| **Fast string routines** | our own `memcmp`, `memmove`, `memset`, built without LTO | RXDK's run a byte at a time (O12) |

### PGO

Tested on Linux with RXDK's clang and 1,142 Petari files, except step 2, which needs a console (made-up counts stood in for it):
the instrumented files link, the counts convert and merge, and the compiler uses them with ThinLTO.

1. `release.yml` with `pgo=gen` makes an instrumented XBE.
2. The owner plays the route in `docs/pgo-route.md` on a console; counters save to the hard drive every 30 seconds.
3. `tools/pgo.py merge` turns them into `port/pgo/galaxy.profdata`, which is committed. It holds function names, hashes and counts.
4. Every release build uses it. Retrain after big changes to hot code.

Merging runs in Actions, so nobody needs `llvm-profdata` on their own computer. Details for O13 and O03:

- Compile with `-fprofile-generate -mllvm -disable-vp -mllvm -static-func-full-module-prefix=false`. The last flag keeps the profile valid on any
  computer; pass it with `-fprofile-use` too.
- There is no profile runtime. We define `__llvm_profile_runtime` and two marker variables, in sections `.lprfc$A` and `.lprfc$Z`, that
  bracket the counters. The console saves only those bytes. Names and records are read from the `.exe` on the PC.
- Clang 24 emits raw profile version 11 with 56-byte records. `llvm-profdata` 22 reads version 10 with 48-byte ones. Drop the two new fields
  (4 bytes at offset 24, 2 at offset 46) and recompute each record's counter offset. Version 23 refused both the converted file and our
  unconverted attempt, so pin **22.1.8** (conda-forge `llvm-tools-22` and `libllvm22`, 70 MB together).
- The training build is bigger: code +42%, plus counters (390 KB for these files). Names and records (2.1 MB here) must not be
  loaded: clear their preload flag in the XBE. The training build still has to run on 64 MB.

## Hand-written code

Only after the profiler points there. Each has a plain C version and a test that compares both.

- Matrix multiply, concat and inverse; vector normalize; bone matrix build; J3D animation curves. On the Wii these are
  paired-single assembly, so the original authors found them hot too.
- `frsqrte` and `fres` become `rsqrtss`/`rcpss` with one refinement step.
- Collision (`KCollision`, `CollisionDirector`): prefetch, keep triangle data together.
- Copies into write-combined memory with `movntps`. `prefetchnta` ahead of any walk over data that isn't in the cache: this CPU doesn't prefetch by itself.
- Virtual calls in `NameObj` execute lists: group by type so the branch target repeats.

## Doing less

| lever | note |
|---|---|
| Skip visual work on the step that isn't drawn: draw-buffer entry, material and texture animation, particles' draw data | bones only where game code doesn't read them; prove with the state hash |
| Particle steps at 30 Hz for effects marked visual-only | |
| Fewer draw calls: merge shapes with the same material on the PC | the largest win on Prime-X was cutting draws |
| Record static models as push buffers | rerun with only matrices changed |
| Lower detail models sooner | the game has `LodCtrl` |
| Bloom, fur and shadow cost | set by GPU time measured per scene |
| Distant actors step at 30 Hz | last resort: changes behavior |

## 60 fps mode, after 1.0 quality is reached

"60 when possible" draws after each step and falls back to one draw per two steps when frames run late. Use the
[switching rule](lessons-from-rxdk-ports.md#changing-the-frame-rate-smoothly) that already works in Majoras-X. Off by default until it holds for whole areas.

## Benchmark scenes

Scripted input, fixed starting save, listed by what they stress: file select; the opening area; the hub, open view; a wide
grass planet; a large water stage; a lava stage; a bee-suit stage (fur); a boss with many particles; a glass or ice stage (screen copies); the
largest scene by loaded size from the census. O01 picks the exact ones. Results go in `docs/results.md` per build: average, 1% low, CPU and
GPU ms, free memory.
