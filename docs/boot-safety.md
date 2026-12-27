# Boot safety

Runs before any game code. Prime-X's `docs/boot-safety.md` and its `xhw_sys.c`, `xhw_code_repair.c` and `xhw_main.c`
are the reference: the mechanisms there were worked out on real consoles. Port them, don't reinvent them.

## Order

1. Crash handler and log
2. Take and hold memory above 64 MB
3. Repair code patched by the BIOS
4. Start the clock
5. Loading screen, pad, settings; **Back** held means safe video (480i)
6. Find and check the pack
7. Start the game

## Pack check

| when | what | time |
|---|---|---|
| Every boot | header, version, root hash is one the XBE accepts, all parts present with the right sizes, table of contents SHA-1 | target under 1 s |
| First boot of a pack, or when asked | SHA-1 of every 1 MiB chunk, with progress on the loading screen | limited by the drive; about 100 s for 2 GB at 20 MB/s |

A pass is recorded with the pack's root hash, size and write time, so it isn't repeated. **L + R + Y** in the loading screen's first 2.4 s or an
options row runs it again. **B** skips it for that boot.

| found | the screen says |
|---|---|
| No pack | what file is missing and where to put it |
| Made by an older or newer prep tool | which one, and to run the prep tool from this release |
| Root hash not accepted | this pack wasn't made from the supported USA disc |
| Part missing or short | which part, and to copy it again |
| Bad chunk | which part, and to copy it again. **A** plays anyway |

## 64 MB on 128 MB consoles

Both, always, with no setting:

- the XBE's 64 MB flag (`imagebld /LIMITMEM`)
- at boot, claim every page above 64 MB (`MmAllocateContiguousMemoryEx` over `0x04000000` to `0x07FFFFFF`) and never
  use it, for BIOSes that ignore the flag. If that gets less than all of it, fall back to OpenCrossing-Xbox's
  `xbox_ramlock.c` method. Log how much was held.

## Overclocked and upgraded CPUs

**RXDK's timer is wrong on these consoles.** `QueryPerformanceCounter` in RXDK-Libs (`libs/libxapi/k32/perfctr.c`) returns
the raw CPU cycle count, and `QueryPerformanceFrequency` always answers 733,333,333. On a 1.4 GHz CPU that runs time
almost twice too fast. So:

- **`gxb_time_ns()` is the only clock** (`include/gxb/clock.h`, `src/hw/clock.cpp`). It reads the kernel's ACPI timer
  (`KeQueryPerformanceCounter`), which doesn't follow the CPU's speed. `OSGetTime`, `OSGetTick`, alarms, the frame pacer, audio and the
  watchdog all use it. It works before `main`, on any thread and in interrupts: it turns interrupts off while it reads, and uses no
  floating point. One timer tick is exactly 18 of the Wii's, and the conversion doesn't drift.
- **Each call reads a chipset port**, so it isn't free: about a microsecond is our guess, and `boot.log` has the measured cost. Prime-X
  saw 3% of the CPU go there and filled in with `rdtsc`; we may not. Code that asks many times a frame asks once and keeps the answer.
- We link our own `QueryPerformanceCounter` and `QueryPerformanceFrequency` on top of it (10 MHz), so library code is right too. Of the
  libraries we link, only Direct3D's movie capture calls them. `tools/checks` fails if RXDK's are linked, and `tests/clock` shows the
  calls landing in ours.
- **Check against the display.** Raising the bus speed can also move the ACPI timer. Vertical blanks come from the GPU's own crystal. Time
  them in their interrupt for 3 seconds; if they disagree by more than 1.5%, scale the clock without a jump, then check once more and undo
  the change if it didn't help. Uneven blanks (lost interrupts, a jumping clock) start the 3 seconds over, five times at most. No blanks,
  uneven ones or a clock off by more than 2.5 times: nothing is changed, and the log says why.
- **BIOS patches.** Some BIOSes for upgraded CPUs rewrite `rdtsc` and other bytes in memory. Before the USB and graphics libraries start,
  `gxb_code_repair` compares our code with the XBE on disk and puts back what changed: at most 1,024 bytes a section, and only if every
  section's hash in the file's header is the running program's. In `.text` that is every byte. RXDK's own sections (`D3D`, `XPP`,
  `DSOUND`) hold variables too, so there only changes that replace an `rdtsc` or jump into the kernel are undone. If the file can't be
  read or there are more changes, nothing is written. Every change is logged. The clock never needs the repair: it uses no `rdtsc`.
- **No cycle-counted delays.** RXDK's `libgl` and `libdmusic` have some; we don't link them. In the libraries we do link, the only `rdtsc`
  left are Direct3D's two for swap callback times. Direct3D, DirectSound and the USB code wait with the kernel's
  `KeStallExecutionProcessor`; whether that is right on a faster CPU isn't known, so `boot.log` shows how long a wait of 1000 us really
  takes.
- **The CPU's speed** is timed with a chain of multiplications that takes a known number of cycles, so it needs no `rdtsc` either. Next to
  it the log has the speed the chipset is set to. If the two differ by over 3%, the ACPI timer is probably off.
- **x87 and SSE modes** are per thread: 53-bit doubles (`027F`) and MXCSR `1F80`. `gxb_float_mode_set()` is the first thing in `main` and
  in every thread's start routine.
- **Nothing gets faster with the CPU.** Logic is always 60 steps per second. A faster CPU just misses fewer frames.

### What the other RXDK apps do

Checked in their source and by disassembling the `libxapi.lib` in RXDK-SDK v1.3.21:

| app | method | verdict |
|---|---|---|
| Banjo-Kazooie-X, Majoras-X, Ocarina-Of-Time-X | `MeasureCpu`: time `rdtsc` against `QueryPerformanceCounter` for 20 ms | With this SDK both sides are `rdtsc`, so it always answers 733 MHz. **Don't copy** |
| Star-Fox-64-X, SSB-X | game clock from `QueryPerformanceCounter`; the comment expects the ACPI timer, which BIOS patches don't affect | Right idea, wrong function here. Call `KeQueryPerformanceCounter` directly |
| Mario-Kart-64-X | same, and falls back to 733,333,333 | Same problem |
| PrometheOS | reads the bus and CPU clock settings from the chipset (`cpu_gpu.cpp`), and separately counts cycles over 300 ms of `GetTickCount` (`xboxConfig.cpp`) | **Best reference** for reporting the real speed |
| Prime-X (nxdk) | ACPI timer, checked against the display, with BIOS patches undone | **Best reference** for game time |

Those games may have been built with an older SDK that behaved differently; that wasn't checked. So S02 takes game time from
Prime-X's design, and the set CPU and bus speed from PrometheOS's method. The bus speed also
tells us at boot when the ACPI timer is likely to be off, before the 3-second display check finishes. The speed shown is for
information only; nothing in the game depends on it. PrometheOS is GPL-3.0, so its code can be used here with credit.

Tests: `python3 tests/clock/test_clock.py` runs all of it on a made-up console with the CPU and the timer up to 20% off. On a real one: a stock
console, a real overclock, and a debug build with an empty file `clocktest.txt` beside `default.xbe`. That makes the clock run 20% fast and changes code in
two places the way BIOSes do; the log has to show both repaired.

## Saves

Code: `src/sdk/nand/`. Tests: `python3 tests/nand/run.py`. Nothing here has run on a console yet.

The game writes one file, `GameData.bin` of 48,640 bytes, whole every time. On the Xbox there are four copies of it, and a
save goes over an old one. **It never touches the newest copy, so a power cut at any step leaves the last save as it was.**

```
E:\UDATA\47580001\
  TitleMeta.xbx              the game's name for the dashboard. XAPI writes it at start; we do if it isn't there
  TitleImage.xbx             our picture for the game, 128 x 128 DXT1. XAPI writes it at start if it isn't there, from the XBE's section $$XTIMAGE
  42E8D9C1B38C\              the save's folder. The name is XAPI's hash of "Galaxy-Box"
    1\GameData.bin           four copies of 64 KB, each in a folder of its own
    2\GameData.bin
    3\GameData.bin
    4\GameData.bin
    SaveImage.xbx            the picture, 64 x 64 DXT1, from our assets/save_image.png (save_image.py)
    SaveMeta.xbx             "Name=Galaxy-Box". Without it the dashboard says that the save is damaged. Written last
```

It takes 24 blocks of 16 KB, all of them at the first start. Later saves need no room, so a drive that fills up can't stop them.

### Writing

1. Take a copy that is empty or damaged, else the oldest. Never the newest whole one.
2. Write the game's data into it, flush, read all of it back and compare.
3. Write the header, one sector with the next number and the data's CRC-32. Flush, read back, compare. **This is the swap.**

If any of that fails, the next copy is tried. If all fail, the player is told and the last save is still there.

Why no new file with a rename at the end: a new file and a rename write to the file table and to folders that everything else
hangs on. Writing into a file that is there already writes to that file, and to the date in its own folder.

### What FATX promises

Little, so the rule above only counts on this: a write to one sector doesn't change another.

| fact | source |
|---|---|
| One file table, no second copy and no journal. 64-byte folder entries, eight to a sector, with size and dates | [fat.h and fatx.h](https://github.com/Team-Resurgent/RXDK-Libs/tree/1c4b97e17530a9554edab2ba15af57bdd6ff492d/libs/libxapi/support/fatx) in RXDK-Libs; [File Allocation Table](https://en.wikipedia.org/wiki/File_Allocation_Table) |
| 16 KB clusters on the hard drive | [FATX](https://xboxdevwiki.net/FATX) |
| What the dashboard needs in a save's folder | [Xbox Savegame System](https://xboxdevwiki.net/Xbox_Savegame_System) |

No source says in which order the kernel or the drive writes, whether `FlushFileBuffers` reaches the platter, or that a sector
is written whole. So the tests assume none of it. If a drive only says that it has flushed, up to two saves can be on their way
when the power goes. That is why there are more than two copies.

A new file shows what was on the drive before, which can be a deleted save. So a copy is made as `GameData.bin.new`, filled with
zeros and flushed, and gets its name last.

### At start

Each copy's header is read, then the data of the newest. The first line that fits counts.

| found | then |
|---|---|
| A copy that a later version made, newer than any we can read, which says that this one can't read it | A message. Nothing is written |
| At least one whole copy | The one with the highest number. If something newer was damaged, a message says that the one before it is used |
| Nothing but empty copies, or no files | A new game |
| No copy can be read at all | "The hard drive can't be used". Try again, or go on without saving |
| Damaged copies and no whole one | "Delete it and start again?" Nothing is written until the player says yes |

- A copy whose write was cut still has its old header, whose number is low, so it isn't looked at. Nobody is told about it.
- A cut in the header's own sector can make that copy look damaged. Then the message comes once, and the last save is loaded.
- Each header also names the copies that were damaged or unreadable when it was written. So the message doesn't come again.
- A copy whose folder is lost is not made again while two others are left, because new files write to the shared file table.
- Deleting clears the headers from the oldest to the newest, so a cut in the middle can't bring an older save back.

What is not covered: a cut in the very first seconds, while the files are made, on a drive that writes in the wrong order can
break the save's folder. There is no save to lose then, but saving fails until the save is deleted in the dashboard.

### The header

First sector of each file, little-endian like the rest. The game writes its numbers and checksums in the processor's order, and
nothing else reads them, so there is no reason to swap. For the same reason a Wii save can't be copied over.

| at | what |
|---|---|
| 0 | `GXSV` |
| 4, 8 | our version, 1, and the oldest version that can read the file |
| 12 | number of this save |
| 16, 20 | bytes of the game's data, and their CRC-32. 0 bytes: deleted |
| 24 | when, in seconds since 1 January 2000 |
| 28 | which copies were damaged, by bit |
| 32 | zeros |
| 508 | CRC-32 of the 508 bytes before |

The rest of the first 4 KB is zeros, free for later cards. The game's data starts at 4096. A later version that only adds
something raises the first version number and leaves the second at 1.

### While the game runs

- A thread of ours does the work (16 KB stack). The game's save thread sleeps, the drawing thread goes on. The
  "Saving" window stays at least two seconds anyway, as on the Wii.
- One save is 13 writes and 2 flushes, plus the reading back. The log has the time: `[save] written: ok, N ms`.
- The quit combo and the HOME menu wait until a save has ended: `isPreparedReset()` says no while one runs. A crash or a hang is
  the same as a power cut.
- No message stops the game for good. With a full, broken or read-only drive the player can go on without saving.
