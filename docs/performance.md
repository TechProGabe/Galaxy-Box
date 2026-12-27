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

## Pacing

`GameSystem::frameLoop` draws one picture, then runs the game steps that were due, then shows the picture. The parts:
`include/gxb/frame_core.h` decides how many steps, `src/port/frame.cpp` does the waiting, `src/hw/video.cpp` has the screen,
`src/sdk/vi/` is the Wii's view of it.

| per step | per picture |
|---|---|
| all of `GameSystem::update()`: the input sample, scene changes, actors, collision, camera, the sound's sequencer, wipes, the file system | `beginRender`, `draw`, `endRender`: every draw list |
| `calcAnim()`: animation, bones, particles, collision that moves with them | the screen capture for menus |
| | the flip, the watchdog's count, the clock check |

- **A step is 1001/60000 s**, the Wii's NTSC field. "60 Hz" on NTSC screens is 59.94 too. With 1/60 s an extra step would be needed
  every 17 seconds, and it shows.
- **Usually two steps for each picture** (D-08). A late picture gets three or four, a leftover part of a step goes to the next.
  `gxb_frame_set_least_steps(1)` draws 60 a second: the seam for O11.
- **At most four.** Below 15 pictures a second the game slows down, because catching up would make each picture later than the last.
- **A gap of more than 250 ms is a load or a pause.** The game goes on where it was, without a burst.
- Only the clock decides, read once for each picture, so a 50 Hz console gets the same 59.94 steps. A picture starts on a vertical
  blank, or at once when it is late. It is handed over one blank after its start at the earliest, which keeps quick pictures from
  following slow ones too soon.
- All waiting is `OSSleepThread` or `OSSleepTicks`, also for the GPU ([threads](threads.md)). A picture that never had to wait
  sleeps half a millisecond all the same, so loading goes on.
- The Wii ended every step with the GPU idle. Here the steps start when the picture *before* the current one is done, which costs no
  time. Code that frees memory the current picture draws from needs `GXDrawDone()`; `exeWaitDrawDoneScene` has it.
- Draw code that counts pictures as time uses `gxb_frame_last_steps()` (`WarpPodMgr::draw`, `FurCtrl::drawFur`). Step code
  must not add to a list that only drawing empties (`ScenarioSelectScene::calcViewAndEntry`).

### What an undrawn step leaves out

Of the two to four steps before a picture, only the last one is seen. The others leave out what only a picture shows (O07, `gxb_frame_undrawn()` in
`src/port/frame_skip.cpp`). Instructions for one step on the made-up console, in its stage with 41 models that move, most with 12 joints:

| left out | instructions | who could miss it |
|---|---|---|
| `LiveActor::calcViewAndEntry`: each joint and normal in the camera's space | 110,000 | only drawing reads these. Mario's own stays: his blur keeps the matrices of old steps |
| the weighted matrices of skins | 90,000 | the first who asks for one gets them made (`J3DMtxBuffer::getWeightAnmMtx`) |
| `ModelManager::updateDL`: materials, their animations, display lists | 73,000 | a model that the last step leaves alone has it done in `calcView()` |
| Mario's hands and face (`ModelHolder::updateMtx`) | 40,000 | nobody asks where their joints are |

That is 307,000 of the 1,144,000 instructions of a step there, 27%: 9% of the work for a picture with two steps, 16% with four. In the stage with
nearly nothing in it, 68,000 of 461,000. Not on a console yet.

What stays, because the game reads it: joints (`getJointMtx`: sensors, effects, things held, sound), animation frames, base and collision matrices,
shadows' places, layouts with their panes' places, effects with their random numbers, sound. A step that adds something of this kind to its look needs
the same question: who reads it before the next picture? `0 whole` in a developer build's script turns all of this off, for
[comparing](testing.md#state-hash).

Every 10 seconds the log has a line that starts with `frame:`: pictures, steps, steps without a picture of their own, late pictures, time the
game didn't make up for, the slowest picture, the waits for the GPU and for the blank, and how many blanks each picture stood. In a good
stretch that last part is all in the second number. `python3 tests/video/run.py` runs the game's own loop on a made-up
screen and GPU.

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
| **Fast string routines** | our own `memcpy`, `memmove`, `memset`, `memcmp`, built without LTO | RXDK's run a byte at a time. [Copies and fills](#copies-and-fills) |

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
  unconverted attempt, so the pin is **22.1.8**, in `port/pgo/tool.json`: the `llvm-profdata` of Rust 1.98.0's component `llvm-tools`, which is
  that version and needs no other package. It isn't among the tools that `setup.py` installs, since only a merge needs it.
- **The file of counters** is a head of 256 bytes, filled up with zeros, and the bytes between the two markers. The head is
  `GXBPGO1 <the build line of the crash reports>, counters <first address>-<end>`, both with 8 hex digits. `merge` compares the
  build line and the place with the EXE and its map, and refuses counters of another build with exit code 3.
- Several files are added up: `pgo.py merge pgo1.bin pgo2.bin`.
- The training build is bigger: code +42%, plus counters (390 KB for these files). Names and records (2.1 MB here) must not be
  loaded: `pgo.py unload default.xbe` clears their preload flag in the XBE. The training build still has to run on 64 MB.

## The profiler

`src/hw/prof.cpp` in the console, `tools/prof.py` on the PC. Only in developer builds, and only if `prof.txt` lies beside `default.xbe`.

1. `GXB_DEVELOPER=1 python3 tools/build.py`. Keep `build-xbox/default.map` with that `default.xbe`: no other map fits.
2. `prof.txt` has two numbers: seconds to wait, then seconds of samples. `20 60` skips the first 20 seconds. An empty file means at once,
   for 600 seconds. 3600 is the most.
3. Play until the log says `[prof] done`. The samples are in `E:\UDATA\47580001\prof.bin`, 4 KB for each second. Turning the console off
   earlier loses the last half second and the totals, no more.
4. `python3 tools/prof.py prof.bin --map default.map` names the top 50 functions, of the game's own thread and of all others apart.
   `--threads`, `--from` and `--to` in seconds, `--inside NAME`.

Without a console: `tools/play.py --prof "5 60"` with a developer build. That counts instructions and knows no caches, so it shows that
the tool works and what is called a lot. It doesn't show what is slow.

**What takes the samples.** A thread of the highest priority wakes with the kernel's clock, 1000 times a second. The clock's interrupt had
stopped some thread, and the place is in the frame on that thread's stack. Which thread it was comes from the kernel's count of ticks for
each (`KernelTime`), or from the priorities if a kernel doesn't count: then the report says DOUBT. No timestamp counter, so a faster CPU
changes nothing but the shares.

**What it can't see**
- Code with interrupts off, interrupts and DPCs. Their time goes to the instruction where the interrupt got through. If they take a whole
  tick, the report has it as "not seen".
- Work that a timer starts and that is over within a tick, such as much of the sound thread's: the sampler goes first at every tick, so
  such work is seen too seldom. The same goes for any thread's first millisecond after a sleep or a wait that ran out, since both end with a
  tick: in the test a function there took 9.6% of its thread's time and got 2.6% of the samples. The shares of the others are too high by as much.
  What the screen or the GPU wakes isn't bound to the clock.
- Inlined functions: they count for the one they went into, as in `sym.py`. `--inside NAME` shows where in it, in steps of 16 bytes.
- The caller of kernel code is a guess, the first return address on the stack ("kernel, for ...").
- "(on the way into the kernel)" is one of the linker's jumps to a kernel function, one instruction each. The map doesn't name them: 1 of 10,956 samples in the test.
- Threads that `gxb_crash_guard` doesn't know count as nobody, like the idle loop.
- Why something is slow. A wait for memory or for the GPU's registers looks like work.

**What it costs.** Two switches of threads for each sample and a search through at most 224 words of a stack. The report has the search's
share of the time, measured on that console. The switches aren't in it: compare the time of a picture with and without `prof.txt`. Memory:
17 KB in the program and 24 KB of stacks (`system.stack_prof`, `system.stack_samples`), none of it in a player's build.
`tools/checks` fails if a player's build has any of it.

`tests/console/run.py` proves it with a load of known shares (`test_prof.cpp`) and with a stage, whose state hash stays the same.

## Hand-written code

Only after the profiler points there. Each has a plain C version and a test that compares both.

- Matrix multiply, concat and inverse; vector normalize; bone matrix build; J3D animation curves. On the Wii these are
  paired-single assembly, so the original authors found them hot too.
- `frsqrte` and `fres` become `rsqrtss`/`rcpss` with one refinement step.
- Collision (`KCollision`, `CollisionDirector`): prefetch, keep triangle data together.
- Copies into write-combined memory with `movntps`. `prefetchnta` ahead of any walk over data that isn't in the cache: this CPU doesn't prefetch by itself.
- Virtual calls in `NameObj` execute lists: group by type so the branch target repeats.

## Searches in every step

Cards O14 and O15. The game looks for things by name in every step. Instructions a picture (two steps) in a made-up stage with 120 simple objects, on the made-up console,
each with all that it calls:

| | before | now | how |
|---|---|---|---|
| `MR::StageEffect::getMovingSe`, 72 calls | 318,986 | 12,404 | an index by hash, made by the compiler (`gxb/names.h`) |
| `AreaObjContainer::getAreaObj`, 59 calls | 206,062 | 10,686 | an index by the first four letters, the same way |
| `WPadAcceleration::update`, 8 calls | 131,834 | 1,086 | see below |
| the whole picture | 2,776,232 | 2,144,183 | the state hash is the same |

- **The indexes** are constant, 1.1 KB beside their tables, so nothing can be stale and no thread can see one half made. The first of two equal names still wins.
- **The Remote's acceleration**: the game kept the mean of the last 128 samples and a sum of turns, and nobody reads either. How much the Remote shook in the last 32 samples
  is only read by `MR::isOperatingWPad`, so `isBalanced()` works it out when asked. The samples themselves are kept as before: spins and shakes come from them.
- **`AudSoundNameConverter::getSoundID`** went through all names from the first of its kind to the end of the table, for every `startLevelSound` of every actor in
  each step. Now a chain for each last byte of the hash: 512 bytes and 2 for each name, in `stationed.napa`. The made-up sound table is too short to show it.
- **"Is this animation running?"** (O15), 320 times a picture while Mario runs and jumps: `XanimePlayer::isRun` with the ways to it cost 78,100, now at most 7,500. The movement
  and animation of all objects together are 71,700 less, in a stage of six seconds. The state hash of another run, 1,488 steps of jumps, spins and ground pounds, is the same.
  - The compiler makes the hash of a name that is written in the call (`gxb::names::game_hash`): `isAnimationRun` has an overload for literals, so none of its callers changed.
  - The running animation has the hash of its own name. If it is another, the answer is no after 16 instructions. Only the rest is searched for, as before.
  - A name that comes through a variable (`_728`, the callbacks) is a constant too, and the last one's hash is kept with its address. **Don't give this function a name
    in memory that is written again**: it would get the old hash.
  - `findResMotion` searched twice, once to see whether the file is there.
- `tests/search/run.py` asks Petari's original code and ours the same: every string in the game's source, changed copies of all names in the tables, and made-up tables.
  For the animations: Mario's table with every entry running, all names in it and all literals in the source, equal names, and different names with one hash.

Left, and not as clear:
- `JUTNameTab::getIndex`, 10,600 for 56 calls, and `nw4r::lyt::Pane::FindPaneByName`, 11,300 for 152: joints and panes by name, in short lists.
- `MarioActor`'s shadow makes all joints of the simple model visible in each picture, 8,100.
- `HitSensorKeeper::getSensor` and `EffectKeeper::getEmitter` compare hashes in lists of a few entries. With real bosses these may grow; a profile will say.

## Copies and fills

Card O12: `src/hw/string.c` has `memcpy`, `memmove`, `memset` and `memcmp` for the whole program, Direct3D and DirectSound included. RXDK's take one byte at a time, ours
four. **How much faster they are is not measured yet**: only a console can tell.

- No SSE, MMX or FPU: the libraries call these where they don't expect those registers to change. Nothing beyond either end is read or written.
- `memcpy` is `memmove`. The Wii's copies from the end when the destination is the higher address, so blocks that overlap came out right there. With RXDK's they
  didn't. Whether the game has such a call is not known: none in a second of the made-up stage.
- From 128 bytes on, `rep movsl` and `rep stosl` do the work, below it a loop. 128 is a guess (`kLong`).
- `strcmp`, `strstr` and `strcasecmp` stay RXDK's: together under 10,000 instructions a picture since O14.

What one picture of the made-up stage with 120 objects asks for, on the made-up console: 60 KB in all, nearly every block aligned.

| | calls | bytes | typical |
|---|---|---|---|
| `memcpy` | 612 | 23,000 | 4, 48 and 72 bytes; 13 calls above 128 |
| `memset` | 168 | 25,300 | 129 and 260 bytes |
| `memcmp` | 261 | 11,500 | 20 to 112 bytes |

`python3 tests/string/run.py` runs what is in `default.xbe` in the made-up console's interpreter: every length to 80 and some to 4,101, all alignments, both edges of
memory, overlaps, and a difference at every place. It also reads the map: nobody else's version may be in the program.

**The times**: `GXB_CACHE_TEST=1 python3 tools/build.py` makes a program that logs them after the cache-mode test, in ns a call:

```
[string] copy bytes=64 off=0 rxdk=? ours=? loop=? rep=?
[string] copy-to-combined bytes=64 rxdk=? ours=? loop=? rep=?
[string] fill bytes=64 rxdk=? ours=? loop=? rep=?
[string] compare bytes=64 rxdk=? ours=?
```

| result | then |
|---|---|
| `rep` is lower than `loop` from another size on than 128 | that size is `kLong` in `string.c` |
| `ours` is above `rxdk` at 4 to 16 bytes | the short way needs work: most calls of `memcpy` are short |
| `ours` is above `rxdk` in `copy-to-combined` | the renderer's copies to the GPU need their own |

## Doing less

| lever | note |
|---|---|
| Skip visual work on the step that isn't drawn (`calcAnim` now runs in full on every step): draw-buffer entry, material and texture animation, particles' draw data | bones only where game code doesn't read them; prove with the state hash |
| Particle steps at 30 Hz for effects marked visual-only | |
| Fewer draw calls: merge shapes with the same material on the PC | the largest win on Prime-X was cutting draws |
| Record static models as push buffers | rerun with only matrices changed |
| Lower detail models sooner | the game has `LodCtrl` |
| Bloom, fur and shadow cost | set by GPU time measured per scene |
| Distant actors step at 30 Hz | last resort: changes behavior |

## The hard disk

Many consoles still have the disk they were sold with: 8 or 10 GB, 5,400 turns a minute, UDMA mode 2. Reading in one go it is fast enough for everything here. Seeks are what it can't afford, 15 to 20 ms each.

**Who uses it while the game runs**

| who | how | who waits |
|---|---|---|
| Stage files, `src/sdk/dvd/load.cpp` | about 200 files a stage, all over the pack, up to 128 KB a read | the threads that build the scene; the loading picture goes on |
| Music, `src/sdk/ax/` | a row of 0.56 s for each stream, 5 to 10 rows ahead | nobody, unless the rows run out |
| Sound waves | pieces of 32 KB, up to three at once | one sound starts late |
| Movies, `src/sdk/thp/` | 20 pictures ahead, 8 in one go | nobody, unless they run out |
| `boot.log`, `src/hw/log.cpp` | a write and a flush | nobody |
| `blackbox.txt` | 512 bytes a second | nobody |
| Shader list, `src/port/shaders.cpp` | 46 KB, written, flushed and read back, after a stage with new programs | nobody. Not in a stage's first 300 pictures |
| Settings, saves | when the menu closes, when the game saves | the settings' thread, the NAND's thread |
| Full check of the pack | in order, two buffers | the player, once |

The pack's reads go through one thread with three priorities: streams, loads, background ([prep-tool.md](prep-tool.md#reading-it-on-the-console)).

**The model**, `python3 tests/disk/run.py`: the real pack reader, log buffer and movie code on a made-up disk in made-up time, with a made-up pack. The loader, the music and the waves around them are
modelled after the real ones. The numbers are the same on every computer, and the test fails if they get much worse.

| disk | rate | turn | seek, next track to all across | from |
|---|---|---|---|---|
| stock | 20 MB/s | 11.1 ms | 2 to 25 ms | assumed as in [audio.md](audio.md). Data sheets of that time: Seagate U Series 5 has 1.2 ms to the next track and 9.9 ms on average, WD Protégé 2.0 ms and 28.5 ms across |
| fast | 33 MB/s | 8.3 ms | 0.5 to 14 ms | assumed: a later 7,200 rpm disk behind UDMA mode 2 |

| in the model | fast, before | fast, now | stock, before | stock, now |
|---|---|---|---|---|
| start of the game, 156 files | 3.0 s | 1.2 s | 9.2 s | 2.3 s |
| start of a stage, 211 files | 4.7 s | 2.4 s | 14.1 s | 4.9 s |
| seeks in it | 564 | 308 | 705 | 295 |
| longest wait for a file in play | 30 ms | 26 ms | 124 ms | 61 ms |
| the same, while 100 others load for later | 1,771 ms | 28 ms | 6,220 ms | 102 ms |
| slowest music row in stage starts | 43 ms | 40 ms | 135 ms | 125 ms |
| latest sound in play | 23 ms | 15 ms | 68 ms | 63 ms |
| seeks in a minute of play | 1,005 | 652 | 1,010 | 665 |
| music dry, sounds missed, movie pictures dropped | 0 | 0 | 0 | 0 |

**What did it**, largest first:

- **The log** was written and flushed up to 20 times a second, and each time the disk went to `E:` and back. Now every two seconds, or when half of its buffer is full. **This gain rests on an assumption**: that a flush moves the
  head. Without any log in the model, the other changes alone take a stage's start from 5.4 to 4.3 s on the stock disk, and from 2.9 to 2.2 s on the fast one.
- **Reading ahead** went past the end of each file: 172 MB read for 95 MB wanted. It stops there now.
- **The next file's first piece** is read while the CPU works on the last one.
- **What somebody waits for goes first**, else the order of asking. Sorting by place in the pack saves seeks, but made stage starts slower on the fast disk: the scene waits for one file while others load.

**One console**, the owner's Xbox with a fast disk, before these changes: 36.0 MB in 623 reads and 5.8 s, 49.3 MB in 880 reads and 6.2 s, so 6 to 8 MB/s and 7 to 9 ms a read; the slowest file took 178 ms. The start
took 1.8, 2.1 and 3.2 s. Music rows never ran dry, the slowest took 12 to 27 ms, sounds came at most 20 to 55 ms late. The model's fast disk is close to that. No console with a stock disk was measured yet.

**In a player's log** the `[disk]` lines tell: about 10 to 14 ms a read in the model of a stock disk, 5 to 6 in that of the fast one. The times are those of whole requests, so a disk that is busy with something else shows too.

**Not done: a pack in the order of scenes.** `gxprep pack --scenes` can already put a stage's files side by side. With three quarters of them in place, the model's stage start gets 15% shorter on the stock disk and 19% on the
fast one, the start of the game 17% and 28%. The price: everybody makes the pack again, and somebody has to make the list of what each stage loads.

## 60 fps mode, after 1.0 quality is reached

"60 when possible" draws after each step and falls back to one draw per two steps when frames run late. Use the
[switching rule](lessons-from-rxdk-ports.md#changing-the-frame-rate-smoothly) that already works in Majoras-X. Off by default until it holds for whole areas.

## Benchmark scenes

Scripted input, fixed starting save, listed by what they stress: file select; the opening area; the hub, open view; a wide
grass planet; a large water stage; a lava stage; a bee-suit stage (fur); a boss with many particles; a glass or ice stage (screen copies); the
largest scene by loaded size from the census. O01 picks the exact ones. Results go in `docs/results.md` per build: average, 1% low, CPU and
GPU ms, free memory.
