# Decisions

Newest at the bottom. "Gabe" means the owner decided; "plan" means the planner did, with the reason.

| ID | decision | by | why |
|---|---|---|---|
| D-01 | Native port of the Petari decompilation, not an emulator | plan | A Wii emulator on a 733 MHz CPU is hopeless; native ports already work on this console |
| D-02 | Build with Team Resurgent's RXDK | Gabe | **Final.** Gabe chose it knowing its licensing questions; don't reopen it. One C++ ABI, clang, libc++, D3D8 with push-buffer access, DirectSound, USB pad support |
| D-03 | Petari is fetched at a pinned commit and patched; its code is not in this repo | plan | Keeps game code out, keeps our changes reviewable |
| D-04 | USA disc only, `RMGE01` | Gabe | PAL is out of scope. Keep Petari's version switches intact so it could come later |
| D-05 | A PC prep tool converts the dump. The Xbox never reads the raw ISO | Gabe | The ISO is 4.7 GB and Xbox drives cap files at 4 GB; the disc is encrypted; conversion saves RAM and CPU |
| D-06 | The prep tool is one web page that runs locally, on Mac and PC | Gabe asked for easy, no security workarounds; plan chose the form | Nothing to install or sign, so nothing to unblock. See [prep-tool.md](prep-tool.md) |
| D-07 | 480i and 480p only, 4:3 and 16:9 widescreen like the Wii | Gabe | |
| D-08 | Locked 30 drawn over 60 Hz logic first; 60 later | Gabe | |
| D-09 | Right stick is the pointer by default; right stick as camera is an option | Gabe | Replaced by D-29 |
| D-10 | Always run in 64 MB, even on 128 MB consoles, with no setting | Gabe | One memory layout to test |
| D-11 | Overclocked and upgraded CPUs must run at correct speed | Gabe | Mechanism from Prime-X |
| D-12 | Release builds use ThinLTO, PGO and every safe compiler gain | Gabe | [performance.md](performance.md) |
| D-13 | Pack integrity is SHA-1 per 1 MiB chunk under one root hash that the XBE knows | plan | Stronger than a file-name or ID check, and names the damaged part |
| D-14 | Port options are drawn with the game's own window and font data from the player's pack | Gabe asked for a match | Matches without shipping game art |
| D-15 | Loading screen art is original | plan | Ours to ship, and drawable before any disc data is read |
| D-16 | D3D8 for device setup and presentation; draws go straight into the push buffer | plan | D3D8's per-draw checks are too slow for this CPU load; its setup code is worth keeping |
| D-17 | No encryption keys in the repo or the tool | plan | RVZ files hold decrypted data and need none; ISO input takes the user's own key file |
| D-18 | Our code is GPL-3.0-or-later. **Replaced by D-25** | plan | Melee-X and Prime-X's Xbox layer and RXDK already are |
| D-19 | Development works on Mac and Windows; scripts are Python, not shell | Gabe | [toolchain.md](toolchain.md) |
| D-20 | Memory is managed ruthlessly: every byte has an owner, a budget line and a measured peak | Gabe | Rules in [memory.md](memory.md) |
| D-21 | No exceptions, RTTI or heap use in steady play | plan | Unwind tables reached 18.5 MB in a sister port; see [lessons](lessons-from-rxdk-ports.md) |
| D-22 | ThinLTO import limit 10; PGO merged in Actions with `llvm-profdata` 22.1.8 | plan | Both tested, numbers in [performance.md](performance.md) |
| D-23 | Built by Claude Code subagents under one lead session, merged into `dev`, no pull requests. `main` moves at milestones | Gabe chose subagents and `dev`; plan chose the rest | [swarm.md](swarm.md) |
| D-24 | Title ID `47580001` ("GX", 1), defined once in `CMakeLists.txt` | lead | No retail title uses the `GX` publisher code. It names the save and log folder, so it can't change once people have saves |
| D-25 | The project as a whole is GPL-3.0-**only**, so that Nebula's code can be used, with its notice and credit kept | Gabe: "whatever licence gets us the most code and ahead the fastest" | Nebula already solved many of the same problems. Rules in [sources.md](sources.md#other-galaxy-ports) |
| D-26 | The Wii's thread scheduler runs in software on kernel threads; the Xbox kernel never chooses which game thread runs | lead | The game relies on the Wii's exact rules. Checked step by step against Petari's scheduler. Details in [threads.md](threads.md) |
| D-27 | The game runs 59.94 steps a second (1001/60000 s each) by the clock, on 50 Hz consoles too: normally 2 steps per picture, at most 4. Below 15 pictures a second it slows down instead of catching up | lead | 59.94 is the Wii's own rate. A cap keeps one slow moment from causing the next. Details in [performance.md](performance.md), "Pacing" |
| D-28 | The program never changes the light on the front, also not after a crash or a hang | Gabe | Many modchips use the light themselves, and the two got in each other's way |
| D-29 | Right stick is the camera and star bits near Mario come by themselves, both by default. The pointer all the time, and sweeping up every star bit with it, are options. A `settings.ini` that has them already stays as it is | Replaced by D-30 |
| D-30 | Right stick is the star pointer by default, and star bits near Mario come by themselves, from 800 units instead of 500. The right stick as the camera, and sweeping up every star bit with the pointer, are options. A `settings.ini` that has them already stays as it is | Gabe, 2026-12-27, after playing with D-29 | |
| D-31 | French and Spanish are our own best effort, without a native speaker's check. The language is the dashboard's, or chosen in Port Options | Gabe | Good enough now, and anyone can correct a line later |
| D-32 | The list of stages is behind "Debug mode" in Port Options, off by default | Gabe | Players shouldn't come upon it by accident |

## Note on D-02: using RXDK

RXDK is downloaded at its pinned version when building; its files are not copied into this repo. Use it directly
wherever it helps. There is no nxdk fallback to design for. Hardware code still lives in `src/hw/` and `src/nv2a/`, because the host
build swaps those folders out.

## Note on D-03: Petari

Petari publishes under CC0, which covers its contributors' work, not Nintendo's rights in the game. It
also asks that no AI-generated contributions be sent to it. We don't send any.
