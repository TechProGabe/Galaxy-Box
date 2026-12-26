# Working on Galaxy-Box

Several agents build this in parallel. The plan is settled; unless you are the lead, your job is one card.

## Read, in this order

1. [docs/PLAN.md](docs/PLAN.md): goal, architecture, milestones, risks
2. [docs/decisions.md](docs/decisions.md): what is already decided. Don't reopen these; put new ones in your report
3. [docs/tasks.md](docs/tasks.md): the cards
4. The doc for your workstream:

| cards | doc |
|---|---|
| F, D, H | [toolchain.md](docs/toolchain.md), [testing.md](docs/testing.md) |
| P | [prep-tool.md](docs/prep-tool.md); for models also [mesh-format.md](docs/mesh-format.md) and [model-format.md](docs/model-format.md) |
| S | [boot-safety.md](docs/boot-safety.md), [threads.md](docs/threads.md) |
| M | [memory.md](docs/memory.md) |
| G | [renderer.md](docs/renderer.md), [mesh-format.md](docs/mesh-format.md) |
| A | [audio.md](docs/audio.md) |
| I, U | [controls-and-ui.md](docs/controls-and-ui.md) |
| O | [performance.md](docs/performance.md) |
| all | [sources.md](docs/sources.md): pinned references and which file to start from |
| D, S, M, G, O | [lessons-from-rxdk-ports.md](docs/lessons-from-rxdk-ports.md): problems already solved on this toolchain |

## Working on a card

A lead Claude Code session hands out the cards and merges them into `dev`. If you are the lead, follow
[docs/swarm.md](docs/swarm.md). If you were given a card:

1. Work on `task/<ID>`, started from `origin/dev`.
2. Edit only the paths the card **owns**. If you need a change elsewhere, put it in your report. Shared headers in
   `include/gxb/` change only through their owner card.
3. Update the doc that owns the behavior, if it's not one the lead keeps (`tasks.md`, `PLAN.md`, `decisions.md`).
4. Commit as `<ID>: what it does`. Don't push, merge or open a pull request.
5. Report what you built, what you verified and how, and what you could not verify.

If a card turns out to be wrong or impossible, don't quietly change its goal. Report what you found and stop.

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
