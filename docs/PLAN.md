# The plan

Goal: Super Mario Galaxy (USA), native on a stock 64 MB original Xbox, at 480, playable start to
finish on a normal gamepad, built by GitHub Actions.

## Can it be done?

Probably, and it will be the hardest port of this family. The case for it, with what was checked on
2026-12-26 (see also [what Team Resurgent's ports teach](lessons-from-rxdk-ports.md)):

| question | finding | status |
|---|---|---|
| Is there source? | Petari has source for the whole game. For the USA disc, 1,609 of 2,196 objects are byte-identical to the original. The other 587 have source that isn't proven exact (508 of them in the game and its engine), so expect some behavior bugs there | checked in `configure.py` |
| Does it compile for the Pentium III? | With a handful of header shims, 1,142 of 1,806 C++ files built. The rest fail in about ten shared headers | tested with clang 18 |
| Does the code fit? | The 1,139 files compared came to 2.17 MB as x86 `-Os`, against 2.42 MB as PowerPC. The whole game is 5.4 MB of code on the Wii | measured |
| Can Actions build it? | RXDK's Linux clang linked a C++ and D3D8 program with ThinLTO, and `imagebld` made an XBE, all on Linux with no Visual Studio | tested; not yet run on a console |
| Do ThinLTO and PGO work on game code? | Yes, with RXDK's clang on those 1,142 files. PGO used made-up counts; real ones need a console | tested |
| Is the CPU close? | Wii: 729 MHz PowerPC. Xbox: 733 MHz Pentium III. Drawing half the frames gives back the margin | estimate |
| Does memory fit? | The budget closes on paper at exactly 64 MB, if always-loaded data shrinks from a 29 MB reserve to 14 MB and sound from 14 MB to 5 MB | **estimate, the biggest risk** |

The Wii has 88 MB plus a separate 3 MB for the frame buffer. The Xbox has 64 MB for everything.
That gap decides the design: all the expensive data work moves to the PC.

## Shape of it

```
 your dump (.rvz / .iso)                                   GitHub Actions
        |                                                        |
        v                                                        v
 PREP TOOL (web page, Mac + PC)                       Petari @ pinned commit
  - checks SHA-1 of every file                         + port/patches + src/
  - big-endian -> little-endian                        RXDK clang, ThinLTO + PGO
  - textures -> DXT / NV2A layout                                |
  - models -> NV2A vertex and index buffers                      v
  - sound -> Xbox ADPCM                                     default.xbe
        |                                                        |
        v                                                        |
   GALAXY.GXP (+ .001 ...)  ------------ copied together --------+
   or one ready-to-run Xbox ISO                                  v
                                                    checks the pack's hashes, runs
```

On the console:

| layer | what | where |
|---|---|---|
| Game | Petari's `Game`, `JSystem`, `nw4r`, patched | fetched, `port/patches/` |
| Port hooks | input, saves, options, frame control, stubs for Mii, mail, HOME menu | `src/port/` |
| Wii SDK | the OS, DVD, GX, VI, AX, WPAD, NAND calls the game makes, done on Xbox | `src/sdk/` |
| Renderer | GX state to NV2A push buffer | `src/gx/`, `src/nv2a/` |
| Hardware | boot, clock, memory, files, sound, pads, logs, crash handler | `src/hw/` |

One compiler target for everything (`i686-pc-windows-gnu`). Melee-X's two-target split and its
byte-swapping compiler pass are not needed: RXDK has one C++ ABI, and the prep tool swaps bytes
ahead of time.

## Three ideas the port stands on

1. **Convert on the PC, use in place on the Xbox.** Melee-X and Prime-X convert GameCube textures and
   display lists on the console and keep both copies: about 11 to 12 MB of texture pool and geometry
   cache. Galaxy-Box loads data that is already in NV2A form into memory the GPU can read, so there is
   one copy and no conversion.
2. **Draw once for every two game steps.** The game steps at 60 Hz, as it must for physics and timing,
   and draws at 30. In 33 ms that is two updates and one draw, where the Wii did two and two.
3. **Let the sound chip mix.** The Wii mixed up to 64 voices on a DSP. The Xbox's audio hardware can
   play compressed voices itself, so the CPU doesn't have to.

## Milestones

Each gate must pass before work that depends on it is called done. Cards are in [tasks.md](tasks.md).

| | milestone | gate |
|---|---|---|
| **M0** | It builds | Actions produces an XBE from pinned tools. On a real console it shows the first loading screen, reads the pad, writes `boot.log`, and shows correct time on stock and overclocked CPUs |
| **M1** | It links | Every game object the USA build needs compiles and links. The prep tool accepts the good dump, rejects a bad one, and writes a pack the console verifies |
| **M2** | It boots | Title screen and file select, with sound, on a console |
| **M3** | First planet | The opening and the first galaxy playable to the first star. Memory and frame time measured. **Go/no-go review** |
| **M4** | Whole game | All galaxies, bosses, hub and ending reachable. Saves work. Options menu in |
| **M5** | Fast and solid | 64 MB with at least 1.5 MB free everywhere, locked 30 on every benchmark scene, two-hour soak with no crash |
| **M6** | 1.0 | Final loading screen, second-player pointer, docs, release. Then the 60 fps mode as a stretch |

**The M3 review is real.** If the first galaxy can't get under 64 MB or 33 ms with the levers in
[memory.md](memory.md) and [performance.md](performance.md) used up, stop and decide with Gabe before
building the rest.

## How the swarm runs

One lead Claude Code session gives cards to subagents and merges finished ones into `dev`. `main` moves only when a milestone passes.
The procedure is in [swarm.md](swarm.md).

These lanes barely touch each other, so they can run at once:

| lane | cards | can start |
|---|---|---|
| Foundation and CI | F | now |
| Decomp to x86 | D | now |
| Prep tool | P | now |
| System layer | S | after F02 |
| Renderer | G | shaders and tests now, on hardware after F02 |
| Audio | A | after F02 |
| Test harness | H | after D02 |
| Input and UI | I, U | after F02 |
| Memory | M | after P03 and S03 |
| Optimization | O | flags now, the rest after M3 |

Good first eight: **F01, D01, P01, P02, G01, G02, H05, U01**. Then M09 and O13 as soon as F01 lands: the memory ledger should exist before
anyone allocates anything.

Critical path: `F01 -> D01 -> D02 -> D05 -> S06 -> G06 -> Q02`, with the pack
(`P01 -> P03 -> P04 -> P05`) joining at S06.

## Risks

| risk | how likely | plan |
|---|---|---|
| Scenes don't fit in 64 MB | high | Measure early (M01). Levers in order in [memory.md](memory.md) |
| Two game steps plus a draw don't fit in 33 ms | medium | Levers in [performance.md](performance.md); last resort is a 30 Hz step for distant objects |
| Materials need more than one NV2A pass | certain for some | Count them first (P09), then write the splitter for what exists |
| Water, glass and haze effects | certain | Each gets a purpose-built NV2A version (G10 to G13) |
| Non-matching decomp code has bugs | medium | List of 587 objects kept; suspects first when behavior is off (D08) |
| Agents can't test with real data | certain | Synthetic packs in CI, one-command runs for the owner (H05, H06) |
| RXDK's moving `latest` release breaks CI | medium | Pinned hashes and our own mirror (F01) |
| Petari changes or disappears | low | Pinned commit; the owner keeps a private mirror |

## What only Gabe can do

| when | what |
|---|---|
| M1 | Run the prep tool on the real dump and send back the hash manifest and census (no game data in either) |
| M0, M2, M3, M5 | Run a build on the consoles and send the logs. One stock, one 128 MB, one overclocked if possible |
| M5 | Play through the PGO training route and send the profile |
| M3 | The go/no-go call |
