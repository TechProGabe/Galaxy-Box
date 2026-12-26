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

In `E:\UDATA\47580001\`:

| file | holds |
|---|---|
| `boot.log`, `boot_prev.log` | this run and the one before. At most 512 KB: the first 256 KB stay, the rest is overwritten in turn. Without a writable E: it is `D:\boot.log` |
| `crash.log`, `hang.log` | the last crash or hang: the facts every report needs, the last 8 KB of the log, the report. The report is in `boot.log` too |
| `blackbox.txt` | one disk sector, rewritten every second: state, frame, free memory, last log lines. The next start copies it into `boot.log` if the run didn't end normally |

```bash
python3 tools/sym.py boot.log --map default.map     # function names under every address of a report
```

The map must be from the same build, so keep `default.map` beside each `default.xbe` you give away. `sym.py` compares the build ID and the places
of three functions, and refuses another map with exit code 3. A call marked `?` is in doubt: there are no frame pointers, so calls are found
by looking on the stack for addresses that come right after a call instruction, and old ones can lie there.

**In code** (`include/gxb/`):

- `gxb_log("...")` from any thread, also with interrupts off. Until `gxb_log_start_writer()` each line is on the disk when it returns; after
  that a low-priority thread writes it within 50 ms. If the disk falls 8 KB behind, lines are dropped and counted: `(12 lines lost)`.
- `gxb_log_fact()` for lines that every report should repeat: pack version, CPU speed, video mode. `GXB_LOG_ONCE("stub: DVDOpen")` for stubs.
- `gxb_fatal("pool scene: asked %u, free %u", ...)` stops with a full report.
- **Every thread's body goes through `gxb_crash_guard(fn, arg, "name")`.** RXDK's library was built without its own exception handler, so
  `SetUnhandledExceptionFilter` does nothing, and a crash in a thread without the guard is a silent freeze.
- `gxb_watchdog_frame()` for each picture, `gxb_watchdog_loading(1)` and `(0)` around a load, `gxb_watchdog_progress()` for each step of a long
  job without pictures. No frame for 10 seconds, or 60 while loading and before the first frame, is a hang.

After a hang the front LED blinks orange, after a crash red. **L + R + Back + Black** then leads to the dashboard, as long as the controller still
answers; the power button always works.

**What leaves no report:** a crash inside an interrupt or a thread that a library started, and a freeze of the whole machine. For those there is
only the black box. A stack overflow is reported in crash-test builds only, until a console has shown that it works; otherwise it freezes, and
the log may say `[stack] thread "main" has used all of its stack`. If the file system itself crashed, nothing can be written, but the LED is set first.

`python3 tools/build.py --crash-test` makes a build that crashes on purpose, for [the owner's test](first-boot.md#later-crashes-and-hangs-s01). Its
report must name `test_inner`, `test_middle` and `test_outer`, in that order. None of this has been tried on a console yet.

Tests without a console: `python3 tests/crash/test_crash.py`. Threads: `python3 tests/os/test_os.py`.

## Tests that pass on a Mac and fail on Linux

- **Missing includes.** macOS's C++ headers include each other, Linux's often don't. Check with
  `clang++ -D_LIBCPP_REMOVE_TRANSITIVE_INCLUDES` (through `CXX=`, with a small script that adds the flag).
- **Petari's intrinsics.** `revolution/types.h` declares `__fabs`, `__fabsf` and `__abs`, and Linux's `math.h` does too, in another way. A file
  that includes both doesn't compile. `tests/nand/run.py` gives our own files a copy of `types.h` without them.
- **Timing.** The runners on GitHub have few processors. A test of threads has to pass with every processor busy.
- **Unused code.** With the sanitizers on, Linux's own linker keeps every function that a variable mentions, so game code that nothing
  uses asks for the rest of the game. `tests/targets/run.py` links with our own `ld.lld` and `-Wl,--gc-sections`.
- **`operator new`.** The thread sanitizer on Linux has its own, and a test that brings the game's can't link. `tests/nand/run.py` links
  that one program with `--driver-mode=gcc -lstdc++ -lm`. The runner's clang is version 18: options of newer ones may do nothing there.
