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

A pass is recorded with the pack's root hash, size and write time, so it isn't repeated. **L + R + Y** at boot or an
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
