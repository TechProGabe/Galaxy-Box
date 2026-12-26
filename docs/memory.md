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
