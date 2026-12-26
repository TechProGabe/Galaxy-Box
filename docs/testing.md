# Testing

| level | runs where | proves |
|---|---|---|
| Unit tests | CI | converters, combiners, vertex programs, clock logic, pack reader, ADPCM loops |
| Prep tool in a browser | CI, Playwright | page opens from `file://`, makes a pack from a made-up disc, makes no network requests |
| Host build | CI and any Linux machine | the game code itself, as a 32-bit Linux program with no graphics. Catches crashes, bad struct sizes, missing functions |
| State hash | host build and console | an optimization didn't change the game |
| xemu | owner's computer | boot, screens, memory. Needs a BIOS we can't ship, so never in CI. Its speed means nothing |
| Console | owner | speed, sound, clock, real drives. The only place gates M0, M2, M3 and M5 pass |

## Host build

It is a Linux program, so on Windows it runs in WSL2 and on a Mac in Docker, where 32-bit x86 is emulated and slow. That's
fine: CI runs it for every batch of merges to `dev`, and nobody needs it to build or test an XBE.

32-bit so pointers and structs match the Xbox. Same game code and port layer; `src/hw/` is swapped for a Linux version, and the renderer
records GX calls instead of drawing. With a made-up pack it runs in CI. With the owner's real pack it runs whole
galaxies overnight without an Xbox, which finds most crashes before a console ever sees them.

The made-up pack comes from `cargo run -p gxfixture -- --size tiny|stage <folder>`, run in `prep/`. `tiny` goes through every converter; `stage` has
what the game loads up to file select. A card that changes a converter's output on purpose also updates the golden hashes in
`tests/fixtures/gen/tests/packs.rs`. How to add a file: [README](../tests/fixtures/gen/README.md).

## State hash

Every N steps, hash the player's position, speed and state, the random seed and each actor's position and state. The same input must give the same hashes
before and after an optimization. Compare host with host and console with console: x87 and SSE rounding may differ between builds with different
flags, so a reference is only good for the same math flags.

## Owner runs

One command, one file back. Python, so they work the same on Mac and Windows. `tools/owner/`:

| script | does |
|---|---|
| `make_manifest` | hash list and census from the real dump |
| `run_host` | host build over chosen stages with the real pack |
| `deploy` | FTP a build to the Xbox |
| `collect` | pull logs, and pack them with everything that isn't text removed |

Reports go in `reports/` as text. Screenshots and packs never do.

## Logs on the console

`E:\UDATA\<title id>\`: `boot.log`, `boot_prev.log`, `crash.log`, `hang.log`. Each starts with the build, pack version, CPU speed, memory and video mode.
Keep the map file for each released build so crashes can be read later (`tools/sym.py`).
