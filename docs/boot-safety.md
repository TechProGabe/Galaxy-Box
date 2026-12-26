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

- **`gxb_time_ns()` is the only clock.** It reads the kernel's ACPI timer (`KeQueryPerformanceCounter`), which doesn't
  follow the CPU's speed. `OSGetTime`, `OSGetTick`, alarms, the frame pacer, audio and the watchdog all use it.
- We link our own `QueryPerformanceCounter` and `QueryPerformanceFrequency` on top of it, so library code is right too. The map file
  check proves RXDK's versions didn't get linked.
- **Check against the display.** Raising the bus speed can also move the ACPI timer. Vertical blanks come from the
  GPU's own crystal. Count them against the clock for 3 seconds; if they disagree by more than 1.5%, scale the
  clock, then check once more and undo the change if it didn't help.
- **BIOS patches.** Some BIOSes for upgraded CPUs rewrite `rdtsc` and other bytes in memory. Before anything else runs,
  compare our code with `default.xbe` on disk and put back what changed (at most 1,024 bytes, same build only).
- **No cycle-counted delays.** RXDK's `libgl` and `libdmusic` have some; we don't link them. Search the libraries we do link (S02).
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
Prime-X's design and shows CPU and bus speed on the loading screen and in `boot.log` with PrometheOS's method. The bus speed also
tells us at boot when the ACPI timer is likely to be off, before the 3-second display check finishes. The speed shown is for
information only; nothing in the game depends on it. PrometheOS is GPL-3.0, so its code can be used here with credit.

Tests: a stock console, a real overclock, and a test build that skews the clock by 20% to prove the display check works.
