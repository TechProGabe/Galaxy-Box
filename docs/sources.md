# Sources and what to take from them

Clone into `ref/` (ignored by git). Never edit there. Pinned to what the plan was written against.

| repo | commit | license | use |
|---|---|---|---|
| [SMGCommunity/Petari](https://github.com/SMGCommunity/Petari) | `91e1a3a7` | CC0 (see D-03) | the game |
| [TechProGabe/Prime-X](https://github.com/TechProGabe/Prime-X) | `429ece07` | GPL-3.0-or-later for `xbox/`, `tools/xbox/` | boot safety, GX layer, clock, options, CI. Newest of the family; start here |
| [TechProGabe/Melee-X](https://github.com/TechProGabe/Melee-X) | `e5e35d8e` | same | PGO, console tools, docs style |
| [TechProGabe/OpenCrossing-Xbox](https://github.com/TechProGabe/OpenCrossing-Xbox) | `f56d9c12` | MIT for the PC layer; Xbox layer's terms unclear, ask Gabe | the backup 64 MB lock |
| [RXDK-SDK](https://github.com/Team-Resurgent/RXDK-SDK) | `0a46d407` | GPL-3.0 (D-02) | headers and libraries |
| [RXDK-Libs](https://github.com/Team-Resurgent/RXDK-Libs) | `1c4b97e1` | same | read to understand D3D8 and DirectSound behavior |
| [RXDK-Tools](https://github.com/Team-Resurgent/RXDK-Tools) | `66ffcc9c` | GPL-3.0 | `imagebld`, deploy and debug tools |
| [RXDK-Samples](https://github.com/Team-Resurgent/RXDK-Samples) | `141959b6` | Microsoft notices in files | read only, copy nothing |
| [Majoras-X](https://github.com/Team-Resurgent/Majoras-X), [Banjo-Kazooie-X](https://github.com/Team-Resurgent/Banjo-Kazooie-X) | `05f60eb9`, `64a80fe2` | no license file: read, don't copy | RXDK build flags, ThinLTO, PGO |
| [PrometheOS-Firmware](https://github.com/Team-Resurgent/PrometheOS-Firmware) | `6c46f93a` | GPL-3.0 | reading real CPU and bus speed: `cpu_gpu.cpp`, `xboxConfig.cpp` |
| [Dethrace-X](https://github.com/Team-Resurgent/Dethrace-X) | `30eaa1ea` | GPL-3.0 | a decompiled C game on RXDK |
| [xemu](https://github.com/xemu-project/xemu) | `ed6d2262` | LGPL-2.0-or-later for `hw/xbox/nv2a/nv2a_regs.h` | the register list for `tests/nv2a/methods.inc`, notice kept; tests only, not in the XBE |
| [Linux](https://github.com/torvalds/linux) nouveau | commit `ee508b821c20` | GPL-2.0/MIT, by file | a fact only, for G17: after a "return" the NV20 still believes it is in a subroutine, and the next call fails. And the numbers of the registers that read the table of colors (`NV_PRMDIO_*` in `dispnv04/nvreg.h`), for the log. No code copied |
| Dolphin `Zelda.cpp`, `Zelda.h` and xemu `vp.c`, `adpcm.h`, `svf.h` | read on GitHub, not pinned | GPL-2.0-or-later (Dolphin); xemu's by file | facts only, for A02: how the Wii's mixer and the Xbox's sound chip count. No code copied |
| [nxdk](https://github.com/XboxDev/nxdk) | `112f0f4a` | GPL-2.0-or-later for `tools/cxbe` | facts only, for `tools/xbe_header.py`: how the picture in an XBE's header is coded, that `cxbe` writes one of its own there (the word "nxdk", `Logo.cpp`), and zeros for the signature (`Xbe.cpp`). So a console that runs nxdk's programs asks for neither. No code copied |
| [Nebula](https://github.com/keepvaibin/nebula) | `e10421e3` | GPL-3.0-**only** plus a notice to keep; `native/petari/` is CC0 | a finished PC port built from Petari. See "Other Galaxy ports" |
| [smg-ps2](https://github.com/danielnuld/smg-ps2) | `1ebd3462` | none: read, don't copy | Galaxy on a PlayStation 2, playable to the ending in 32 MB. See "Other Galaxy ports" |

None of Team Resurgent's game ports builds an XBE in GitHub Actions, so our CI is new work.

The org has 193 repos. The rest were looked at by name and description and skipped: Xbox 360, modchip, dashboard and hardware projects, or forks.

## Start from these files

| for | file |
|---|---|
| Hold memory above 64 MB | Prime-X `xbox/src/hw/xhw_sys.c`, `xhw_mem_hold_upper` |
| Clock and display check | same file, `acpi_ns`, `xhw_clock_boot`, `xhw_time_ns`, `xhw_clock_display_frame` |
| Undo BIOS patches | Prime-X `xbox/src/hw/xhw_code_repair.c` |
| Disc check flow and messages | Prime-X `xbox/src/sdk/dvd.c`, `boot.c` |
| GX state, vertices, textures, copies | Prime-X `xbox/src/sdk/gx/` |
| Vertex programs, combiners, fog | Prime-X `xbox/src/hw/nv2a_vp.c`, `nv2a_rc.c`, `nv2a_fog.c` |
| Their tests | Prime-X and Melee-X `tools/xbox/test_*.py`, `tests/xbox/` |
| THP movie decoding | our own, from the JPEG standard and Petari's headers |
| Options behavior | Prime-X `xbox/src/port/port_menu.cpp`, `xbox/src/hw/xhw_menu.c` |
| Settings file | Prime-X `settings.c` |
| Release workflow and packaging | Prime-X `.github/workflows/build.yml`, `tools/xbox/package_release.py` |
| Profiler, symbolizer, console tools | Prime-X and Melee-X `tools/xbox/` |
| Profile written without LLVM's runtime | Majoras-X `tools/build.py`, for the method only |
| Everything else worth copying from Team Resurgent's ports | [lessons-from-rxdk-ports.md](lessons-from-rxdk-ports.md) |

Lessons already paid for: read `docs/decisions.md` and `docs/history.md` in Prime-X before S, G or U cards.

## Other Galaxy ports

Found by Gabe on 2026-12-25. Both follow Petari and both run the whole game, so many of our open questions are already answered there.
Neither was run by us; treat their claims as claims. A clone of Nebula at its pin is kept in the shared cache, `~/.cache/galaxy-box/ref/nebula`.

**Nebula** runs Petari's C++ natively on little-endian machines: byte order, bit fields, empty math helpers, functions Petari lacks.

- `native/petari/` is their edited copy of Petari, under CC0 like the original. Compare it with our tree when a file misbehaves. A fix taken from there
  goes in a normal patch, as small as possible, with "from Nebula" in the commit message.
- Their own code (`runtime/`, `native/host/`, `native/math/`, `native/include/`, `platform/`, `crates/`, `installer/`, `tools/`) is GPL-3.0-only and **may be
  copied or adapted** (D-25). A file that holds any of it starts with their SPDX and copyright lines, `Copyright (C) 2026 keepvaibin (Nebula Engine)`, then
  a line saying which file and commit it came from and that it was changed. `NOTICE` keeps their notice, and the options menu or loading screen credits them.
- **Not** covered: `third_party/` and anything `THIRD-PARTY-NOTICES.md` lists. Check that part's own license first; NVIDIA, Intel and Microsoft terms are out.
  Their icons and artwork are out too (D-15).
- Copy when it's quicker *and* fits: 32-bit, 64 MB, no exceptions, RTTI or heap in play. Most of its converters and logic fixes will; its renderer won't.
- It targets 64-bit PCs with gigabytes of memory, so its renderer, loading and memory use are no model for ours.

**smg-ps2** is a rewrite in C for a slower console with half our memory. No license, so take facts only, never code or tables; some of its files may
hold data made from the game.

- `docs/jaudio2-formats.md`: sound banks, sequences, envelopes and pitch (P10, A02, A04).
- `docs/sources.md`: which archives, zones and sound banks a scene loads, and the game's heaps (M01 to M04).
- `docs/sfx-cut.csv` and `tools/sfxcut.py`: which sounds they dropped to fit. Ideas for A04, not data for us.
