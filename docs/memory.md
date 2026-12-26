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
| Screen-copy targets | 1.7 | one full, one half, several small, shared |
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
- `id=free` comes last and ends the report. It is the whole machine: 64 MB, bytes in use now, most ever in use
- `change` counts scene changes since boot. `kept` is what is still in use after the old scene is freed and before the new one loads

`report` fails on: over budget, over budget with the 10%, unknown ids, under 1.5 MB free, memory in use that no line explains, and `kept`
growing (the first change is ignored; the lowest value of the later half must not be above that of the first half). It only mentions lines
never seen, and pools that used less than half their budget.

`peaks` keeps comments and order, only raises peaks, and refuses a log with unknown ids. After making something smaller, use `--replace`.

## How it is held

- One block of physically contiguous memory is taken at boot for all GPU-visible data. Textures and vertex
  buffers are loaded straight into it and used in place. The game's `Napa` and `GDDR3` heaps both live in it.
  S03 must first settle which cache mode lets the CPU build matrices quickly without the GPU reading stale data.
- `JKRHeap` stays the game's allocator, with new sizes. Its solid heaps free a whole scene at once, which is
  what we want.
- No heap growth, no page file by default. Prime-X's swap file is a last resort (M08).
- `gxb_mem_report()` logs every heap's size, use and peak at each scene change. Test builds draw it on screen.

## Levers, in the order to pull them

| # | lever | expected saving | cost |
|---|---|---|---|
| 1 | Textures to DXT on the PC | large where the source is 16- or 32-bit | quality check per texture |
| 2 | Load only one player character's data; the list has both | several MB | none seen |
| 3 | Always-loaded files that only some scenes use move to those scenes | several MB | longer loads |
| 4 | Sound banks loaded per scene, not all at once | up to 9 MB | needs the bank map (A04) |
| 5 | Drop original display lists and index arrays once NV2A buffers exist | several MB | done on the PC, free |
| 6 | Drop source copies: unused mip levels, padding, name strings | 1 to 2 MB | |
| 7 | Smaller particle and draw-buffer pools, sized from measured peaks | 1 to 2 MB | assert when hit |
| 8 | Drop the top mip level of distant scenery | large | visible up close |
| 9 | Stream planets by distance inside the biggest scenes | large | hard; only if 1 to 8 fall short |

Savings are estimates until M01 and the census give real numbers. Update this table with them.
