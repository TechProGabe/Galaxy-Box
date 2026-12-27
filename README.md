<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/logo/lockup-dark.svg">
    <img src="docs/logo/lockup-light.svg" alt="Galaxy-Box: a native port for the original Xbox" width="640">
  </picture>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/status-in%20development-ffb95e" alt="status: in development">
  <img src="https://img.shields.io/badge/platform-Original%20Xbox-107c10" alt="platform: Original Xbox">
  <img src="https://img.shields.io/badge/runs%20on-real%20hardware-2ea44f" alt="runs on real hardware">
  <img src="https://img.shields.io/badge/memory-64%20MB-8a2be2" alt="memory: 64 MB">
  <img src="https://img.shields.io/badge/video-480i%20%7C%20480p-1f6fe0" alt="video: 480i, 480p">
  <img src="https://img.shields.io/badge/disc-not%20included-lightgrey" alt="disc not included">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0--only-555555" alt="license: GPL-3.0-only"></a>
</p>
<!-- When the repository is public and has a release, add these three to the row above:
  <a href="https://github.com/TechProGabe/galaxy-box/actions/workflows/ci.yml"><img src="https://github.com/TechProGabe/galaxy-box/actions/workflows/ci.yml/badge.svg" alt="build"></a>
  <a href="https://github.com/TechProGabe/galaxy-box/releases/latest"><img src="https://img.shields.io/github/v/release/TechProGabe/galaxy-box?label=release&color=52b043" alt="latest release"></a>
  <a href="https://github.com/TechProGabe/galaxy-box/releases"><img src="https://img.shields.io/github/downloads/TechProGabe/galaxy-box/total?color=ffb95e" alt="downloads"></a>
-->

Super Mario Galaxy, running natively on an original Xbox. No emulator: the game's own decompiled code is rebuilt for the Xbox's Pentium III and drawn by its NV2A GPU, with the data from your own disc.

It's a Wii game with 88 MB of memory to live in, on a console from 2001 with 64. I wanted to see if it fits. It does.

<p align="center">
  <img src="docs/loading-screen.png" alt="The loading screen: a black hole with a glowing green disc, the name Galaxy-Box and a progress bar" width="480"><br>
  <sub>The loading screen. The disc around the black hole is the progress bar, and yes, the box gets eaten.</sub>
</p>

## Where it stands

**There is no release yet.** No download, just the source. It already plays on my stock 64 MB console, and I'm working on speed.

**What works**

- On the real console I have played the title, the file select, the observatory, the first planet, Good Egg, Honeyhive, Gusty Garden and others
- All 47 stages load and play for a few seconds with the real files, in the made-up Xbox I [test with](docs/testing.md#pictures-without-a-console) on a computer
- 480i and 480p, 4:3 and 16:9
- The game's logic at its full 60 steps a second, with up to 30 pictures a second drawn
- Saves, rumble, and the star pointer on the right stick
- Star Bits near you come by themselves. You can turn that off
- Hold **Start** to skip movies and cutscenes
- English, French and Spanish: your dashboard's language, or pick one in Port Options (Back, then L)

**What doesn't, yet**

- **Speed.** Calm scenes hold 30 fps. Busy fights drop to 15 to 20
- **Every stage on a real console.** Loading isn't finishing, and I haven't played them all. The ray surfing and ball rolling controls are built, but still need their turn on the console
- **An easy way to make the game files.** The drag and drop page isn't online yet. The [command line](#make-the-game-files) works

## What you need

- An original Xbox that runs homebrew (softmod or modchip). 64 MB is enough, and a 128 MB console uses only its first 64
- Your own dump of **Super Mario Galaxy, USA** (game ID `RMGE01`), as an **`.rvz` file**. No other region or version works. If yours is an `.iso` or `.wbfs`, turn it into an `.rvz` with [Dolphin](https://dolphin-emu.org) first: right-click the game, **Convert File**, format RVZ, **Convert**
- About 4 GB free on the Xbox
- A way to copy files to it. Most dashboards of modded consoles have an FTP server
- A normal Xbox controller. No Wii Remote

Nothing from Nintendo comes with this, so please don't ask me for the game.

## Make the game files

`gxprep` checks your dump and turns it into files that the Xbox can load. It runs on your computer and uploads nothing.

It takes an `.rvz` as it is. An `.iso` or `.wbfs` works only with your own Wii's common key: add `--key FILE`.

With [Rust](https://rustup.rs) 1.85 or newer installed:

```sh
cd prep
cargo run --locked --release -p gxprep -- check "your dump.rvz"
cargo run --locked --release -p gxprep -- pack "your dump.rvz" "../../game files"
```

`check` only says whether it's the right disc and undamaged. `pack` checks too, then writes `GALAXY.GXP` and, if it's over 2 GB, `GALAXY.001`. Those are made from your disc: keep them to yourself. More in [docs/prep-tool.md](docs/prep-tool.md).

## Install

Until there's a release, [build](#build-it) `default.xbe` first.

1. Make a folder `Galaxy-Box` where your dashboard looks for apps or games, like `E:\Apps` or `F:\Games`.
2. Copy `default.xbe` and all the `GALAXY` files into it. If your FTP program has a transfer type, pick **binary**.
3. Start Galaxy-Box from the dashboard. The first start checks all the files, which takes a while. Later ones are quick.

**Updating:** copy the new `default.xbe` over the old one. Your saves and settings are in `E:\UDATA\47580001` and stay put. If the game files are too old for the new version, the screen says so.

## Controls

| Xbox | does |
|---|---|
| Left stick | move |
| Right stick | star pointer (click: back to the middle) |
| A | jump, confirm, grab a pull star |
| X or Y | spin |
| B | back in menus, spin in play |
| Right trigger | shoot Star Bits |
| Left trigger | crouch, ground pound |
| White, or click the left stick | camera behind Mario |
| D-pad | turn the camera, move in menus |
| Start | pause. Hold it to skip a movie or a cutscene |
| Back | port options |
| L + R + Back + Black | quit to the dashboard |

Would you rather have the camera on the right stick? There's an option for that, and then a light pull on the right trigger aims. A second controller is the co-star. All the details are in [docs/controls-and-ui.md](docs/controls-and-ui.md).

## Options

Press **Back** anywhere, or pick **Port Options** on the title screen or in the pause menu.

| page | what's there |
|---|---|
| Video | 480p or 480i `*`, widescreen `*`, picture size and position, bloom, FPS counter |
| Controls | right stick as pointer or camera, pointer speed and magnet, auto-grab of Star Bits, inverted camera, rumble, dead zone, tilt strength |
| Sound | music, effects, and the sounds that came out of the Wii Remote |
| System | language `*`, check the game files again, defaults, quit to the dashboard |

`*` applies after a restart. If your cable or dashboard doesn't allow 480p, you get 480i.

## Build it

You need Python 3.10 or newer and Git, on a Mac, Windows or Linux. The scripts get the rest, the compiler too. It doesn't need Visual Studio or Docker. Put the repository in a folder without a space in its path.

```sh
git clone https://github.com/TechProGabe/galaxy-box.git
cd galaxy-box
python3 tools/setup.py          # the pinned tools
python3 tools/petari.py sync    # the game's source, with our patches
GXB_START_GAME=1 python3 tools/build.py
```

On Windows, in PowerShell, the last three are:

```powershell
py tools\setup.py
py tools\petari.py sync
$env:GXB_START_GAME=1; py tools\build.py
```

That makes `build-xbox/default.xbe`. Without `GXB_START_GAME` the program stops before the game. `python3 tools/deploy.py` copies it to your Xbox by FTP.

The toolchain is in [docs/toolchain.md](docs/toolchain.md), the tests are in [docs/testing.md](docs/testing.md).

## How it works

- **The game** is [Petari](https://github.com/SMGCommunity/Petari), the decompilation. It's fetched at a pinned commit and patched from `port/patches/`. No game code is in this repo.
- **The heavy lifting happens on your computer.** Textures, models and sound are converted into the Xbox's own formats once, so the console has [one copy in memory and nothing to convert](docs/memory.md).
- **Two steps, one picture.** The logic runs 60 times a second, as on the Wii, and every second step is drawn. That buys back most of what the Xbox lacks. See [docs/performance.md](docs/performance.md).
- **The Wii's graphics chip is translated.** Its color stages become the NV2A's combiners, and vertex programs are written on the console the first time they're needed. See [docs/renderer.md](docs/renderer.md).
- **I test on a made-up Xbox.** It runs the real `default.xbe` on a computer and saves the pictures. See [docs/testing.md](docs/testing.md).

The whole plan is in [docs/PLAN.md](docs/PLAN.md).

## Thanks

This port stands on other people's work:

- **[Petari](https://github.com/SMGCommunity/Petari)** by SMGCommunity. The whole game, as source. Without it there is no port. Please don't take problems of this port to them.
- **[RXDK](https://github.com/Team-Resurgent)** by Team Resurgent, the compiler and libraries that make the Xbox program, and their **[PrometheOS](https://github.com/Team-Resurgent/PrometheOS-Firmware)**, for how to read the CPU's speed.
- **[Nebula Engine](https://github.com/keepvaibin/nebula)** by keepvaibin, a PC port from the same decompilation. Parts are adapted here.
- **[Dolphin](https://dolphin-emu.org)**, for describing its disc format so well, and **[xemu](https://xemu.app)**, for what its source says about the Xbox's chips.
- My own **[Prime-X](https://github.com/TechProGabe/Prime-X)**, **[Melee-X](https://github.com/TechProGabe/Melee-X)** and **[OpenCrossing-Xbox](https://github.com/TechProGabe/OpenCrossing-Xbox)**, where a lot of this was learned the hard way.

The music on the loading screen was made with Suno, an AI music service. [NOTICE](NOTICE) has the full list with the licenses.

## Legal

There are no game assets, disc data, Nintendo binaries, encryption keys or game code in this repo, and there never will be. The logo, the icon and the loading screen are original.

This is an unofficial fan project, not affiliated with or endorsed by Nintendo or Microsoft. Super Mario Galaxy belongs to Nintendo, and Xbox is Microsoft's. Galaxy-Box is licensed under the [GPL, version 3 only](LICENSE).

AI tools (Claude) are used in making it.

<sub>Agents: read [AGENTS.md](AGENTS.md) first.</sub>
