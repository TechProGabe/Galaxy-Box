# Toolchain and CI

## Pins

| what | pin |
|---|---|
| Petari | `91e1a3a725698bf1663a33256ec521911d29f303` |
| RXDK-SDK (headers, libs), v1.3.21 | `0a46d407f9edcde6f0694cd4c012875ffedbd54c` |
| RXDK-Tools `rxdk-managed-linux-x64.zip`, v1.3.21 | SHA-256 `8846e35c6964f1fab2cc7904e75014e112d5df15b449737741f17056d1cea75d` |
| RXDK LLVM `xbox-linux-x64.zip`, reports clang 24.0.0git | SHA-256 `d692e6bafd34100361e7a7f92327e1dc5031c020f65dfa14781c7348e8b3fc52` |
| .NET runtime 8.0.34, CMake 4.5.2, Ninja 1.13.2 | in `tools/pins.json` |

`tools/pins.json` holds every hash, for all four systems, and is what the scripts read.

Both zips come from releases tagged `latest` that upstream overwrites on every push, so a pinned hash
will stop matching one day. So every zip, for all four systems, is also an asset on the `toolchain-1` release of this repo, with
license files and `SOURCES.txt`. RXDK-SDK is an ordinary git checkout at its commit.

`setup.py` looks for each file in this order and checks its SHA-256 wherever it came from:

1. `mirror-toolchain-1/` in the cache folder, if it exists
2. our release: with `GH_TOKEN` or `GITHUB_TOKEN` if set, otherwise with a signed-in `gh`. The repo is private, so it needs one of them
3. the upstream URL. `--mirror-only` skips this step; CI always uses it

A file that doesn't match stops setup with exit code 3; nothing is installed. Tool folders have the pin in their name, so changing a pin
installs next to the old one and worktrees with different pins can share the cache.

`LOADING.GXM`, the loading screen's music, is on a release of its own, `music-1`, and only there. `python3 tools/build.py --music` gets it and
puts it beside `default.xbe`: for every build that somebody is to play. `setup.py` and CI leave it alone, and a build without it is silent.
For a new song make the file with `tools/loading_music.py`, upload it as a new release, `music-2`, and change `music` in `pins.json`: tag,
hash and size. A released file is never replaced. More in [controls-and-ui.md](controls-and-ui.md#loading-screen).

**Changing a pin:** edit `pins.json` and raise the mirror tag (`toolchain-2`), since released files are never replaced. Then run
`python3 tools/setup.py --make-mirror`, which collects all files, licenses, `SOURCES.txt` and `SHA256SUMS` in one folder, and upload that
folder's contents as the new release before pushing.

The archived `Team-Resurgent/RXDK` repo is **not** what we use. It points to the newer repos above.

## The build

`python3 tools/build.py` runs the pinned CMake and Ninja and writes `build-xbox/default.xbe` and `default.map`.

| option | does |
|---|---|
| none | release: `-O2`, ThinLTO with import limit 10 (D-22) |
| `--debug` | `-O1`, frame pointers, no LTO, `GXB_DEBUG=1` |
| `--clean` | rebuild everything. Otherwise only changed files are rebuilt; each kind has its own folder in `build-xbox/` |
| `-v`, `-j N` | show every command; limit how many run at once |

| file | holds |
|---|---|
| `cmake/abi_flags.txt` | the flags our code and the game must share; read by CMake and by `tools/parse_petari.py` |
| `CMakeLists.txt` | all other flags, the title ID, the main thread's stack size, which files get no LTO |
| `cmake/rxdk.cmake` | the toolchain file: which compiler, for which target |
| `cmake/xbe.cmake`, `check_xbe.cmake` | link line, `imagebld` and `tools/xbe_header.py`; then the header check: 64 MB flag, stack, title ID, no `.eh_frame` |
| `cmake/cxxabi.cpp` | the few C++ runtime symbols that are only in `libcpp.lib` |
| `cmake/build_id.cmake` | version, commit and build kind for the log and the loading screen. A `+` means uncommitted changes |
| `cmake/host.cmake` | the host build, see [below](#host-build) |
| `cmake/petari.cmake` | the game: see [The game in the build](#the-game-in-the-build) |
| `cmake/ctors.cpp`, `ctors_first.cpp`, `ctors_last.cpp` | run constructors before `main()`, but not the game's |
| `cmake/opt.cmake` | made by O02; used as soon as it exists. What it may do is at the top of `CMakeLists.txt` |

**Adding a file** under `src/` needs no change anywhere: the build looks for new files each time. `src/host/` is skipped. `src/hw/string.c` and
anything named `*.nolto.c` or `*.nolto.cpp` is built without LTO, for functions the compiler calls by itself. Objects are linked before the
libraries, so ours win.

**Title ID**: `47580001` ("GX", 1). No retail title in MobCat's public list (2,179 entries) uses the `GX` publisher code. Code gets it as `GXB_TITLE_ID`
and `GXB_TITLE_ID_TEXT`.

Built on an Apple Silicon Mac. It has not been run on a console yet: [first-boot.md](first-boot.md).

Things that cost time:

- `-nostdinc` also drops clang's own headers, hence the `-isystem` line.
- `imagebld` needs a .NET 8 runtime. The managed zip has one under `runtime/`, but on Windows it is an installer that changes the whole
  system. We pin Microsoft's plain archives instead; for Apple Silicon it is the same file as the one in the zip.
- `/LIMITMEM` sets the XBE's 64 MB flag. Always pass it.
- The LLVM zips have no execute bits. `setup.py` sets them on every program and script.
- Python from python.org has no TLS certificates on a Mac until an extra step is run. `setup.py` uses the system's.
- The `python3` that comes with Apple's tools is 3.9. `setup.py` says so and stops.
- **The entry point is `XapiTitleStartup`, not `start`.** `start` also links, but runs `main()` without XAPI's setup: no process heap, no
  thread-local storage and no drive letters. Our first example used it.
- Without `/STACK`, the main thread gets 4 KB. We set 256 KB.
- `/DONTMOUNTUD`: by default XAPI mounts the utility drive at boot and may format it. We don't use it.
- **`imagebld` writes `.bss` into the XBE as zeros**, so a big empty array makes the file bigger and boot slower as well as costing RAM.
  It is loaded with the program and can never be freed. Take big blocks at run time.
- `libcppnothrow.lib` holds only `new` and `delete`. libxapi's USB code also wants two RTTI tables, which `cmake/cxxabi.cpp` supplies. Statics
  inside functions are built without a lock (`-fno-threadsafe-statics`), as on the Wii.
- `-Wl,-S` keeps debug sections out of the XBE, `.buildid` too. `--build-id=none` alone doesn't.
- The EXE is the same every time and in any folder. What `imagebld` makes of it isn't, so its header is changed: [the next part](#the-xbes-header).
  XBEs from before that change have the full path of the EXE in them, often with a user name. **Don't give those to anybody.**
- SDK headers come in with `-isystem`, which hides their own warnings.
- `-fprofile-generate` needs a small runtime of our own, and the toolchain has no `llvm-profdata`. Both are solved: see PGO in
  [performance.md](performance.md). The tool has its own pin, `port/pgo/tool.json`, and its own mirror release, `pgo-1`: `python3 tools/pgo.py --make-mirror`
  collects the files, and `--mirror-only` works as in `setup.py`.
- More traps, found by Team Resurgent's ports: [lessons](lessons-from-rxdk-ports.md#traps-with-this-toolchain).

### The XBE's header

`imagebld` writes things into the header that we don't want, and has no options for them. `tools/xbe_header.py` runs right after it in every build
and makes `default.xbe` from its file, which is then deleted:

| place in the header | `imagebld` | ours |
|---|---|---|
| 0x004, 256 bytes | a signature over the header | zeros. It can't be made again, and nxdk writes zeros for every program |
| 0x114, and 0x004 in the certificate | the time of the build | the time of the commit. With uncommitted changes, the time of the commit they are based on; the `+` in the build's name says that there were some. Without git, 0 |
| 0x14C, 0x150: the EXE's path and name | the full path | `default.exe` |
| 0x170, 0x174: a picture and its size | a wordmark of Microsoft's, 690 bytes | GALAXY-BOX in the loading screen's letters, 447 bytes. `--show` prints it |

The picture is 100 x 17 pixels of 16 grays, row by row, in runs. Bit 0 set: one byte, with the length in bits 1 to 3 and the gray in bits 4 to 7.
Otherwise bit 1 is set: two bytes, the low one first, with the length in bits 2 to 11 and the gray in bits 12 to 15.

The path and the picture are the last things in the header, so only they move, and `SizeOfHeaders` (0x108) gets smaller. The script knows this one
layout. With any other it stops the build, says what is different, and leaves no `default.xbe`. The check `header` looks at the result.

## Developing on Mac and Windows

Both are first-class. Anything a developer runs must work on Windows 10/11 and on macOS (Apple Silicon and Intel) from a
plain terminal, with no Visual Studio, WSL or Docker needed to make an XBE.

RXDK publishes its compiler and tools for `windows-x64`, `macos-arm64`, `macos-x64` and `linux-x64`; all eight downloads were checked
to exist. The Linux and Apple Silicon ones have been run. F06 proves the others.

```bash
python3 tools/setup.py     # once: downloads the pinned tools for this computer, checks hashes
python3 tools/build.py     # build-xbox/default.xbe
python3 tools/deploy.py    # FTP to the Xbox
```

On Windows, use `py` instead of `python3`.

| rule | why |
|---|---|
| Scripts are Python 3.10+, standard library only. No bash, `make`, `sed` or `patch` in the normal path | the only thing to install is Python and Git; setup fetches CMake and Ninja |
| Tools are downloaded by the setup script, not a browser | files a script downloads normally don't get macOS's quarantine mark, so there's nothing to unblock. If F06 finds otherwise, fix the packaging, never tell people to turn off security |
| Nothing is installed system-wide; everything goes in one cache folder, by default `~/.cache/galaxy-box` or `%LOCALAPPDATA%\galaxy-box`, set by `GXB_CACHE` | no admin rights, easy to delete |
| LF line endings everywhere, set in `.gitattributes` | patches break on CRLF |
| No symlinks, no names that differ only by case, no path over 120 characters in the repo | Windows and default Mac drives. Petari has none of these problems at the pinned commit |
| The same commit gives the same XBE on every system | F06 compares; if a difference can't be removed, releases come only from CI |

CI runs `setup.py` and `build.py` on Ubuntu for every push, and on `windows-latest` and `macos-latest` too when a push to `dev` changes the
tools or build files, or when the workflow is started by hand. New build files must be added to the list in `ci.yml`'s "Did tools or build
files change?" step.

## Building Petari for x86

All 1,806 files we want build with RXDK's clang. [parse-status.md](parse-status.md) has the count and what is left out. All fixes are in `include/gxb/compat.h`, the flags in `tools/parse_petari.py`, and small patches.

```bash
python3 tools/parse_petari.py                    # parse everything, about 15 seconds; add --emit to build objects too
python3 tools/parse_petari.py src/Game/Map       # one folder or file; --full shows all compiler output
python3 tools/parse_petari.py --warn return-type # list every place that gives one warning
python3 tools/parse_petari.py --report           # rewrite parse-status.md
```

`tools/parse_petari.py` is the only place that knows which of Petari's files we build and with which flags. CMake reads both from
`--print-sources` and `--print-flags` (one per line; add `--c` for C files). Flags that must match the rest of the XBE come from
`cmake/abi_flags.txt`. Optimization level and LTO are not included: they belong to the build type. Don't link the game's files to the CMake
target `gxb_abi`: it adds RXDK's headers and defines.

**Flags for old code.** Decompiled code relies on things C++ leaves undefined, so these stay on in every build, on top of the shared ones:

| flag | because |
|---|---|
| `-fno-strict-aliasing` | floats are read as integers, `Vec` is cast to `TVec3f` |
| `-fwrapv` | signed overflow must wrap |
| `-fno-delete-null-pointer-checks` | `this` and references are compared with null |
| `-fno-strict-return` | without it, a missing `return` runs into whatever code comes next |
| `-fno-finite-loops` | without it, an empty endless loop may be removed |
| `-fno-strict-bool` | any non-zero byte in a `bool` counts as true, as on the Wii |

No flag makes a division by 0 defined: see [nonmatching.md](nonmatching.md#dividing-whole-numbers-by-0).

And one because this is a console: `-fno-c++-static-destructors`. The game never exits, and each destructor would register itself with the C
library at start. Warnings are off with `-Wno-everything -Werror=return-type`; `-w` would silence the second one too.

Never `-ffast-math`. Not `-fno-strict-float-cast-overflow` either: it clamps `(u8)300.0f` to 255 where the Wii gives 44.

**Which headers game code sees.** Only Petari's own (`libs/*/include`, including its small copy of Metrowerks' C headers), `include/gxb/`, and
clang's built-in ones. RXDK's headers are not on the path, so including one by mistake fails at once. The functions behind the C names
(`memcpy`, `sprintf`, `sin`) come from RXDK's libraries at link time. For the port layer that means:

- A file in `src/sdk/` includes Petari's SDK headers, never `windows.h` or `d3d8.h`. A file in `src/hw/` or `src/nv2a/` does the opposite. They
  meet in `include/gxb/`.
- `u32` is `unsigned long`, `s32` is `long`, `size_t` is `unsigned int`, `BOOL` is `int`, `wchar_t` is 16 bits. Petari's `uint32_t` is
  `unsigned long` but RXDK's is `unsigned int`, so C++ functions that take one get different names on the two sides. Functions in
  `include/gxb/` are `extern "C"`.
- `FILE` and `errno` differ between the two. Game code must not use them for real; `__files` shows up at link if it does.

**What patches change.** `__MWERKS__` is not defined. RXDK's clang defines `_XBOX` and `XBOX` by
itself, but nothing in Petari tests them. `GXB_PORT` is ours, for the places where Petari's `#else` was only good enough for an editor:

- List offsets (`ut::LinkList<Pane, 0>`) were 0. They now use the real offset.
- `ATTRIBUTE_ALIGN`, `ATTRIBUTE_PACKED` and `ATTRIBUTE_WEAK` were empty. Weak matters: `Overwrite.cpp` replaces JAudio2 functions.
- `GXPosition3f32` and the other vertex calls wrote to a hardware register. They are now ordinary functions for `src/sdk/gx/` to define (G05).
- `OS_BUS_CLOCK` read a fixed address. It is now the constant 243,000,000, so one tick of `OSGetTime` is 1/60,750,000 second (S02, S04).
- `main` is `gxbGameMain()`, for `src/hw/main.cpp` to call.
- Copying a `va_list` with `*copy = *args` wrote through a wild pointer. Ten functions returned the address of a dead local.

**Compiles, but means something else on x86.** Not fixed here:

| what | who |
|---|---|
| Bit-fields start at the other end; see [nonmatching.md](nonmatching.md#bitfields-read-as-whole-words) | Done in D07; the places left are in the table there |
| A derived class may start inside its base's padding, which Metrowerks may not do. Check types with a base class that are read from disc | Done in D07: `src/port/layout_asserts.cpp` |
| `JASSeqReader::read16` and `read24` read big-endian words in place | Done in D07: they swap as they read, and sequences stay big-endian |
| `f32` to `s32` too large: the Wii gives `0x7FFFFFFF`, x86 `0x80000000`. NaN: both `0x80000000`. `f32` to `u32` below zero: the Wii gives 0 | D08 |
| `__frsqrte` returns the exact value, not the Wii's 12-bit estimate, so results after the refining step can differ in the last bits | D04, O06 |
| Multiply-add rounds twice instead of once. `double` math runs on the x87 unit: set it to 53-bit precision at boot | D04, S02 |
| An enum with no negative value is stored as `unsigned`; Metrowerks used `int`. In C++, comparisons and arithmetic still turn it into `int`, unless one of its values is `0x80000000` or more. In C, and read from a bit-field, it stays unsigned. No comparison in the game depends on it (checked with `-Wsign-compare`) | - |
| Function arguments may be evaluated in another order. Only matters where two of them have side effects, such as two random numbers | D08 |
| 47 files have constructors that run before `main`, and the order between files is the link order | Done in D05: [the game in the build](#the-game-in-the-build) |

`char` is signed, `long` and `long double` are 4 and 8 bytes, enums are 4 bytes: the same on both, and `compat.h` fails the build if that changes.

Defines: `VERSION=1` with `RMGJ01=0 RMGE01=1 RMGP01=2 RMGK01=3 SHIELD=4`. `char` strings are covered next.

**Shift-JIS strings.** Source files are UTF-8, but the game was built with `-enc SJIS` and looks names up by those bytes. Clang has no such
option, so a build step rewrites non-ASCII characters in narrow literals as octal escapes (736 files, 5,082 literals at the pin, about a second
once files are cached):

```bash
python3 tools/sjis.py --tree third_party/petari --out <build>/sjis --depfile <build>/sjis.d
```

`cmake/petari.cmake` runs it before any game file compiles, and gives each one `-ivfsoverlay <build>/sjis/overlay.yaml`:

- A game file depends on `converter.id`, which changes only when the converter does, and is order-only dependent on `sjis.stamp`.
- Nothing else changes: no include paths, no source paths. Clang reads the copy in `<build>/sjis/tree/` whenever it opens the original, also
  through quoted and `../` includes, and `__FILE__`, errors, debug info and depfiles keep the original paths.
- The overlay matches paths by their text. The script writes resolved paths (no symlinks), so compile with those, or the originals are read
  and the strings are silently UTF-8.

Wide, `u`, `U` and `u8` literals are left alone, as is a narrow one joined to them (`L"a" "b"`). Not handled: a narrow non-ASCII literal that a
macro later makes wide; Petari has none. `#x` of a converted literal gives the escapes as text. Where a character has two Unicode forms (wave
dash, minus sign, double vertical line and others), both give the same bytes; Petari only has U+2212, in two names in `SceneObjHolder.cpp`,
which becomes `81 7C`. A character with no CP932 mapping stops the build with its file and line.

Three tables that Petari extracts from the disc's `main.dol` are missing in a clean checkout
(`StoryProgressTable`, `PowerStarNumTable`, `ErrorMessageArchive`). CI has no disc, so they go in the
pack and are loaded at boot (P05, D06). For D06: each is now a pointer, `gxbStoryProgressTable`, `gxbPowerStarNumTable` and
`gxbErrorMessageArchive`, declared in Petari's header of that name. Set all three before `gxbGameMain()`; null until then.

Only Petari's `Game`, `JSystem` and `nw4r` are on the list. Its SDK is rewritten in `src/sdk/`, and RXDK's C library replaces Metrowerks'. If a
card wants to reuse an SDK file, such as `mtx`, never take these: Bluetooth (`bte`, `wpad`, `wud`), `vf`, `nwc24`, `net`, `nand`, `fs`, `esp`, `euart`, `usb`,
MetroTRK, NDEV, and RVLFaceLib. That is well over 400 KB of code before counting data.

## The game in the build

Every build links the whole game into `default.xbe`, but **doesn't start it**: most of the SDK is still stubs. The console shows the loading
screen and the pad test, as before. To start it after the boot steps:

```bash
GXB_START_GAME=1 python3 tools/build.py      # Windows: set GXB_START_GAME=1, then py tools/build.py
```

The setting is read on every run and never kept, so the next plain build is safe again. Without it `gxb_run_game_ctors` isn't in the map.

A clean build takes about 35 seconds on a 10-core Mac, an unchanged one under a second. `tools/petari.py sync` must have run first.

| target in `cmake/petari.cmake` | holds | flags |
|---|---|---|
| `gxb_game` | Petari's files, in link order | the game's |
| `gxb_sdk` | everything in `src/sdk/`, and `src/port/layout_asserts.cpp` | the game's, plus `-Wall -Wextra` for our own code, and `src/` on the include path |
| `gxb_stubs` | `src/sdk/stubs.cpp` | the game's, never LTO |

**Link order** is the original program's, from the addresses in Petari's `splits.txt`; `configure.py` groups files by library, which isn't the
same. The C library runs constructors backwards, all of them, before `main()`. So `--wrap=__main` puts `cmake/ctors.cpp` in its place: ours
run as before, and the game's wait for `gxb_run_game_ctors()`, which goes forwards.

**`tools/check_link.py`** runs after each link and fails the build when a Japanese string is UTF-8, when constructors are out of order, or when a
JSystem function wins over the game's own version in `Overwrite.cpp` or `OverwriteJAudio.cpp`. That last one happened: Petari declares both
weak, and with ThinLTO the last one won. A patch makes the game's strong.

**Stubs.** `src/sdk/stubs.cpp` has one for each function that nobody has written, grouped by the card that will. `tools/stubs.py` writes it from the
linker's list and Petari's headers; what a stub returns is in that script.

- Stubs are weak. To replace one, define the function in any file under `src/sdk/`: nothing else changes and the stub disappears from the
  build. Run `tools/stubs.py` before committing to take it off the list too. After a merge conflict in `stubs.cpp` or `stubs.txt`, take
  either side and run it again.
- Each logs `stub: <name>` the first time it is called.
- The host build has them too, with its own log.
- A new call to a missing function fails the link with its name. `tools/stubs.py` then adds a stub for it.

**C library.** RXDK's, except `snprintf`, `sprintf`, `vsnprintf` and `swprintf`, which come from `src/sdk/clib.cpp`: Metrowerks prints nothing for `%s`
with a null pointer, which the game counts on, and RXDK `(null)`. In RXDK's `swprintf`, `%s` also means a wide string; the game means a narrow one. `sprintf` and its family allocate memory only for a format longer than 126 characters, and no format written in the
game's code is. `new` and `delete` are the game's own, on `JKRHeap`, for the whole program, so **port code can't use `new`** before the
game has made its heaps. Of what we link, only RXDK's own code calls `malloc`.

**Left out:** `ut_RomFont.cpp`. Nothing makes a `RomFont`, and the disc has none of its functions.

## Host build

The port layer as a 32-bit Linux program, with the pinned clang and the Xbox build's data layout, so game code can run without a console.

```bash
python3 tools/build_host.py                   # build-host/release/galaxybox-host; --asan for the sanitizer build
python3 tools/build_host.py --petari          # the game's files for this target, objects only; paths limit it
python3 tests/host/test_host.py               # builds both kinds and runs them
python3 tests/host/test_layout.py [--all]     # struct layouts, Xbox against host
```

**Where it works.** Linux x64 builds and runs it. A Mac builds it and compares layouts, but can't run it: the run tests are skipped and say
`NOT RUN`. The program loads its libraries from the cache folder by full path, so build it on the machine that runs it. Needs a kernel that
runs 32-bit programs; nothing has to be installed. Run `tools/setup.py` and `tools/petari.py sync` first.

**Libraries** come from five Debian 13 i386 packages (11 MB: glibc 2.41, kernel headers, libgcc, clang 22's sanitizer runtime), pinned by
SHA-256 in `src/host/sysroot.json`. They are on a release of their own, `sysroot-1`. Like the other tools they are looked for in
`mirror-sysroot-1/` in the cache folder, then on that release, then at `snapshot.debian.org`, which `--mirror-only` skips. To change one, edit
the file, raise `mirror_tag`, run `python3 tools/build_host.py --make-mirror` and upload the folder it names: packages, their copyright files,
`SOURCES.txt` with the Debian source packages, and `SHA256SUMS`.

**Data layout.** Flags come from `cmake/abi_flags.txt` with another target, plus what Windows does by itself (`HOST_FLAGS` in
`tools/build_host.py`): `-malign-double`, `-fshort-wchar`, `-mms-bitfields`, `-fno-sized-deallocation`. `-ffp-contract=off` is there too. `test_layout.py` has clang print size,
alignment and offsets of every type for both targets: all 7,759 types in the game's 1,807 files are equal. Two consequences:

- Linux's own structs have the wrong shape under these flags. Only `src/host/linux.cpp` is built with Linux's layout, and no struct with
  64-bit members crosses `src/host/linux.h`.
- glibc's wide-character functions expect 32 bits. `src/host/wide.cpp` has 16-bit ones; the build fails if the program imports any other.

**Which files.** `src/` except `src/hw/` and `src/nv2a/` is in both builds, unchanged. `src/host/` is only here. Xbox-only files and what
replaces them are listed at the top of `cmake/host.cmake`; one that isn't listed gives a notice, not an error. Which headers a file gets
goes by folder:

| folder | headers |
|---|---|
| `src/sdk/` | the game's flags and Petari's headers, no Linux ones |
| `src/math/` | Linux's C headers, with Petari's `revolution/mtx.h` before them: a prototype that differs from the SDK's is an error |
| the rest | Linux's C headers, `include/`, `src/` |

H02 adds `src/host/gx_record.cpp`; it is picked up by itself. For the game, D05 gets flags from `build_host.py --print-flags`.

**Memory.** `pool_take("audio", bytes)` takes from a line of `port/ledger.toml`, in whole 4 KB pages. Over budget logs the pool, size asked
and size free, and ends with code 70. The main stack has its ledger size too, except with `--asan`. Blocks start filled with `0xCD`.

**Math, compared with the console.** Same: `float` in SSE, `double` in x87 rounded to 53 bits (`main` sets `027F` and MXCSR `1F80`), no fused
multiply-add, same compiler. Known differences, for whoever compares state hashes (H04):

| what | effect |
|---|---|
| `sin`, `pow`, `atan2` and the like come from glibc, not RXDK's library | last bits. The biggest one: game code that must match needs one shared version |
| `rsqrtss` and `rcpss` give each CPU maker's own estimate | the exact versions are fine; O06 must not feed these to the simulation |
| x87 registers have a wider exponent, and the two builds keep different values in them (LTO, calling convention) | only `double` results near overflow or below 1e-307 |
| Text from `printf("%f")` | another library's rounding and spelling of infinity |

## Patches

`port/patches/<path in Petari>.patch`, one file per upstream file, so two agents rarely collide.

```bash
tools/petari.py sync      # clone at the pin into third_party/petari, apply patches
tools/petari.py export    # write changed files back as patches
tools/petari.py check     # CI: patches apply cleanly and round-trip
```

- On Windows, `py tools/petari.py ...`. The bare clone is shared in `GXB_CACHE`; only the first `sync` downloads.
- `third_party/petari` is compared with the pin, so committed and uncommitted edits both export. New files that Petari's `.gitignore` matches are skipped with a warning.
- `sync` refuses to throw away unexported edits, and `export` refuses to overwrite patches that changed since the last `sync` (after a merge, `sync` first). `--force` overrides either.
- Patches are `git diff` output without `index` lines (binary ones keep them), the same bytes on any computer. Don't write them by hand: `check` requires exactly what `export` writes.
- Tests: `python3 tests/tools/test_petari.py`.

## Workflows

| file | runs on | does |
|---|---|---|
| `ci.yml` | pushes to `dev` and `main` not marked `[skip ci]`; also Mac and Windows when build files changed since the last green run | two Linux jobs side by side: `linux` has checks, host build, debug and ThinLTO XBE, and the game's start; `tests` has the parts on models of the chips. Then prep tool tests. Uploads XBE and map for 14 days |
| `release.yml` | tag `v*` | `tools/package.py`, then a draft release that a person publishes: [release.md](release.md) |
| `pages.yml` | a release is published | puts the prep page of that release on GitHub Pages: [release.md](release.md#the-website) |

`ubuntu-24.04`, no Visual Studio, toolchain in `actions/cache` keyed by the pin file. Model the release and
packaging steps on Prime-X's `build.yml`. Pages from a private repo needs a paid GitHub plan; until the
repo is public, `pages.yml` does nothing.

## Checks

`python3 tools/checks/run.py` runs everything below. `source` or `binary` runs one group, a name runs one check, `--list` lists them.
Tests: `python3 -m unittest discover -s tools/checks/tests`. A ledger over 64.0 MB (M09) and patches that don't round-trip
(`tools/petari.py check`) also fail the build, but are separate tools.

| check | looks at | fails on |
|---|---|---|
| `data` | files staged or committed in git | game, disc and console formats by content or extension; any binary outside `assets/`; art over 1 MB, text over 512 KB; long encoded runs |
| `keys` | same | 16 bytes of hex near words about a key, private keys. No known key is stored here, not even its hash |
| `petari` | same | Petari's paths, whole files, or 6 lines in a row, outside `port/patches/`. Needs the clone `petari.py` makes |
| `timing` | C, C++, assembly, CMake, added lines of patches | `rdtsc`, `QueryPerformance*`, 733 MHz constants |
| `pins` | workflows, `pins.json` | `latest` or branch URLs, actions not pinned to a commit, `setup.py` without `--mirror-only`, missing hashes |
| `files` | names and modes | shell scripts, makefiles, CRLF, symlinks, names Windows can't hold or that differ by case, paths over 120 |
| `linkflags` | build files | flags that let missing functions through |
| `cpu` | the EXE, with the pinned `llvm-objdump` | any instruction a Pentium III lacks, ours or a library's |
| `forever` | the EXE | a loop that nothing can end: it reads no memory, calls nothing and counts nothing |
| `clock` | EXE and map | cycle counters; RXDK's `QueryPerformanceCounter` or `Frequency` linked |
| `unwind` | EXE, XBE, map | `.eh_frame` |
| `size` | XBE | over 7,864,320 bytes (7.5 MB) in memory: the header and all preloaded sections, in whole pages |
| `limit64` | XBE | missing 64 MB flag, or code that differs from the EXE next to it |
| `header` | XBE | a path, a signature or a picture that isn't ours in [its header](#the-xbes-header), or another layout |
| `stubs` | map, EXE | a stub not in `tools/checks/stubs.txt`; a call to a missing function |
| `imports` | map, EXE | an import pointer that the linker made to our own code (`--wrap` with `__imp_`), and a function that goes through the one to itself |

- **Exceptions** go in `tools/checks/allow.txt`, one per line with a reason. `until=<path>` ends one by itself when that file appears.
  Game data can't be allowed.
- **Not run is not passed.** A check with nothing to look at says `NOT RUN`, and fails in CI or when asked for by name.
- **Ours or theirs** comes from the map: an object that isn't in the pinned SDK or compiler libraries counts as ours. The build must
  keep the EXE and `default.map` next to `default.xbe`.
- **Data between code** isn't decoded: library sections marked as data, and the jump tables clang puts behind inline functions.
- `tzcnt` is allowed: clang writes `bsf` as `rep bsf`, which a Pentium III runs as `bsf`.
- `run.py --libraries` searches all of RXDK's libraries, linked or not. Release versions: no instruction is too new; `rdtsc` is in
  `libxapi` (`QueryPerformanceCounter`), `libd3d8` (two places, only for swap callback times), `libgl`, `libxnet` and `libxneto`.
  Clang's own `libclang_rt.builtins` has `xgetbv` in its CPU detection, which we don't link.

**Marking a stub.** `tools/stubs.py` does it. Each stub calls a small function in a section named after it, so the map shows exactly the stubs
that were linked: `.text$gxbstub$DVDOpen`. It has to be `inline`, because the linker never drops other functions in a section we name.

`stubs.txt` has one name per line, the part after `gxbstub$`; `#` starts a comment. C++ functions have their mangled name.
