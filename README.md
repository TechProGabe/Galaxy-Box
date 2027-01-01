<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/logo/lockup-dark.svg">
    <img src="docs/logo/lockup-light.svg" alt="Galaxy-Box: a native port for the original Xbox" width="640">
  </picture>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/status-early%20version-ffb95e" alt="status: early version">
  <img src="https://img.shields.io/badge/platform-Original%20Xbox-107c10" alt="platform: Original Xbox">
  <img src="https://img.shields.io/badge/runs%20on-real%20hardware-2ea44f" alt="runs on real hardware">
  <img src="https://img.shields.io/badge/memory-64%20MB-8a2be2" alt="memory: 64 MB">
  <img src="https://img.shields.io/badge/video-480i%20%7C%20480p-1f6fe0" alt="video: 480i, 480p">
  <img src="https://img.shields.io/badge/disc-not%20included-lightgrey" alt="disc not included">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0--only-555555" alt="license: GPL-3.0-only"></a>
</p>

<h2 align="center"><a href="https://techprogabe.github.io/Galaxy-Box/">Get Galaxy-Box at techprogabe.github.io/Galaxy-Box</a></h2>

<p align="center">The website makes the whole folder for your Xbox from your own copy of the game. There's nothing to install.</p>

This is Super Mario Galaxy running on an original Xbox. It's a port of the decompiled game, so there's no emulator involved. The code is compiled for the Xbox's CPU and draws through its own GPU, and the levels, music and everything else come from your disc.

The Wii has 88 MB of memory and the Xbox has 64, so most of the work so far has gone into making it fit.

<p align="center">
  <img src="docs/loading-screen.png" alt="The loading screen: a black hole with a glowing green disc, the name Galaxy-Box and a progress bar" width="480"><br>
  <sub>The loading screen. The ring around the black hole is the progress bar.</sub>
</p>

## Current state

This is an early version. I play it on a stock 64 MB console. So far I've been through the title screen, the file select, the observatory, the first planet, Good Egg, Honeyhive and Gusty Garden there, plus bits of other galaxies. All 47 stages also load and run for a few seconds in the [test setup on my computer](docs/testing.md#pictures-without-a-console), but I haven't played every one of them on the console.

Saves and rumble work. Video can be 480i or 480p, in 4:3 or 16:9. The text is in English, French or Spanish, and it follows your dashboard's language unless you pick one yourself.

The game draws up to 30 fps. The last time I measured Good Egg it stayed between 28 and 30, even in the boss fight. I haven't gone back to the other galaxies since the latest speed work, and some of them were a lot slower before it.

Ray surfing and ball rolling have controls, but I still need to try them on the console.

## What you need

- An original Xbox that can run homebrew, with a softmod or a modchip. The stock 64 MB is fine.
- Your own dump of the USA version of Super Mario Galaxy (game ID `RMGE01`) as an `.rvz` file. Other regions don't work. If you have an `.iso` or `.wbfs`, open it in [Dolphin](https://dolphin-emu.org), right-click the game, choose Convert File and save it as RVZ.
- About 4 GB free on the Xbox.
- Some way to copy files over. Most modded dashboards have FTP.
- A regular Xbox controller.

Please don't ask me for the game. I can't give it to you.

## Install

1. Open the [website](https://techprogabe.github.io/Galaxy-Box/) in Chrome or Edge on a computer. Safari and Firefox work too, but need more free disk space while they work.
2. Drop your `.rvz` on it and choose where to save. It checks the disc and converts it in the browser, and your game isn't uploaded anywhere. You end up with a folder called `Galaxy-Box`.
3. Copy that folder to where your dashboard looks for games, for example `E:\Apps` or `F:\Games`. If your FTP program asks for a transfer type, use binary.
4. Start it from the dashboard. The first time, it checks all the game files, which takes a while.

To update, go back to the website, use "I did this before" and copy the new files over the old ones. Your saves and settings are in `E:\UDATA\47580001`, so they aren't affected. If the game files are too old for the new version, it tells you on screen.

## Converting from the command line

The page uses a program called `gxprep`, which you can also run yourself. You need [Rust](https://rustup.rs) 1.85 or newer:

```sh
cd prep
cargo run --locked --release -p gxprep -- check "your dump.rvz"
cargo run --locked --release -p gxprep -- pack "your dump.rvz" "../../game files"
```

`check` tells you if it's the right disc and if the dump is damaged. `pack` does the same check and then writes `GALAXY.GXP`, plus `GALAXY.001` if it goes over 2 GB. Those files are made from your disc, so don't share them.

You can also pack an `.iso` or `.wbfs` directly if you have your own Wii's common key. Add `--key FILE` for that. There's more in [docs/prep-tool.md](docs/prep-tool.md).

## Controls

| Xbox | does |
|---|---|
| Left stick | move, or aim while you hang on a pull star |
| Right stick | star pointer (click: back to the middle) |
| A | jump, confirm, grab a pull star |
| X or Y | spin, once the game has taught you how (see below) |
| B | back in menus, spin in play |
| Right trigger | shoot Star Bits, or grab the pull star you point at |
| Left trigger | crouch, ground pound |
| White, or click the left stick | camera behind Mario |
| D-pad | turn the camera, move in menus |
| Start | pause, or hold it to skip a movie or a long cutscene |
| Back | port options |
| L + R + Back + Black | quit to the dashboard |

Mario can't spin at the very start, just like on the Wii. X, Y and B do nothing for him until Rosalina gives him a Luma on the first planet, after you've caught the three bunnies.

Star Bits near you get picked up automatically. You can turn that off, and you can also put the camera on the right stick and aim with a light pull on the right trigger. A second controller works as the co-star. The full list is in [docs/controls-and-ui.md](docs/controls-and-ui.md).

## Options

Press Back at any time, or choose Port Options on the title screen or in the pause menu.

| page | what's there |
|---|---|
| Video | 480p or 480i `*`, widescreen `*`, picture size and position, bloom, FPS counter |
| Controls | right stick as pointer or camera, pointer speed and magnet, auto-grab of Star Bits, inverted camera, rumble, dead zone, tilt strength |
| Sound | music, effects, and the sounds that came out of the Wii Remote |
| System | language `*`, check the game files again, defaults, quit to the dashboard |

The ones with a `*` need a restart. If your cable or dashboard doesn't allow 480p, you get 480i.

## Build it

It builds on Mac, Windows and Linux. You need Python 3.10 or newer and Git, and the scripts download the compiler and everything else. The path to the repository can't have a space in it.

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

This makes `build-xbox/default.xbe`. If you leave out `GXB_START_GAME`, the program stops before the game starts. `python3 tools/deploy.py` copies the build to your Xbox over FTP.

See [docs/toolchain.md](docs/toolchain.md) for the compiler and [docs/testing.md](docs/testing.md) for the tests.

## How it works

The game's code comes from [Petari](https://github.com/SMGCommunity/Petari), the decompilation project. The build downloads a fixed version of it and applies the patches in `port/patches/`. This repo doesn't contain any of the game's code.

`gxprep` converts textures, models and sound to formats the Xbox hardware can use directly. The console then loads them once and doesn't have to keep a second copy, which is a big part of how it fits in memory ([docs/memory.md](docs/memory.md)).

The game logic runs at 60 steps a second like on the Wii, but only every second step gets drawn. The Xbox isn't fast enough to draw all of them ([docs/performance.md](docs/performance.md)).

The Wii's graphics chip works quite differently from the Xbox's. Its color settings get translated to the Xbox GPU's register combiners, and the vertex programs are generated on the console when something needs them for the first time ([docs/renderer.md](docs/renderer.md)).

For testing I have a program that runs the real `default.xbe` on a computer and saves what it draws ([docs/testing.md](docs/testing.md)). The plan for the whole port is in [docs/PLAN.md](docs/PLAN.md).

## Thanks

- [Petari](https://github.com/SMGCommunity/Petari) by SMGCommunity, for decompiling the game. Please report problems with this port here and leave them out of it.
- [RXDK](https://github.com/Team-Resurgent) by Team Resurgent, for the compiler and libraries. I also learned how to read the CPU speed from their [PrometheOS](https://github.com/Team-Resurgent/PrometheOS-Firmware).
- [Nebula Engine](https://github.com/keepvaibin/nebula) by keepvaibin, a PC port based on the same decompilation. Some of its code is adapted here.
- [Dolphin](https://dolphin-emu.org), for documenting its disc format, and [xemu](https://xemu.app), whose source answered a lot of questions about the Xbox's chips.

I also reused things from my other ports, [Prime-X](https://github.com/TechProGabe/Prime-X), [Melee-X](https://github.com/TechProGabe/Melee-X) and [OpenCrossing-Xbox](https://github.com/TechProGabe/OpenCrossing-Xbox).

The loading screen music is the [Galaxy-Box Theme](https://github.com/TechProGabe/Galaxy-Box/raw/main/assets/galaxy-box-theme.mp3) (MP3). It was made with Suno, an AI music service. All licenses are in [NOTICE](NOTICE).

## Legal

This repo has no game assets, disc data, Nintendo binaries, encryption keys or game code in it. The logo, the icon and the loading screen were made for this project.

This is a fan project. Nintendo and Microsoft have nothing to do with it. Super Mario Galaxy belongs to Nintendo and Xbox belongs to Microsoft. Galaxy-Box is licensed under the [GPL, version 3 only](LICENSE).

I use AI tools (Claude) to work on this.
