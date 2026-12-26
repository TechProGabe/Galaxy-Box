# Decisions

Newest at the bottom. "Gabe" means the owner decided; "plan" means the planner did, with the reason.

| ID | decision | by | why |
|---|---|---|---|
| D-01 | Native port of the Petari decompilation, not an emulator | plan | A Wii emulator on a 733 MHz CPU is hopeless; native ports already work on this console |
| D-02 | Build with Team Resurgent's RXDK | Gabe | One C++ ABI, clang, libc++, D3D8 with push-buffer access, DirectSound, USB pad support. Note below |
| D-03 | Petari is fetched at a pinned commit and patched; its code is not in this repo | plan | Keeps game code out, keeps our changes reviewable |
| D-04 | USA disc only, `RMGE01` | Gabe | PAL is out of scope. Keep Petari's version switches intact so it could come later |
| D-05 | A PC prep tool converts the dump. The Xbox never reads the raw ISO | Gabe | The ISO is 4.7 GB and Xbox drives cap files at 4 GB; the disc is encrypted; conversion saves RAM and CPU |
| D-06 | The prep tool is one web page that runs locally, on Mac and PC | Gabe asked for easy, no security workarounds; plan chose the form | Nothing to install or sign, so nothing to unblock. See [prep-tool.md](prep-tool.md) |
| D-07 | 480i and 480p only, 4:3 and 16:9 widescreen like the Wii | Gabe | |
| D-08 | Locked 30 drawn over 60 Hz logic first; 60 later | Gabe | |
| D-09 | Right stick is the pointer by default; right stick as camera is an option | Gabe | |
| D-10 | Always run in 64 MB, even on 128 MB consoles, with no setting | Gabe | One memory layout to test |
| D-11 | Overclocked and upgraded CPUs must run at correct speed | Gabe | Mechanism from Prime-X |
| D-12 | Release builds use ThinLTO, PGO and every safe compiler gain | Gabe | [performance.md](performance.md) |
| D-13 | Pack integrity is SHA-1 per 1 MiB chunk under one root hash that the XBE knows | plan | Stronger than a file-name or ID check, and names the damaged part |
| D-14 | Port options are drawn with the game's own window and font data from the player's pack | Gabe asked for a match | Matches without shipping game art |
| D-15 | Loading screen art is original | plan | Ours to ship, and drawable before any disc data is read |
| D-16 | D3D8 for device setup and presentation; draws go straight into the push buffer | plan | D3D8's per-draw checks are too slow for this CPU load; its setup code is worth keeping |
| D-17 | No encryption keys in the repo or the tool | plan | RVZ files hold decrypted data and need none; ISO input takes the user's own key file |
| D-18 | Our code is GPL-3.0-or-later | plan | Melee-X and Prime-X's Xbox layer and RXDK already are |
| D-19 | Development works on Mac and Windows; scripts are Python, not shell | Gabe | [toolchain.md](toolchain.md) |

## Note on D-02: RXDK's origins

RXDK-Libs' own `LICENSE.md` says it is "derived in substantial part from Microsoft's Original Xbox XDK"
and that the GPL "does not, and cannot, relicense" that code. Other files in its repos mention leaked
source. The toolchain (LLVM) is clean. This is Gabe's call to make before a public release, so:

- nothing from RXDK is copied into this repo; it is downloaded when building
- all RXDK use stays behind `src/hw/` and `src/nv2a/`, so moving to nxdk later means rewriting those
  two folders, not the port. Melee-X and Prime-X, both on nxdk, are the proof it can be done

## Note on D-03: Petari

Petari publishes under CC0, which covers its contributors' work, not Nintendo's rights in the game. It
also asks that no AI-generated contributions be sent to it. We don't send any.
