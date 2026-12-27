# Memory: 64 MB for everything

## What the Wii game reserves

From Petari's `HeapMemoryWatcher`, `GameSystem` and `AudParams`:

| | MB |
|---|---|
| Program code and data | 7.0 |
| Always-loaded data ("stationed"), 9 in MEM1 + 20 in MEM2 | 29.0 |
| Sound sample memory | 14.0 |
| Sound system | 1.9 |
| Graphics FIFO, HOME menu, small heaps | 1.3 |
| Left for the current scene (about 6 in MEM1, 17 in MEM2) | about 23 |

These are reservations, not usage. The real figures come from M01. The scene figure assumes the Wii's system
software takes about 12 MB of MEM2.

## Budget on the Xbox

| item | MB | note |
|---|---|---|
| Kernel, drivers, XAPI | 3.0 | estimate |
| XBE image | 7.5 | CI fails above this. Aim for 6.5 and give the rest to scenes |
| Thread stacks, small system heap, HOME replacement | 1.5 | |
| Front, back and depth buffers, 640x480x32 | 3.5 | two color buffers. Team Resurgent's ports use three so a late frame doesn't cost a whole refresh; buy the third (1.2 MB) only if S08 shows the GPU waiting on flips. 16-bit buffers would save 1.7 MB but have no stencil, which shadows need |
| Screen-copy targets | 1.7 | one pool for all copies; the most counted is 1,767,488 bytes. The game's own buffers for them are gone |
| Push buffer | 1.0 | |
| Per-frame vertices and matrices | 1.0 | double buffered |
| Sound samples and streams | 5.0 | was 14 + 1.9 |
| File reads and decompression | 0.8 | |
| Always-loaded data | 14.0 | was 29 |
| Current scene | 23.0 | same as the Wii |
| Kept free | 2.0 | gate: never below 1.5 |
| **Total** | **64.0** | |

## The rules

Ruthless by decision (D-20). A card that breaks one of these doesn't get merged.

1. **Every byte has an owner.** `port/ledger.toml` lists every pool, stack and static array over 16 KB: owner card, budget, measured peak.
   CI adds it up and fails above 64.0 MB (M09).
2. **To add memory, take it from somewhere.** A new or bigger pool names the line that shrinks. The kept-free line can't pay.
3. **Sizes come from measured peaks**, plus 10%. The Wii's sizes are only a starting point: a sister port found an audio pool 14 times too big.
4. **No heap calls in steady play.** Everything is allocated while a scene loads. Test builds count calls per step and show them in red.
5. **One copy.** Load in place, in final form. Data that exists twice, even briefly while loading, needs a reason in the ledger.
6. **Nothing stays "just in case".** Not needed in every scene means loaded per scene. Not needed every frame (menus, logs, fonts, loading
   screen) means freed when closed.
7. **A scene change returns to the baseline.** KB freed and KB kept are logged each time. If "kept" grows over 500 changes, it's a leak and it blocks release.
8. **Every thread states its stack size.** Stacks are committed whole. Helpers start at 16 KB; the fill pattern shows real use.
9. **Running out is a crash with a name**, never a silent fallback: pool, size asked, size free, scene.
10. **No exceptions, RTTI, iostreams, JSON or `std::function`** in the XBE.
11. **The GPU is asked first.** Before memory with textures or meshes is given back, `gxb_gpu_let_go()` ([renderer.md](renderer.md#freeing-what-the-gpu-reads)).

## The ledger

`port/ledger.toml` has one `[[line]]` for each row of the budget table, plus lines inside them: `system.stack_main` is inside `system`
and counts once. The file's own comments explain each key. From now on the ledger is what counts and the table above is the plan it
started from. Whole KiB make small differences: video is 3,600 KiB, because three 640x480x32 buffers need exactly that and 3.5 MB is
16 KiB short. The 16 came from `system`.

```bash
python3 tools/ledger.py check              # after build.py. --no-build checks only the ledger and the source
python3 tools/ledger.py show
python3 tools/ledger.py report boot.log    # what the console logged against the ledger
python3 tools/ledger.py peaks boot.log     # write its peaks into the ledger
```

`check` fails, and says what to do, when:

- the budgets pass 64.0 MB, children don't fit in their parent, a line has no owner card, or kept free is under 2.0 MB
- a measured peak plus 10% is over its budget. Lines with `basis = "fixed"` don't need the 10%
- the XBE in memory, `.bss` included, or the main thread's stack is over its line
- the map has a data symbol over 16 KB without a `static` line. `symbol` is the name in the map; ThinLTO's `.llvm.123` endings are ignored
- code allocates memory or starts a thread without naming its line

**Naming the line.** Every raw call in `src/`, `include/gxb/` and what we add in `port/patches/` names its line with `GXB_POOL`, which
`include/gxb/mem.h` (S03) defines as `#define GXB_POOL(id, bytes) (bytes)`. It costs nothing at run time.

```cpp
void* samples = MmAllocateContiguousMemory(GXB_POOL("audio.samples", 4 * 1024 * 1024));
CreateThread(nullptr, GXB_POOL("system.stack_loader", 16 * 1024), run, nullptr, 0, &id);

// GXB_POOL("video", 3 * 640 * 480 * 4)
d3d->CreateDevice(...);          // no size argument, so a comment on the row above does it

// GXB_NOT_A_POOL: the caller names the line
return VirtualAlloc(nullptr, bytes, MEM_COMMIT, PAGE_READWRITE);
```

The id is plain text. A size made of numbers is compared with the budget; other sizes are only checked by the console report. The raw calls
are listed at the top of the source part of `ledger.py`. `std::thread` always fails: it can't state a stack size. The check doesn't see
`malloc`, `new`, calls through a function pointer, or allocations in Petari's own unpatched code; the console report does, as memory in use
that no line explains. `src/host/` is skipped.

**The console's lines.** At each scene change `gxb_mem_report()` logs these, sizes in bytes, no spaces in names. Text before `[mem]` is fine.

```
[mem] id=audio size=5242880 used=4100000 peak=4400000 scene=AstroGalaxy
[mem] id=free size=67108864 used=63000000 peak=63400000 scene=AstroGalaxy
[mem] change=12 freed=23000000 kept=14680064 scene=AstroGalaxy
```

- One line per id. Blocks with the same id are added up. `peak` is the highest `used` since boot. `xbe` is logged too, with the image size in
  all three. `kernel`, groups and `static` lines are not
- `(128MB)` after the scene's name means that the 64 MB hold failed (see below)
- `id=free` comes last and ends the report. It is the whole machine: 64 MB, bytes in use now, most ever in use
- `change` counts scene changes since boot. `kept` is what is still in use after the old scene is freed and before the new one loads

`report` fails on: over budget, over budget with the 10%, unknown ids, under 1.5 MB free, memory in use that no line explains, and `kept`
growing (the first change is ignored; the lowest value of the later half must not be above that of the first half). It only mentions lines
never seen, and pools that used less than half their budget.

`peaks` keeps comments and order, only raises peaks, and refuses a log with unknown ids. After making something smaller, use `--replace`.

## How it is held

`include/gxb/mem.h` is the only way to get memory. `src/hw/mem.cpp` asks the kernel, `src/host/pools.cpp` asks Linux, and
`src/sdk/mem/` keeps the books for both, so a pool that is too small fails on the PC as well.

```cpp
void* streams = gxb_mem_take("audio", "streams", GXB_POOL("audio", 256 * 1024), 0, GXB_MEM_CACHED);  // for GPU or sound
void* index = gxb_mem_take_pages("files", "index", GXB_POOL("files", 64 * 1024), GXB_MEM_CACHED);    // CPU only, scattered pages
gxb_mem_note("push", "push buffer", 512 * 1024);                                                    // a library took it
```

They never return null. Over budget, or no memory left, logs one line, writes it on the screen with the CPU, and ends in `gxb_fatal()`, so
there is a crash report with the stack and every line's peak too, and the reset buttons work:
`out of memory: pool audio, asked 262144 bytes, 0 of 5242880 free, for streams, scene AstroGalaxy`. A budget covers the line and
the lines inside it. The sizes come from the ledger through `src/sdk/mem/budgets.inc`; after changing the ledger run
`python3 tools/ledger.py budgets`. The build and `ledger.py check` fail when it is out of date.

**64 MB on a 128 MB console.** `gxb_mem_hold()` runs before anything allocates and takes every page above 64 MB, in blocks of 4 MB
down to 4 KB: right after the log and the watchdog, before the code repair, the pads and Direct3D. From then on the kernel and Direct3D can only get the lower half too. Pages above 64 MB that the kernel already uses can't
be taken; for each one, a page below is taken instead, so what is free is what a 64 MB console would have free. If the BIOS already
keeps to the XBE's 64 MB flag, there is nothing to do. If more than 16 MB above is in use, or a page can't be had, the hold has
failed: that is logged, the program goes on, the screen says 128 MB, and every `[mem]` report line has `(128MB)` after the scene's name.
Our own contiguous blocks are always below 64 MB, even then.

**The game's memory.** The Wii has two regions. Here both are parts of one contiguous block, or of two if there is no piece that
big. The sizes began as estimates. With the real files every scenario but one fitted into them, and that one does now ("All scenarios" below); nothing had to move.

| region | ledger line | bytes | on the Wii | set in |
|---|---|---|---|---|
| MEM1 | `system.game_heap` | 262,144 | 262,144 | `HeapMemoryWatcher::createHeaps` |
| MEM1 | `audio.heap` | 1,966,080 | 1,966,080 | same |
| MEM1 | `stationed.napa` | 7,340,032 | 9,437,184 | same |
| MEM1 | `scene.napa` | 4,194,304 | the rest | the rest of the region |
| MEM2 | `audio.aram` | 3,203,072 | 14,680,064 | `GXB_MEM_ARAM_BYTES`: `HeapMemoryWatcher::createRootHeap`, `AudParams.cpp`, `GameSystem.cpp` |
| MEM2 | `stationed.gddr` | 10,485,760 | 20,971,520 | `createHeaps` |
| MEM2 | `scene.files` | 14,680,064 | 17,040,384 | `createFileCacheHeapOnGameHeap`, whose argument no longer counts |
| MEM2 | `scene.gddr` | 1,851,392 | the rest | the rest of the region |
| | **MEM1 + MEM2** | 13,762,560 + 30,220,288 = **43,982,848** | | |

**The two always loaded heaps are only this large while the game starts.** When everything for them is loaded, `HeapMemoryWatcher::adjustStationedHeaps` shrinks both to what they hold, and `scene.napa` and `scene.gddr` get the rest. So their lines must hold
the peak of the start, and the scenes' lines are the least that a scene gets. In `stationed.napa` some of the peak is room that the game sets aside for the player, 5 MB or what is left.
With the real pack, run on a computer with more room than a console, the peaks were 6,598,888 and 12,160,416 bytes at the title, before the second group of files below was moved. Without that group the second is 9,852,704, by adding up, not measured.
Then a scene gets about 4.9 MB of `scene.napa`; the observatory needs 4,600,660 in its first scenario.
So nothing that lives in them may ask for more later, not even for a few bytes: the console stopped at the first effect of the list of stars, whose pool did (2026-12-27). `tests/particle` has a heap that closes like this.

The HOME menu's heap (524,288 on the Wii) went with D09. The heap for the Wii Remote library is the game's system heap, since ours
asks for nothing. Each region's last heap pays for the headers of all its heaps. `JKRHeap` stays the game's allocator: its solid heaps free a whole scene at
once, which is what we want. No heap grows, and there is no page file; Prime-X's swap file is a last resort (M08).

**What the real disc says** (P12: `gxprep census` on the owner's disc, December 2026). Files only: what the game's classes allocate for them comes on top. Not measured on a console.

| | the Wii's files | ours | room |
|---|---|---|---|
| `stationed.napa`: the 10 files of `StationedFileInfo.cpp` for this heap, with Mario | 3,464,032 | 3,490,240 | 7,340,032, objects included |
| `stationed.gddr`: 168 files with Mario, `Message.arc` for the USA included | 14,884,864 | 17,374,016 (5,085,376 for the CPU, 12,288,640 for the GPU) | 10,485,760, objects included: see below |
| `AudioRes/Seqs/JaiSeq.arc` in `audio.heap` | 142,400 | 142,290, since its files stay packed (913,120 before) | shares 1,966,080, as on the Wii |
| the largest archive of a scene, `PeachCastleGardenPlanet.arc` | 2,603,520 | 3,344,672 | 24,264,704 for the scene's three lines |

- `Font.arc` alone went from 2,186,656 to 4,100,224 bytes; layouts together grew by 2.3 MB, models by 0.4. Everything else in `stationed.gddr` is as big as on the Wii, so better formats for the letters don't close the gap alone.
- The letters are now stored with palettes, in half the room and without a changed texel ([Fonts](texture-format.md#fonts)): by the sheets of the USA disc that is 1,769,472 bytes less in `stationed.gddr`. Counted from the list of textures, not measured yet; the table above is from before.
- The sequences are compressed inside the archive, and each is unpacked when it is played, into one of the blocks of 56,000 bytes that the game has for that. So it is here again.
- All files of the disc that are loaded whole: 353,490,336 bytes on the Wii, 359,828,000 here, 1.8% more.

### What is loaded when

**Files that are no longer always there.** The Wii keeps the files of `StationedFileInfo.cpp` from the start to the end. In the port, 98 of them are loaded by the scenes that need them: first what stands in the observatory and its domes, who
lives there, and the map (54), then what stands or lives in many galaxies: people, boxes, stars that carry the player, the sun (44). The list is `kOfTheScene` in `src/sdk/dvd/scene_files.cpp`. Nearly all of them are also in the lists of `NameObjFactory.cpp`, so the stage asks for them by itself while the screen is black. What is in no list
is asked for by hand, also while the screen is black: `kExtra` for a stage, `kWith` for the counter that goes with what it counts, `kOfComets` for a scenario with a comet. An archive that nobody asked for still loads, when an object
opens it while the scene is made, and the log says `[load] nobody asked for <file> before an object needed it`. It should be in one of the lists then.

| `stationed.gddr`, with Mario | files | bytes |
|---|---|---|
| as on the Wii, without the HOME menu's | 168 | 17,374,016 |
| without the observatory's | 114 | 10,893,440 |
| without the 44 for many galaxies | 70 | 8,585,728 |

From the census of the real disc, files only.

**All scenarios** were run with the real files and a console's memory, on the made-up console, so **not on a console** (December 2026, pack version 3). 107 of 108 played. In one the largest file fitted nowhere, for two reasons that are
gone since: pictures that bend others were stored several times and twice as large as they need to be ([Archives](prep-tool.md#archives), pack version 4), and the order of loading had split the room (below). It plays with pack version 4. The least that any scenario left, at its peak:

| | bytes left | of |
|---|---|---|
| `scene.files` | 644,672 | 14,680,064 |
| `scene.gddr` | 943,724 | 5,853,888 |
| `scene.napa` | 1,595,276 | 6,835,232 |
| the largest free pieces of these three together | 4,754,712 | 27,369,184 |
| `stationed.napa`, at the start | 2,651,660 | 7,340,032 |
| `stationed.gddr`, at the start | 4,003,104 | 10,485,760 |
| `audio.heap` | 356,500 | 1,966,080 |
| emitters | 93 | 256 |
| particles | 1,149 | 3,072 |
| actors | 1,228 | 2,560 |

Each line is another scenario's, so no scenario is as tight as all of them together. The tightest has the first two lines and the fourth. What the two always loaded heaps have left isn't lost: the scene gets it, which is why its own two are larger here than
their lines in the ledger. A stage that doesn't fit ends with a message that names the stage, the heap, what is free in both and the last file.

**Two heaps for a scene's files.** `scene.files` outlives the scene when the same stage starts again; `scene.gddr` doesn't. The Wii chose when a file was asked for, by how full `scene.files` was then. But the memory is taken when the file's turn
comes, so with a full stage a file could be sent to a heap without room for it. Now the choice is made when the memory is taken, by size:

1. `scene.files`, if a ninth of it stays free afterwards. The game makes objects from these files there, and no other heap helps this one out. The Wii's game kept 3%. A ninth is 1,631,118 bytes, and the tightest scenario had 644,672 left in the end, so it is needed.
2. Else `scene.gddr`, if a ninth of that stays free. The log says so: `[load] <file> goes to scene.gddr`.
3. Else `scene.files`, if 12 KB stay free for each file in it, or a ninth if that is less. In five real stages the game made 7,553 to 10,420 bytes of objects a file on average (December 2026, files counted by the census).
4. Else `scene.gddr`, then `scene.files`, if it fits at all.
5. Else `scene.napa`, if it fits.
6. Else the game stops, with the file's name, its size and what is free in all three.

**The files that still wait count too** (`src/sdk/dvd/place.h`). A stage asks for its files at once, and they come one after another, in an order that may differ from one start to the next.
Placed one by one, a middling file went to `scene.gddr`, and then the largest of the stage fitted nowhere, with twice its size free in all. So before a file takes a place by the list above, the program tries
in its head whether all that wait would still fit then, the largest first. If not, the file takes the next place in the list with which they do, first with the room for objects kept, then without it, then with files
in `scene.napa`. The log says `[load] <file> makes room for <n> files that wait`. How large those are is known without reading them: an archive's files start on sectors of their own, so it takes no more memory than sectors in the
pack. What they will borrow from others isn't known yet, so the guess is too high rather than too low. `tests/dvd/test_place.cpp` tries made-up stages that fill up to 98% of both heaps, in 48,000 orders: all fit, where one by
one up to 7% of the orders didn't.

What the game makes of the files lies beside them. If that doesn't fit, the log says `[load] the files of <stage> and what is made of them don't fit`, with the free bytes of both heaps and the last file, and the game stops with the heap's name.

**`scene.napa` and `scene.gddr` help each other out.** A block of up to 1 MB that doesn't fit into one of them goes to the other (`src/sdk/mem/beside.cpp`, called by `JKRHeap::alloc`). The log says it once for each scene and direction:
`[mem] scene.napa is full: what doesn't fit goes to scene.gddr, which has <n> bytes free`. Only when neither has room does the game stop, with the name of the heap that was asked. Why that is safe:

- Both begin and end with the scene. At its end the game removes the holders of its files for both heaps before it destroys either, and `gxbSceneHeapsEnd()` runs the destructors of both before the first one is gone.
- Neither ever frees a single block, so nobody has to know where a block lies.
- `scene.files` doesn't take part. It lives on when the same stage starts again: a scene's block there would stay behind each time, and an object there must not point to a block that ends with the scene.
- The limit is there for the one heap that the game makes inside of them, a movie's, of 1.7 MB: a heap must lie in its parent. The largest other block is the pool of particles, up to 925,844 bytes in the stages measured so far.

So for a stage these two are one room, in two pieces. The console test `beside` plays the made-up stage with half of what it needs in each of them in turn: same game, and the same memory free after every visit.

`tools/stage_files.py` adds up what every stage loads, from the census of your disc.

**Nothing may be loaded while a scene runs:** the picture would wait for the disk. A developer build logs `[late] <stage> <file>` when it happens. `tests/console/run.py` fails on such a line, unless the file is in its list `LATE`, with a reason.
`[files] <n> asked for, room for 320` in every build says how many files the last scene asked for. Above 320 the game stops. The most that a scenario of the disc has in the lists is 170; with the made-up pack the most is 122, while the game starts.

**What the game needs with the real files** is measured by `tools/owner/measure.py` ([testing.md](testing.md#the-games-memory-with-the-real-files)): each heap's peak in each
stage, files and objects apart, on the made-up console, so **not measured on a console**. The heaps are filled by the game's own code in the real program, so sizes hold there
too; what depends on speed, such as how many particles live at once, may not. The totals of all
scenarios are in the table "All scenarios" above.

**DirectSound's own memory** lies outside the arenas, on the line `audio.hw`: 456 KiB. **Measured on the owner's console, December 2026: 448 KB**, in 19 contiguous pieces of 344 KB and
264 objects of 102 KB. The line had 384, counted from RXDK's source; the 72 more came from the samples, `audio.aram`.

| what | KB | where (RXDK-Libs `1c4b97e1`, `libs/libdsound/dsound/`) |
|---|---|---|
| Voices, notifiers, page tables, HRTF tables, output buffers | 208 | `mcpxcore.cpp`, `AllocateApuMemory` |
| Mixing processor's work memory and its page table | 56 | same, `GPSCRATCH` |
| Encoder's work memory (Dolby Digital) and its page table | 80 | same, `EPSCRATCH`; `epdsp.cpp`, `AC3GetTotalScratchSize` |
| A table of 40,964 bytes for the page heap, and the objects of 80 voices, about 800 bytes each | 102 | the kernel's pool |

**None of it can be made smaller with a setting:** every size is a constant in the library. The largest piece that we never use is a page table of 64 KB for stream buffers, which the chip is told the address of
and which no code of the library touches. It could share its place with something else, but only a console could show that the chip leaves it alone.

`boot.log` says it at each start: `audio: free memory ... KB before, ... KB after`, and `TOO SMALL` when the line isn't enough.

**Addresses.** Contiguous memory is at `0x80000000` plus its physical address, as on the Wii, so every pointer into the game's heaps has
its top bit set. Pointers to statics and to `gxb_mem_take_pages()` don't, and the GPU can't read those. `gxb_gpu_address()` gives what the
GPU is told; `OSCachedToPhysical()` and its three relatives are defined with it. `nonmatching.md` lists the code that relies on this.

### Cache modes

The game writes through the CPU's cache and calls `DCStoreRange()` or `DCFlushRange()` about 150 times. The Pentium III can't write
back a range, only everything (`wbinvd`). So those calls only make a mark, and `gxb_mem_gpu_sync()` writes back if there is one. The renderer calls it before
the commands that make the GPU read the game's memory. Before the kick is too late: Direct3D also kicks by itself when 32 KB are waiting. `DCInvalidateRange()` does nothing: the disc and the sound chip are expected to go
through the CPU's caches (for the disc: [prep-tool.md](prep-tool.md#reading-it-on-the-console)). What the GPU wrote is read through `gxb_gpu_combined()`, a second, write-combined view of all memory. The locked
cache has no memory behind it, since no code of the game uses its address.

This is the careful choice, **not yet measured on a console**. Whether the GPU sees the CPU's cache by itself is not documented: RXDK's own
source says both. The test for it is `GXB_CACHE_TEST=1 python3 tools/build.py`; `first-boot.md` has the steps. It logs:

```
[cache] mode=cached,wbinvd matrices_us=? fill_256k_us=? texture_bad=? copy_bad=? vertex_bad=?
[cache] readback of 262144 pixels: cached_bad=? combined_bad=? cached_after_wbinvd_bad=?
```

`matrices_us` is the time to build 1,024 matrices and make them visible to the GPU, `fill_256k_us` the same for 256 KB of plain writes. The
`bad` numbers count wrong pixels when the GPU reads what was just written as a texture, in a copy, and as vertices.

| result | then |
|---|---|
| `combined` has any `bad` | the test or the fence is wrong. Decide nothing |
| `cached,nothing` has `bad` above 0 | the GPU doesn't see the cache: keep `gxb_mem_gpu_sync()` as it is |
| `cached,nothing` is 0 everywhere, on every console tried | the write-back in `gxb_mem_gpu_sync()` can go |
| `combined` or `combined,movntps` has the lowest `matrices_us` | per-frame matrices and vertices go in `GXB_MEM_COMBINED` memory |
| readback `cached_bad` is 0 | the CPU may read screen copies through the cache |

## Levers, in the order to pull them

| # | lever | expected saving | cost |
|---|---|---|---|
| 1 | Textures to DXT on the PC | large where the source is 16- or 32-bit | quality check per texture |
| 2 | Load only one player character's data; the list has both | several MB | none seen |
| 3 | Always-loaded files that only some scenes use move to those scenes | several MB | longer loads |
| 4 | Sound banks loaded per scene, not all at once | up to 9 MB | needs the bank map (A04) |
| 5 | Drop original display lists and index arrays once NV2A buffers exist | several MB | done on the PC, free |
| 6 | Drop source copies: unused mip levels, padding, name strings | 1 to 2 MB | |
| 6a | One copy of J3D's changing lists and matrices instead of two ([renderer.md](renderer.md#3d-j3d-models)) | done: 52 to 109 KB of `scene.napa` in made-up scenes; about 900 KB expected in a large real one | none: the same pictures and state |
| 6b | A material's ready list only as long as it is (same place) | done: 480 instead of 2,368 bytes for a simple material, about 1,900 less for each. A large real scene has 365 of them in `scene.files`; 189 are in `stationed.gddr` and 43 in `stationed.napa` | none: the same pictures and state |
| 7 | Smaller particle and draw-buffer pools, sized from measured peaks | 1 to 2 MB | assert when hit |
| 8 | Drop the top mip level of distant scenery | large | visible up close |
| 9 | Stream planets by distance inside the biggest scenes | large | hard; only if 1 to 8 fall short |

Savings are estimates until M01 and the census give real numbers. Update this table with them.
