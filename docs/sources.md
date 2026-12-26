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
| THP movie decoding | Prime-X's SDK layer |
| Options behavior | Prime-X `xbox/src/port/port_menu.cpp`, `xbox/src/hw/xhw_menu.c` |
| Settings file | Prime-X `settings.c` |
| Release workflow and packaging | Prime-X `.github/workflows/build.yml`, `tools/xbox/package_release.py` |
| Profiler, symbolizer, console tools | Prime-X and Melee-X `tools/xbox/` |
| Profile written without LLVM's runtime | Majoras-X `tools/build.py`, for the method only |
| Everything else worth copying from Team Resurgent's ports | [lessons-from-rxdk-ports.md](lessons-from-rxdk-ports.md) |

Lessons already paid for: read `docs/decisions.md` and `docs/history.md` in Prime-X before S, G or U cards.
