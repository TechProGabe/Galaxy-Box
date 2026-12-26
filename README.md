# Galaxy-Box

A native port of Super Mario Galaxy (USA) to the original Xbox. Not an emulator: the
[Petari](https://github.com/SMGCommunity/Petari) decompilation is rebuilt for the Xbox's Pentium III
and drawn by its NV2A GPU, with data converted from **your own disc dump**.

**Status: planning.** Nothing runs yet. Start with [docs/PLAN.md](docs/PLAN.md).
Agents: read [AGENTS.md](AGENTS.md). To start the build, run one lead session as described in [docs/swarm.md](docs/swarm.md).

| target | |
|---|---|
| Console | Stock 733 MHz, 64 MB. 128 MB consoles run in the first 64 MB. Overclocked and upgraded CPUs run at correct speed |
| Video | 480i and 480p, 4:3 and 16:9. No 720p |
| Frame rate | Locked 30 drawn, full-speed 60 Hz game logic. 60 is a stretch goal |
| Input | Any normal Xbox gamepad. No Wii Remote |
| Building | On Mac, Windows or Linux, and by GitHub Actions |
| Disc | Super Mario Galaxy, USA, `RMGE01` |

## What will and won't be in this repo

No game assets, disc data, Nintendo binaries, encryption keys or game code. Petari is downloaded at a
pinned commit when building; this repo holds only patches to it and our own code. The boot screen,
icon and logo are original artwork.

This is an unofficial fan project, not affiliated with or endorsed by Nintendo or Microsoft.
AI tools (Claude) are used in developing it.
