# Working on Galaxy-Box

You are one of several agents building this in parallel. The plan is settled; your job is one card.

## Read, in this order

1. [docs/PLAN.md](docs/PLAN.md): goal, architecture, milestones, risks
2. [docs/decisions.md](docs/decisions.md): what is already decided. Don't reopen these; add to them
3. [docs/tasks.md](docs/tasks.md): the cards
4. The doc for your workstream:

| cards | doc |
|---|---|
| F, D, H | [toolchain.md](docs/toolchain.md), [testing.md](docs/testing.md) |
| P | [prep-tool.md](docs/prep-tool.md) |
| S | [boot-safety.md](docs/boot-safety.md) |
| M | [memory.md](docs/memory.md) |
| G | [renderer.md](docs/renderer.md) |
| A | [audio.md](docs/audio.md) |
| I, U | [controls-and-ui.md](docs/controls-and-ui.md) |
| O | [performance.md](docs/performance.md) |
| all | [sources.md](docs/sources.md): pinned references and which file to start from |
| D, S, M, G, O | [lessons-from-rxdk-ports.md](docs/lessons-from-rxdk-ports.md): problems already solved on this toolchain |

## Taking a card

1. Pick a card whose **needs** are all merged.
2. Claim it by pushing an empty branch named `task/<ID>`, for example `task/G03`. If the push is
   rejected because the branch exists, someone has it: pick another.
3. Edit only the paths the card **owns**. If you need a change elsewhere, ask for it in your PR or
   make it a separate small PR. Shared headers in `include/gxb/` change only through their owner card.
4. Open a PR into `main` titled `<ID>: what it does`. CI must be green. Say what you verified and
   what you could not.
5. In the same PR, tick the card in `docs/tasks.md`, and update the doc that owns the behavior.

If a card turns out to be wrong or impossible, don't quietly change its goal. Write what you found
in the PR and in `docs/decisions.md`, and stop.

## Hard rules

- **Never commit game data**: disc images, extracted files, converted packs, textures, audio, saves,
  BIOS files, encryption keys. Hashes, sizes, counts and histograms are fine.
- **Never commit game code.** Petari is fetched. Changes to it are patches in `port/patches/`.
- **Original art only.** Boot screen, icon, logo and any new UI art are ours: no Nintendo or Microsoft
  characters, logos, fonts, music or look-alikes. Anything that has to match the game is read from
  the player's own pack at run time.
- **Don't send anything to Petari** (issues, PRs, comments). That project does not accept
  AI-generated contributions. Respect it.
- **Never read the CPU timestamp counter for time.** No `rdtsc`, no `QueryPerformanceCounter`, no
  `733` constants. Use `gxb_time_ns()`. CI fails the build otherwise ([why](docs/boot-safety.md)).
- **Be ruthless with memory.** The ten rules in [memory.md](docs/memory.md) decide merges. New memory is paid for by shrinking something else.
- **Optimizations must not change the simulation.** Prove it with the state-hash test (H04).
- **Say what you measured, and where.** xemu speeds are not console speeds. Only numbers from a real
  console count toward a performance gate.
- **Works on Mac and Windows.** Developer scripts are Python 3 with the standard library only, no shell scripts.
- Pin everything. No `latest` downloads in CI.

## What agents can't do

No agent has the disc, a BIOS, or a console. Cards marked **OWNER** need Gabe. Write those steps as
one command or one click, with the exact output file to send back.

## Style

C++17 for the port layer in `src/`, C for hot kernels, Rust for `prep/`. Match the surrounding code.
Comments explain why, not what. Patches to Petari stay as small as possible: prefer a one-line hook
into `src/port/` over logic inside the patch.
