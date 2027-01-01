# Prep tool

Turns the player's own dump into a pack the Xbox can load. Works on Mac and Windows, and takes no setup.

## What the player does

1. Open the page (web link, or double-click `Galaxy-Box Prep.html` from the release zip).
2. Drop in the dump.
3. Press the button and say where to save. (An **Xbox ISO** instead of the folder is one click more.)
4. Wait for the progress bar. Copy the folder `Galaxy-Box` to the Xbox.

One screen, large text, plain errors that say what to do next. It says clearly that nothing is uploaded.

The page carries Galaxy-Box itself (`build.py --own`, called by `tools/package.py`): `default.xbe`, the loading screen's song, the icon, the licenses and
the notices. So the folder it makes is complete, and players download this one file and nothing else. It is about 27 MB for that. "I did this before" on the
first screen gives the new version alone, as a small ZIP file. For the website (`--site`, [release.md](release.md#the-website)) those files lie beside the
page instead, and are loaded after the check. A page built without `--own` says so, makes only the pack, and is for developers.

Below the steps, under "Want a level select?", is a box "Debug mode". It adds a file `debugmode.txt` to the folder, the ZIP file, the update or the ISO, and the game
starts with its [list of stages](testing.md#the-list-of-stages) on. The options' own file can't do that: it lies on `E:`, where nobody copies anything.

## Why a web page

An unsigned Mac app gets blocked by Gatekeeper, and an unsigned Windows app gets a SmartScreen warning.
Getting past those means telling people to weaken their security, which we won't do. A web page needs no
install, no signing and no exceptions, and one build covers both systems.

Checked with Chromium on Linux, page opened as a local `file://`:

| needed | result |
|---|---|
| Counts as a secure page | yes |
| Save and folder pickers available (big files without filling memory) | present; see "Saving" below |
| SHA-1 | about 780 MB/s |
| AES decryption | about 760 MB/s |
| Web Workers from inline code | yes |
| Shared memory between workers | no, so each worker gets its own copy and passes buffers |
| Browser private storage (OPFS) | Chromium: no on `file://`. Firefox 155 and WebKit 26.6 (Playwright's builds, on a Mac): yes, but not in WebKit's private windows |
| Reading a file in a worker | Chromium and Firefox: yes. WebKit: no worker of a `file://` page can read any file or blob; it can read OPFS |
| Reading a dropped folder | only through `getAsFileSystemHandle`; the older `webkitGetAsEntry` fails on `file://` |

Rules that follow: one HTML file with the WASM and scripts inside it, no network requests at all
(enforced with a Content-Security-Policy), no shared-memory threads. Chrome and Edge are the recommended
browsers: they write straight into the player's folder. Safari and Firefox can't open a folder for a page, so the player saves
each file at the end. The owner tests a downloaded copy on a real Mac and a real PC with security settings at their defaults.

## The page

`python3 prep/web/build.py` makes `build-prep/Galaxy-Box Prep.html`, 2.0 MB without Galaxy-Box in it. The same sources, `Cargo.lock` and Rust version give the same bytes,
wherever the repo is; `tests/web/run.py` builds it in two folders and compares. Mac, Linux and Windows haven't been compared with each other. Nothing in it comes from npm, and the interface to the
WebAssembly is written by hand (`src/abi.rs`, `src/worker/core.js`).

- **Workers**: one reader, and up to four converters. The reader opens the dump, checks it, sends files out and puts the results into the pack in the planned order,
  so the pack doesn't depend on which converter is first. It is the pack that `gxprep pack` makes of the same dump, or of a folder with the disc's files and
  `main.dol`, byte for byte. The tests compare without `main.dol`, because its converter takes only the real one.
- **Memory**: the dump is read in 1 MiB slices. While building, at most 64 MiB is on its way, or one file if that is bigger, plus 16 MiB waiting to be saved.
  A converter that grew past 96 MiB starts afresh. Used buffers are given back at once (`src/discard.js`): the browser itself waits too long.
  For the wave files the reader unpacks the sound archive once: at most its size on the disc and three times its unpacked size, which the reader's memory keeps as free space.
  The converters get 24 bytes for each wave of the disc with every wave file.
- **Measured** with `python3 tests/web/run.py --big 3300` and `--big 410` on a Mac (Playwright's Chromium 1243, Firefox 155, WebKit 26.6): the most memory of all of
  the browser's processes together, as Activity Monitor counts it, read about once a second, so a shorter peak can be missed. Every pack had gxprep's root hash,
  and every file saved from Firefox and WebKit was compared with gxprep's.

  | made-up disc | browser | empty page | check | build | save |
  |---|---|---|---|---|---|
  | ISO, 3.3 GB, to a pack (2,030 and 948 MB) | Chromium | 102 MB | 154 MB, 65 s | 225 MB, 65 s | - |
  | | Firefox | 476 MB | 515 MB, 79 s | 789 MB, 145 s | 789 MB, 8 s |
  | | WebKit | 165 MB | 217 MB, 67 s | 627 MB, 60 s | 627 MB, 3 s |
  | ISO, 3.3 GB, to an Xbox ISO | Chromium | 103 MB | 155 MB, 62 s | 464 MB, 64 s | - |
  | | Firefox | 472 MB | 513 MB, 82 s | 813 MB, 123 s | 813 MB, 11 s |
  | | WebKit | 177 MB | 247 MB, 57 s | 669 MB, 59 s | 190 MB, 4 s |
  | RVZ, 365 MB, to a pack | Chromium | 103 MB | 144 MB | 449 MB | - |
  | | Firefox | 471 MB | 517 MB | 814 MB | 814 MB |
  | | WebKit | 177 MB | 266 MB | 671 MB | 194 MB |

  An RVZ of a full disc wasn't measured. The time of a real disc depends on its files: these hold mostly movies, which are quick.
- **Measured with the owner's disc** (RVZ, 3.6 GB, December 2026, a Mac with ten cores): the released Chrome 82 seconds from the drop to the finished folder,
  WebKit 82 seconds to the saved ZIP file. Both packs had gxprep's root hash, and it is the pack that runs on the owner's console.
- **Saving** is behind `openSave()` in `src/save/save.js`. Every part holds 1,936 MiB of data, whatever the browser, so the pack is `GALAXY.GXP` and, over 2 GB,
  `GALAXY.001`. Nothing has to be put together: the console reads the parts as they are.
  - *Chrome and Edge* (`folder.js`): into a new folder `Galaxy-Box` in the one that the player picks, or `Galaxy-Box 2` if there is one with something in it, so
    nothing is ever refused or written over. The window opens in Videos (Movies on a Mac): [these browsers let no page into Desktop, Documents or Downloads
    themselves](https://github.com/chromium/chromium/blob/main/chrome/browser/file_system_access/chrome_file_system_access_permission_context.cc), and everybody
    would press the button there. The browser writes to a file of its own and puts it in place when it is closed. `GALAXY.GXP` is closed last, so it has something in
    it only if everything is whole. An ISO is one file, so there the browser asks with its window for saving a file.
  - *Safari and Firefox* (`kept.js`, `zip.js`, `place.js`): into the page's own place on the disk (OPFS) as one ZIP file with that folder in it, nothing compressed,
    then a button to save it. That is a copy from disk to disk, so it needs room for the pack twice, and once more to unpack. The checksums that a ZIP file needs are worked
    out while it is written; the header of a pack's part comes last, so its share is put in by arithmetic (`crcTogether()`).
    A worker writes with `createSyncAccessHandle()`. `createWritable()` won't do: WebKit writes a second file for it and never
    deletes that one, which left 12 GB on the Mac after two measurements. The place is cleared at the start, after "Start again", after a failure, and at the next visit if the browser was
    killed. A lock keeps a second tab out. Without such a place (a private window in Safari) the page says to use a normal window, or Chrome or Edge.
  - *Safari's workers can't read files*, so there the page copies the dump into that place first, and removes the copy before the player saves. The page tries
    whether a worker can read; it doesn't go by the browser's name.
  - A part's header, and an image's directory, are written at the very end. Until then there are zeros, which nothing takes for a pack or a disc.
- **Messages** from the core are shown whole and unchanged. For a dump that needs a key, the page shows the steps to an RVZ with
  Dolphin, with drawings of what to click, and waits for the new file. Players with their own console's key find a field and a button for it under that. It is
  used once and not kept.
- **Staying awake**: while it works, the page asks the browser to keep the screen on, where the browser can do that.
- **Tests**: `tests/web/test_page.mjs` opens the built page from `file://` and fails on any request or console message: everything in Chromium, and making,
  saving, cancelling and clearing up in Firefox and WebKit too. Those say NOT RUN if they aren't installed. A test can't click the browser's folder window, nor let
  Chromium write into a player's folder, so there the page gets a folder of Chromium's own, which it writes the same way. One test kills Chromium when
  everything but `GALAXY.GXP` is in place. The only
  difference from the page players get is one line that holds the SHA-1 of the made-up disc's program; players' pages have `null` there.
- **Xbox ISO**: one `Galaxy-Box.iso` with the program, the song and the pack. See "Xbox ISO" below.

Not tried yet: the released Edge, Safari and Firefox, Windows, and the browser's own windows and questions, which no test can click.

## Input

| input | key needed | note |
|---|---|---|
| `.rvz` (Dolphin) | no | **Recommended.** Partition data inside is already decrypted |
| `.wia` | no | RVZ's older relative, read by the same code |
| Folder from Dolphin's "Extract Entire Disc" | no | Checked per file. A folder around it, or only its `DATA` part, works too |
| `.iso`, `.wbfs` | yes | Encrypted. The player gives the key of their own console as well: pasted, or a file with 32 hex digits, 16 bytes, or BootMii's `keys.bin` |

The tool has no keys, fetches none and doesn't say where to find any: that stays so. It never stores or prints the one it is given. For an ISO without a key it says too: "Open it in
Dolphin, right-click it, choose Convert File, pick RVZ, and drop that in instead."

The format is told from the contents, not the name. GCZ, CISO, WAD, TGC, NKit, GameCube discs and archives are recognized and named in the message.
WBFS and ISO files split into parts are not joined; the "cut short" message says what to do.

The readers are in `prep/core/src/disc/` and never open files: the caller gives them something that reads at an offset (`ReadAt`, or `Folder`).

- **RVZ and WIA**: every compression method (none, purge, bzip2, LZMA, LZMA2, Zstandard), chunks up to 64 MiB, and junk data stored as seeds.
  Written from Dolphin's [description of the format](https://github.com/dolphin-emu/dolphin/blob/master/docs/WiaAndRvz.md), not from its code.
- **The disc's own hashes are checked for every byte read**, in every format but folders. RVZ leaves them out, so they are worked out again up to
  the table that is kept. A damaged dump is noticed even without a manifest, and the message names the file.
- **Memory**: 1 MiB of read buffer, one 2 MiB group, one chunk, and the tables (at most 6 MiB for the groups). Measured with `gxprep` on a
  made-up 410 MB disc: 3.5 MB peak for ISO, 8.3 MB for RVZ, 49 MB for WIA with 40 MiB chunks.

## Validation

In order, stopping at the first failure with the reason and what to do next:

1. Disc ID is `RMGE01`. Another region or game is named in the message. This needs no key, so a wrong disc is named before a key is asked for.
   The disc's revision has to be the manifest's, which is 0.
2. `main.dol` SHA-1 is `9a71008ae1ee9010e267fa67d1f0b0d4f0e895dd` (from Petari's config).
3. Every file's path, size and SHA-1 matches `prep/manifest/rmge01.json`.
4. For a full `.iso`, the whole-image SHA-1 is also checked. Two public databases list
   `a36105c9fbfff6041dc5babf4318c6a216ad470a` (MD5 `f99a97f9ae4dccd1db45e9aaab9cebd8`). **Confirmed in December 2026: the image of the owner's own
   disc has this SHA-1.** A difference is still a note and not a failure, because an image can have unused parts erased. The files count.

A scrubbed image (unused parts erased) passes with a note if everything the game needs is there, and fails if not.

It is one pass: the whole image is hashed while its files are read, and `Report` has the hash of every file, so nothing needs reading twice for
the manifest. `gxprep check <dump>` runs all of it on the command line.

The manifest is from the owner's disc, made with `gxprep manifest <dump> <out.json>` from a dump that passed step 2 and the disc's own hashes:
2,371 files, 3,385,058,837 bytes. [prep/manifest/README.md](../prep/manifest/README.md) has the steps. It holds paths, sizes and hashes only.

## Pack format: `GALAXY.GXP`

Version 4. `prep/core/src/pack/format.rs` is the same thing as code, with size checks; change both together and raise the version.
Everything is little-endian and naturally aligned, so the console can use the structs in place. All reserved bytes and padding are zero.

### Files and parts

A pack is one stream of **data** cut into **parts**: `GALAXY.GXP` is part 0, then `GALAXY.001`, `GALAXY.002`, up to `.999`.

| in each part | size |
|---|---|
| Part header | 4,096 bytes |
| Data | `part_data_sectors` × 2,048 bytes; in the last part, whatever is left |
| Last part only: table of contents, zeros to a 2 KiB boundary | `toc_size` |
| Last part only: names, zeros to a 2 KiB boundary | `names_size` |

- Offsets in the table count 2 KiB **sectors** from the start of the data, as if it were never cut.
- **Chunks** are 1 MiB slices of that same stream: chunk *n* starts at data byte *n* × 1,048,576. The last may be short; its hash
  covers only the bytes there are.
- **Parts hold a whole number of chunks**, so a chunk is never cut by a part. A file can be: it continues at offset 4,096 of the next part.
  Reading up to the next chunk boundary at a time always stays inside one part.
- A full part holds 1,936 MiB of data by default. With the header and the largest allowed table and names, that stays under 1.9 GiB.
- The table comes last, so the writer can stream without knowing sizes in advance. A pack that ends exactly on a part boundary gets no extra part.

```
part_count = max(1, ceil(data_sectors / part_data_sectors))
data byte x      -> part x / (part_data_sectors * 2048), at 4096 + x % (part_data_sectors * 2048)
toc offset       =  4096 + (data_sectors - (part_count - 1) * part_data_sectors) * 2048     (in the last part)
names offset     =  toc offset + round_up(toc_size, 2048)
size of a part   =  4096 + part_data_sectors * 2048
size of the last =  names offset + round_up(names_size, 2048)
```

`x` needs 64 bits. Part sizes fit in 31.

### Part header, 4,096 bytes

The same in every part except `part_index` and `header_sha1`, so a part from another pack is noticed at once.

| at | type | field | |
|---|---|---|---|
| 0x000 | u8[8] | `magic` | `GXBPACK` and a zero |
| 0x008 | u32 | `format_version` | 4 |
| 0x00C | u32 | `part_index` | from 0 |
| 0x010 | u32 | `part_count` | 1 to 1,000 |
| 0x014 | u32 | `part_data_sectors` | multiple of 512, up to 991,232 |
| 0x018 | u32 | `data_sectors` | whole pack |
| 0x01C | u32 | `toc_size` | bytes, up to 4 MiB |
| 0x020 | u32 | `names_size` | bytes, up to 4 MiB |
| 0x024 | u8[20] | `root_sha1` | SHA-1 of the table of contents |
| 0x038 | u8[16] | `tool_version` | ASCII, zero padded. For messages |
| 0x048 | u8[8] | `disc_id` | `RMGE01`, zero padded |
| 0x050 | u8[3996] | `reserved` | |
| 0xFEC | u8[20] | `header_sha1` | SHA-1 of the 0xFEC bytes above |

Check in this order: magic, `header_sha1`, version, then the rest. Those three keep their place in every future version, so a damaged header
is never reported as a pack from another release. Headers are written last: an interrupted pack starts with zeros.

### Table of contents

Four arrays, one after another. `toc_size` = 64 + 24 × files + 16 × scenes + 20 × chunks, exactly.

Head, 64 bytes:

| at | type | field | |
|---|---|---|---|
| 0x00 | u32 | `format_version` | 4 |
| 0x04 | u32 | `file_count` | |
| 0x08 | u32 | `scene_count` | |
| 0x0C | u32 | `chunk_count` | ceil(`data_sectors` / 512) |
| 0x10 | u32 | `data_sectors` | equals the header's |
| 0x14 | u32 | `names_size` | equals the header's |
| 0x18 | u8[8] | `disc_id` | equals the header's |
| 0x20 | u8[20] | `names_sha1` | |
| 0x34 | u32 | `in_archive_count` | files with flag bit 1 |
| 0x38 | u8[8] | `reserved` | |

File, 24 bytes, sorted by `path_hash` ascending, no two equal:

| at | type | field | |
|---|---|---|---|
| 0x00 | u64 | `path_hash` | see below |
| 0x08 | u32 | `first_sector` | |
| 0x0C | u32 | `stored_size` | bytes in the pack, without padding |
| 0x10 | u32 | `loaded_size` | bytes in memory; equals `stored_size` when not compressed |
| 0x14 | u16 | `kind` | `Kind` in `format.rs`; never 0 |
| 0x16 | u8 | `flags` | bit 0: the GPU reads it, load into the contiguous block. Bit 1: it is inside an archive, see [Memory](#memory). Others are 0 |
| 0x17 | u8 | `compression` | 0 = none. 1 is reserved for LZ4 (M06); today's readers refuse it |

Scene, 16 bytes, sorted by `scene` ascending: u32 `scene`, `first_sector`, `sector_count`, `file_count`. A scene's files are next to each
other, in load order, so one scene is one sequential read. Scene 0 is for files not tied to one scene.

Then one 20-byte SHA-1 per chunk, in order.

Files fill the data with no gaps or overlaps, and so do scenes. Every file starts on a sector. An empty file takes no space and has the
`first_sector` of whatever follows.

### Paths and names

- A path is printable ASCII, up to 255 bytes, `/` between names, no leading `/`, no backslash, no empty, `.` or `..` names. It's stored in
  lowercase.
- `path_hash` is 64-bit FNV-1a over the lowercase path: start at `0xcbf29ce484222325`; for each byte, XOR it in, then multiply by
  `0x100000001b3`, modulo 2^64. The writer fails if two paths share a hash, or its upper 48 bits, which is what the console keeps.
- Names are the paths in the same order as the file entries, each ending in a zero byte. Only the PC tools and test builds need them. The console
  never has to load them.

### Root hash

The root is the SHA-1 of the table of contents. The table holds every chunk hash and the names hash, so the root covers all contents. The same dump
and tool version must always give the same root, so the XBE carries the list of roots it accepts. All encoders must be deterministic:
integer math, fixed ordering, no timestamps, no host paths. The root does **not** depend on the part size or the tool version text, so a pack
saved as several smaller downloads is accepted too.

### Memory

- **Console**: the table on disk is 24 bytes a file, 16 a scene and 20 per MiB of data. The reader (S05) hashes it in pieces of 128 KB and
  keeps 16 bytes for each file that has no flag bit 1: files inside archives have their sectors and sizes in the archive's list. The writer sets
  that bit for every path below one that was added as an `archive`, and counts them in the head, so the console knows the size of its table before it reads
  the entries. Measured in `tests/pack`, with 20,000 files of which 17,000 are in archives (a guess at the real disc): 480,880 bytes on disk,
  48,000 in memory. Scenes and chunk hashes aren't kept; a full check reads the hashes again.
- **Reader**: 139,264 bytes of buffers and one handle a part besides the table, all from the ledger line `files`. A full check takes 270,336 more
  while it runs.
- **Writer**: 64 KiB of buffer, plus 20 bytes per MiB of data and one entry and path per file. At the end it builds the table and names, 8 MiB at
  most. It never holds file data; the caller holds one converted file at a time, or one archive's (128 MiB at most, see below).

### Reading it on the console

`include/gxb/pack.h` is the interface, `include/gxb/pack_core.h` the reader for console, host build and tests, `src/port/boot_check.cpp` the check at start and its
error texts. Tests: `python3 tests/pack/run.py`.

- The parts lie beside `default.xbe`, which is `D:` on the hard drive and on a disc.
- One thread reads, at most 128 KB at a time, past the file cache. Between two reads it takes the most urgent request: streams, then loads, then
  background. So a stream waits for one read at most.
- Whole sectors go straight into memory on a 32-byte boundary. The rest, and small files, are copied from a 128 KB buffer that reads ahead, so an archive's files
  read one after another cost few disk reads. It reads on to the end of the archive or file and not past it, unless that is 16 KB or smaller: what lies behind is seldom wanted next.
- `gxb_pack_soon()` names the place that will be wanted next. When nobody wants anything, its first 128 KB at most come into that buffer. A load that is quicker cancels it.
- A failed read is tried four times, then named: the log and the crash report have the file's path, looked up in the names on the disk. It also takes away the
  mark that a full check passed, so the next start checks everything and says which part to copy again.
- Single reads aren't hashed: the format's hashes are per 1 MiB, so checking a small file would mean reading all of its MiB. `gxb_pack_check` does that for one file
  or for all.

**The CPU's cache.** The drive writes to memory by itself. What the Xbox kernel does about the cache for such reads isn't documented anywhere we may cite, but the
hardware is known to need nothing. The IDE controller is PCI device `10de:01bc` ([xboxdevwiki](https://xboxdevwiki.net/PCI)), which Linux drives with
[`amd74xx.c`](https://github.com/torvalds/linux/blob/v2.6.12/drivers/ide/pci/amd74xx.c); for x86, Linux's
[`dma-mapping.h`](https://github.com/torvalds/linux/blob/v2.6.12/include/asm-i386/dma-mapping.h) at most empties the write buffers before a transfer and
never touches the caches, so it counts on them noticing. The PC has another chipset around that controller, so this is strong evidence and no proof for the Xbox. The reader
is safe either way:

| memory | what the reader does |
|---|---|
| any | `sfence` before each read, so nothing of ours is still on its way to memory |
| cached | At opening it reads the first header over memory whose old contents are still in the cache. If the CPU sees the new ones, nothing more is needed. If not, `wbinvd` before and after every read from then on. `boot.log` says which |
| write-combined | is never in the cache, so `sfence` is enough. The rule in `gxb/mem.h` counts: never write the same memory through its cached address as well |

What the drive writes is in memory, where the GPU sees it. What the reader copies from its buffer into memory that the GPU can see is reported with `gxb_mem_cpu_wrote()`, so callers needn't.

**Alignment.** RXDK's own code says that such reads need a buffer aligned like a sector (RXDK-Libs `1c4b97e1`, `libs/libxact/engine/engine.cpp`), 512 bytes on the hard drive and 2,048
on a disc. The game's heaps give 32. If the kernel refuses such memory, the reader notices it at the first read, copies into anything less aligned from then on, and logs that.

### What the game sees

`src/sdk/dvd/` (card S06). `archive.h` knows the format and nothing about the console, `load.cpp` loads, `dvd.cpp` is the Wii's `DVD*`.
Tests: `python3 tests/dvd/test_dvd.py`, which needs a program built with `GXB_START_GAME=1`.

- **Entry numbers** are places in a small table that is filled as the game asks. A path keeps its number until the program ends.
- **Reads**: the game's thread sleeps in `OSSleepThread` until the pack's thread wakes it. Requests with a better priority go first. The pack
  handles failed reads, so the game never sees a disc error.
- **Folders**: the game lists only `/StageData`. The names are read from the pack once, at the first `DVDOpenDir`. They are lowercase, unlike the disc's.
- **Loads**: `gxbLoadArchive` and `gxbLoadFile` read each file straight to where it stays, at most 1 MiB at a time. There is no second copy and nothing
  to unpack, so `JKRDecomp` and the unpacking half of `FileRipper` have no work. Every way to mount an archive ends in `JKRMemArchive`.
- **Sequences stay packed** in memory, as on the Wii. `JKRArchive::readResource`, with which JAudio2 copies the one that is going to play into its own block, unpacks it on the way:
  `gxbUnpackFile`, on JAudio2's DVD thread. Damaged data gives 0 bytes, and then nothing plays.
- **Addresses for the GPU** (`rt_gpu_address`, `rt_gpu_base`, `rt_cmd_base`) are filled once, at the end of the load, in textures, layouts, fonts,
  particles and models. Only the loader writes them. `TPLBind` turns a texture file's offsets into pointers and leaves the addresses alone.
- **A scene that ends** while its files are loading: `FileLoader` gives those loads up, waits until the disk is done with their memory, and only then
  lets the heap go.
- **Damage** in a list stops the program with the archive's name. No number in a list is used before it was checked.
- **Order**: files load as they were asked for, but one that a thread waits for goes before the rest (`gxbNextRequest`, in `scene_files.cpp`).
- `boot.log` has a line for each load: `[load] name: bytes, files, disk reads, ms`. The time is all of the load, with memory, checks and addresses, and with what streams read meanwhile. Nothing is unpacked in it.
- After a stage's loads there is one for the disk: `[disk] name: KB in reads and ms, KB/s, ms a read, the longest`. See [performance.md](performance.md#the-hard-disk).

### Later

- **Compression**: LZ4 blocks where it saves over 15%, with the decompressed form usable in place. Test the speed
  on a console before turning it on for a file type (M06).
- **Grouping** by scene keeps seeks down. A stock 5400 rpm drive or a DVD is the case that matters. The scene list comes from the census (P09);
  until then `gxprep pack --scenes` takes one as text.

### Command line

`gxprep pack [--key <file>] <dump> <out folder>`, `list`, `verify` and `root`; `gxprep help` has the options. `verify` names each damaged
chunk and the files in it.

`pack` takes the dumps that `check` takes, makes the same checks first, and then the page's pack to the byte: what goes in, in which order,
and what is left out is `prep/core/src/plan.rs`, for both. Files are read from the dump one at a time, and nothing is unpacked to the drive.
Memory is about twice the biggest file: 212 MB for a made-up disc of 410 MB with a movie of 90 MB in it.
It refuses an out folder that has a pack in it. With `--replace` the old pack goes once the new one is complete, so until then both need room.

It also takes a plain folder with the disc's files and `main.dol`, which it can't check. `pack --raw` stores such a folder unconverted, for test
packs: without it, a file that no converter claims is an error.

## Xbox ISO

One more way to save the result (`prep/core/src/xiso/`): an XDVDFS ("xiso") image holding `default.xbe` and the pack. Command line, for
developers: `gxprep xiso <folder> <out.iso>`; the folder must hold `default.xbe`.

- Planned from names and sizes (`Layout`), then written front to back in one pass (`XisoWriter`). The caller pushes each file's data in pieces
  and can drain the output after every call, so a browser can write more than 4 GB. Memory holds the names and directory tables, never file data.
- Volume descriptor at sector 32, directory tables (balanced search trees, names compared in capitals), files on sector boundaries, size padded
  to 64 KiB. Fixed timestamp 0 from the command line: the same folder gives the same image.
- The page doesn't know the sizes of the parts before the end. `PackImage` takes the pack while it is written and puts Galaxy-Box's own files first and the parts behind them
  in their order: all parts but the last are full, so each one's place is known. The directory comes last. The console hasn't started such an image yet.
- Names: up to 42 letters, digits, spaces or ``!#$%&'()-.@[]^_`{}~``. Paths up to 255. A file must be under 4 GB. Anything else is an error that
  names the file.

## Conversion

| Wii data | becomes |
|---|---|
| Archives (RARC), Yaz0, Yay0 | unpacked: one [file list](#archives) and the files after it. A sequence that is Yaz0 inside an archive stays so |
| Models (BMD, BDL) | little-endian J3D header data; shapes as NV2A vertex and index buffers |
| Animation (BCK, BTK, BRK, BTP, BVA, BPK, others) | little-endian, same layout |
| Textures (exact format: [texture-format.md](texture-format.md)) | |
| CMPR textures | DXT1, no quality loss |
| RGB5A3, RGBA8, palette textures | DXT1 or DXT5 by content; an exception list stays 16- or 32-bit |
| I4, I8, IA4, IA8 | 8- or 16-bit luminance formats, or DXT where the error is small |
| Odd-sized textures | resized to powers of two unless drawn 1:1 |
| Tables (BCSV), collision (KCL), particles (JPC), text (BMG), layouts (BRLYT, BRLAN), fonts (BRFNT), cameras | little-endian, same layout |
| Sound (exact formats: [audio-format.md](audio-format.md)) | |
| Sound archive, banks, wave tables, small sound tables | little-endian, same layout |
| Samples (AW) | Xbox ADPCM, with loops moved to whole blocks |
| Sequences | copied unchanged, big-endian: the game reads them a byte at a time and jumps around in them |
| Streamed music (AST) | Xbox ADPCM, one read of whole sectors for each block |
| Movies (THP) | kept as is; the console decodes them |
| Data from `main.dol` (three tables, built-in font) | extracted to files |

Every file on the disc must match a converter or a named "copy as is" rule. An unknown type is an error, never
a silent copy, because an unswapped file shows up later as a mystery crash. Converters are written from
Petari's struct definitions.

To add a converter: one `mod` line and one line in `CONVERTERS`, both under your card's marker in `prep/core/src/conv/mod.rs`. A type that
needs no change gets a `CopyAsIs` line there, with the reason. Two converters claiming one file is an error too. The exception: a signature
(`RARC`, `Yaz0`, `Yay0`) wins over a name, so a compressed `x.bcsv` is unpacked first. Errors give the whole path, archives included:
`stagedata/s.arc/arc/in.arc/x.unk`.

**A file that needs another one.** A converter may name one other file of the disc that it has to read (`Converter::needs`), and a function that takes out the little it wants of it.
Whoever converts asks `Companions::of` for each path and passes the result along with the file (`Input::with`). The other file is read and unpacked once for a whole disc.
Only wave files use this: which wave is where stands in `AudioRes/SMR.szs`. If that is missing or damaged, the message names both files. Such a converter has to know its files by
name alone. The tools keep nothing between runs, so there is no old result that a changed file could leave behind.

### Skipped files

Some files serve only Wii features that the port removes (card D09): the HOME menu, Mii faces, the letter to the Wii message board and the Wii Menu banner. They are listed, each with its reason, in
`prep/core/src/conv/skip.rs`. Whoever goes over a disc asks `conv::skip::find` before converting, and counts and names what it skips:
`gxprep pack` and `census`, the page on its last screen, and `gxfixture`. `conv::convert` refuses a listed file. `pack --raw` stores everything. Nothing else on the disc is left out:
a file that isn't on the list and has no converter is an error. The update partition is never read.

**Inside archives** lie files that Nintendo's own tools left there and no code of the game asks for. The second list in `skip.rs`, `UNUSED`, has a rule for each, by place and name,
with the reason. `skip::Unused` claims them like a converter and gives an output of the kind `LEFT_OUT`. The archive takes the file off its list as if it had never been there (IDs stay,
`wii_count` goes down), and passes the output on. Whoever converts must not store it: `gxprep pack`, `census` and `gxfixture` name it, the page drops it, and the pack writer refuses it.

| in `ObjectData/` | what it is |
|---|---|
| `*.arc/CollisionVersion`, `*.arc/GroupInfo` | versions and lists of the tools that made the collision. The game reads `.kcl` and `.pa` |
| `DemoSheet.arc/*ProgressInfo.txt`, `*Version.txt`, `*LockFile.txt`, `LightData.arc/LightVersionFile.txt` | notes of the people who worked on it. The game reads the `.bcsv` files |
| one file each of `.dvw`, `.dck`, `.dtp`, `.xnim`, `.prj`, `.bgrv`, `jmap.ini`, `#SandstormParam.csv#`, and two of `.dvmat` | sources, projects and backups of tools. No code has these names |

A file may only get a rule if the code can't come to it: no name leads there, and nothing goes over its folder and reads what it finds. `StageDataHolder` does that with `jmp`, and
`StageFileLoader` with `arc`, so nothing may ever be left out there.

### Archives

`a.arc` becomes the file `a.arc`, which is the list (type `archive`), and right after it `a.arc/<folders>/<name>` for each file, in the
archive's own order. An archive is one sequential read, list first. Because the list holds sizes after conversion, the tool holds one
archive's output until all of it is converted; over 128 MiB is an error.

A converter may turn one file into several: the main one keeps the path, others are **parts** at `<path>/<part name>`, such as textures for
the GPU block. An archive in an archive is a list and its files in the place of that entry.

Paths leave out the root folder's name, as the game's do. In names, `%`, `/`, `\` and anything but printable ASCII become `%` and two hex
digits; the second byte of a Shift-JIS character always does. Only pack paths are escaped, never the names and hashes in the list.

**The list**, little-endian, every field on its own alignment. Header, 32 bytes:

| at | type | field | |
|---|---|---|---|
| 0x00 | u8[4] | `magic` | `GXAR` |
| 0x04 | u16 | `version` | 2 |
| 0x06 | u16 | `folder_count` | at least 1 |
| 0x08 | u16 | `entry_count` | files and folders |
| 0x0A | u16 | `part_count` | |
| 0x0C | u32 | `names_size` | bytes, after the parts |
| 0x10 | u32 | `sectors` | of everything after the list, inner archives included |
| 0x14 | u32 | `root_name` | offset in the names. The game uses it as the archive's name |
| 0x18 | u32 | `cpu_size` | memory for all files that the GPU doesn't read, each rounded up to 32 bytes; inner lists and their files included |
| 0x1C | u32 | `gpu_size` | the same for GPU files, each rounded up to 128. A picture that is in the list twice counts once |

Then the folders, 12 bytes each; number 0 is the root:

| at | type | field | |
|---|---|---|---|
| 0x00 | u32 | `tag` | resource type: compares equal to the game's `'ABCD'` constant |
| 0x04 | u16 | `first_entry` | |
| 0x06 | u16 | `entry_count` | |
| 0x08 | u16 | `wii_count` | what `countFile` returned: the same plus `.` and `..`, which are not stored |
| 0x0A | u16 | `reserved` | 0 |

Then the entries and then the parts, 20 bytes each:

| at | type | field | |
|---|---|---|---|
| 0x00 | u32 | `name_hash` | 32-bit FNV-1a (`0x811c9dc5`, `0x01000193`) of the name's original bytes, A to Z in lowercase. For a part, of its part name |
| 0x04 | u32 | `name` | offset in the names |
| 0x08 | u32 | `size` | bytes after conversion. For a folder, its number |
| 0x0C | u32 | `data` | first sector, counted from the end of the list's last sector. **Once loaded, S06 puts the address here** |
| 0x10 | u16 | `id` | file ID; 0xFFFF for folders. For a part, the number of the entry it belongs to |
| 0x12 | u8 | `attr` | the disc's, without the two "compressed" bits (0x84). Only a file that stays Yaz0 has them, and `size` is its packed size: `Converter::stays_packed` |
| 0x13 | u8 | `flags` | 1: GPU block. 2: folder. 4: the data is another list |

Then the names, each once, ending in a zero byte. Within one archive no two different names share a hash; the tool fails if they would.

Last, if there are pictures that another archive may have too, the names are filled up to a multiple of 4, and there is a table of them. It
starts with 16 bytes: `count` (u32) and three words that are 0 and belong to the console. Then 24 bytes for each picture:

| at | type | field | |
|---|---|---|---|
| 0x00 | u32[2] | `id` | the first 63 bits of a SHA-1, and in the last bit whether the console rewrites the picture (`GXB_TEX_ONE_WAY`). 0: these bytes are never shared |
| 0x08 | u32 | `size` | a multiple of 128 |
| 0x0C | u32[2] | | 0. The address, and a link of the console's |
| 0x14 | u16 | `part` | the number of its `pixels` part. Never goes back |
| 0x16 | u16 | `same` | 0, or 1 + the number of the first row in this list with the same picture |

The rows of a part lie in it one after another and fill it, so their places aren't stored. The hash is over `nv_format`, width, height, number of
levels, as stored, and `GXB_TEX_ONE_WAY`, and then the bytes. It depends on nothing else, so each archive is converted by itself, and the page and the command line tool make the
same pack. A picture under 1 KB has no `id`, nor has one with records that disagree. Offsets that bend another picture (`GXB_TEX_OFFSETS`) are rewritten by the console. They have
an `id` only if that is always done in the same way (`GXB_TEX_ONE_WAY`), so that whoever comes first does it for all.
Neighbors without one are a single row. If a part's textures don't fill it, the table leaves the part out, and it is loaded as before.

**What S06 does with it**

1. Hash `a.arc`'s path, find it in the table of contents, and read from its `first_sector`. The list comes with the first read.
2. Allocate one block for list, `cpu_size` and `gpu_size` from the heap that the game chose. All its heaps are contiguous memory, which the GPU sees.
   Less the pictures that are in memory already, which are looked up before that ([shared.h](../src/sdk/dvd/shared.h)). Nothing else is allocated. An empty file counts as one byte, so that every file has its own address.
3. Read on through `sectors`, putting each file on the next free 32- or 128-byte boundary and its address in `data`. At an entry with flag 4 the data is
   a list: do the same with it, then go on. Sector padding never reaches memory.
4. The list's address is the archive. `mountFixed` takes it as it took the RARC, also for archives inside an archive, whose `getResource` gives
   their list. They live and die with the outer heap, as before.

| the game asks | answer |
|---|---|
| `getResource("/a/b")`, `findDirectory` | from folder 0, look the hash up among each folder's entries |
| `getResource('????', name)`, or type 0 | first entry in the whole list with that hash. Skip folders |
| `getResource(tag, name)` | the folder with that tag, then the hash |
| `getResource(id)` | the entry with that ID. Try entry number `id` first, as the game does |
| `getIdxResource`, finder's `mDirIndex` | entry number. Numbers differ from the disc's (no dots), but the game only gets them from the finder |
| `countFile` | `wii_count`. The game subtracts 2 |
| `getFirstFile`, `findNextFile` | the folder's entries, then stop. The game never needs the dots: it skips them or stops 2 before the end |
| `countResource` | entries that aren't folders |
| `getResSize`, `getExpandedResSize`, `findPtrResource` | the entry whose `data` is that address. Both sizes are `size`; for a packed file the expanded one is read from its Yaz0 header |
| `decompressFileFromArchive` | a plain copy: nothing that it is asked for is Yaz0 |

Names are only asked for by the code that lists folders: `ResourceHolder`, `LayoutHolder`, `StageDataHolder` and `StageFileLoader`. They are at the end
so that any other archive (messages, particles, fonts, scenarios, sound) can be loaded without them: allocate `names_size` less.

**Memory**: 32 + 12 per folder + 20 per entry or part + names. That is all: RARC used 64 + 16 per folder + 20 per entry, dots
included, + names. The files' own entries in the table of contents (24 bytes each) aren't needed on the console, because the list has their
sectors and sizes, and so it drops them at boot.

### Tables

Same layout, all numbers swapped, so `JMapInfo` works on them in place. Masks and shifts stay: the accessor loads the whole word first, and
a word shared by several columns is swapped once. Text in rows and the strings at the end stay as they are. Two things change: padding after the last
used string is dropped, and a short or byte column lying *inside* a bigger column's word gets the mirrored offset. Columns may sit on any byte;
x86 reads them, only slower.

Rows get narrower where they can. Columns that say the same in every row are stored once: each column has its place in the row by itself, so two can
have the same one. Bytes that belong to no column are gone. The order and the names of the columns stay. So nobody may write to a table in memory;
nothing in the game does, and `tools/owner/measure.py` names every table that was written to all the same.

An unknown column type, a column or string outside the file, a shift of 32 or more, or a partial overlap is an error. One difference is left: the `bool*` getter reads 32
bits whatever the column's type, so on a short or byte column the Wii tested neighboring bytes. The console must not copy that; test the
column's own width.

Tables have no signature. Converted as such: `.bcsv`, `.banmt`, `.tbl`, `.pa`, and under a `jmp` folder files without an extension and `CommonPathPointInfo.<number>`, the points
of a rail. `.bcam` is one too but belongs to the camera converter, which can call `bcsv::to_little_endian`.

### Collision, particles, text, layouts, fonts, cameras, movies

Same layout, used in place, one copy. The tool follows each file by its structure and swaps every number once, by its own size. An unknown section,
version, tag or block, or a byte that would be used in two ways, is an error with the file and the place. Four-letter names that the game compares
as numbers (`'lyt1'`, `'FLD1'`) are swapped too; `ANDOCANM`, `MESGbmg1` and `THP` are compared as bytes and stay.

| file | left out or changed | needs a patch |
|---|---|---|
| `.kcl` | padding at the end; bit 0 of the first word is set | done, D07 |
| `.jpc` | texels, palettes. Each `TEX1` block is 0x40 bytes, its `ResTIMG` leads to a [texture record](texture-format.md#files) behind the last block. The effects are [packed](#effects) | one place, G09, M11 |
| `.bmg` | `FLI1` (never read), text that no message uses | see below |
| `.brlyt`, `.brlan` | `usd1`, `pat1`, `pah1`: the game skips them | no |
| `.brfnt` | `GLGR` (skipped), texels. `sheetImage` leads to one texture record per sheet, `sheetSize` is 64 | no |
| `.canm` | what lies behind the values, which nothing reaches (up to 64 bytes, else an error); 12 zero bytes added | no |
| `.gst` | the ghost's race, packet by packet (`conv/ghost.rs`); 4 zero bytes added, so that it ends | no |
| `.fur.txt`, `.nrm.txt` | nothing: the game reads them as text. Any other `.txt` is an error, or left out by a rule | no |
| `.bcam` | a [table](#tables) | no |
| `.thp` | nothing: checked, then copied, still big-endian | the player, G15 |

Pixels are a part, `<path>/pixels`, as for every texture. Before the game sees a `.jpc` or `.brfnt`, S06 fills in `rt_gpu_address` in its records.

#### Effects

`Particles.jpc` is always loaded and has far more effects than a scene shows, so they are packed (M11). The console makes one when an emitter needs it
([renderer.md](renderer.md#effects-in-use)). `src/sdk/particle/packed.h` is the other side of this:

| at | what |
|---|---|
| 0x00 | `JPAC`, then the version as a number: `'2-1G'`, not the Wii's `'2-10'` |
| 0x08 | u16 effects, u16 textures, u32 where the textures start, u32 groups |
| 0x14 | u16 the number of each effect, filled up to 4 bytes |
| then | for each group u32 where it starts, u16 its first effect, u16 0; and one more for the end |
| then | the groups, each a Yaz0 file on 4 bytes: whole effects in the game's layout, as many as fit into 8 KB. One may have 12 KB if it is alone |
| then | the textures and their records, not packed |

Yaz0 because the program has an unpacker for it already. It looks back 4 KB, so bigger groups would gain little and cost time. The census report has a table
"Particle effects": how many there are, their bytes, and what the largest 32 to 512 take while they are in use.

**Collision** (`KCollision.cpp`; also read through `KCollisionServer` by `CollisionParts`, `HitInfo` and others)

- `setData` turns four offsets into pointers inside the file, and `isBinaryInitialized` tests the top bit of the first word to see if that was done. Xbox pointers don't
  have that bit. The converter stores `mPosOffset | 1`. The patch: `isBinaryInitialized` returns `!(word & 1)`, and `setData` takes `mPosOffset - 1`. Pointers there are
  always even, so this also works for `DynamicCollisionObj`, which fills a `KCLFile` with pointers of its own.
- The file must be writable: besides the pointers, `calcFarthestVertexDistance` turns negative heights positive in place. Doing it twice is harmless.
- `mPrismOffset` is one triangle too low, because triangles count from 1. A leaf of the octree points one entry before its list. Both as on the Wii.

**Particles** (`JPAResourceLoader`, then every `JPA*Shape` and `JPA*Block` keeps a pointer into the file)

- `JPABaseShape::makeColorTable` looks at the key after the last one. Its test should be `j < param_2 && i == i_data[j].index`; the bytes there differ from the Wii's.
- `JUTTexture` works on the `ResTIMG` unchanged. Its image pointer leads to a record, not to texels.
- `swapTexture` replaces a `ResTIMG` by one the game made for the screen: that one has no record.

**Text** (`MessageData`, `TalkNodeCtrl`, `CustomTagProcessor`, `ReplaceTagProcessor`, `MessageEditorMessageTag`)

- A tag is 0x1A, a byte with its size, a byte with its group, a 16-bit number, parameters. The two bytes stay where they are. In a string of 16-bit values they
  come out as `size | group << 8` instead of `size << 8 | group`, so read them only as bytes, as the game does.
- `wchar_t` must have 16 bits: it does on the Xbox, a host build needs `-fshort-wchar`.
- `setArgNumber` and `setArgString` write a value or a pointer into the loaded text (groups 6 and 7), so it must be writable.
- The small characters of group 255, number 2 lie on an odd address. x86 reads them.
- The Korean version's `exeStringGroup` tests the first byte of a pointer for "no text". On x86 that is the low byte; test the whole pointer if that code is ever used.

**Layouts and fonts** (`nw4r/lyt`, `nw4r/ut`)

- `Layout::Build` copies what it needs; keys of a `.brlan` are read in place every frame. Colors in layouts are bytes, R first, though some fields are declared `u32`.
- `TexMap::ReplaceImage` always calls our `TPLBind` (G07), which knows a file that is already bound and leaves it alone.
- `ResFont::Rebuild` marks the file with another signature, so that works unchanged, and so does `sheetImage + sheet * sheetSize`. `SetAlternateChar` and
  `SetLineFeed` write into the file.
- `.brlct` isn't read by the game and has no converter: if the disc has one, the tool says so.

**Cameras** (`CameraAnim`). At a curve's last key `CameraAnim` also reads the next one, which at the end of the file isn't there. Hence the 12 bytes.

**Movies**. The tool checks the header, the components and the chain of all frames, and the player checks what it reads once more. Everything in a `.thp` is big-endian: header,
component list, two sizes and the component sizes in each frame, sound headers and coefficients.

For **D07**, the sizes its asserts should hold:

| struct | bytes | struct | bytes | struct | bytes |
|---|---|---|---|---|---|
| `KCLFile` | 0x38 | `KC_PrismData` | 0x10 | `ResTIMG` | 0x20 |
| JPA: `BEM1` | 0x7C | `BSP1`, fixed part | 0x34 | `ESP1` | 0x60 |
| `SSP1` | 0x48 | `ETX1` | 0x28 | `FLD1` | 0x44 |
| BMG: `INF1` entry | 12 | `TalkNode` | 8 | `res::Pane` | 0x4C |
| `res::Material`, fixed part | 0x40 | `res::AnimationTarget` | 12 | `res::HermiteKey` | 12 |
| `res::StepKey` | 8 | `FontInformation` | 0x18 | `FontTextureGlyph` | 0x18 |
| `TPLHeader` | 0x24 | `TPLClutHeader` | 12 | camera animation header | 0x20 |

## Code

Rust, one library compiled twice: to WASM for the page, natively for a command-line build used by CI and
developers. Layout: `prep/core` (library), `prep/cli`, `prep/web`, `prep/manifest`. Tests use small files made by the
tests themselves, never game files.

### Census

`gxprep census [--key <file>] [--scenes <file>] <dump> <report.md>` checks the dump as `check` does, then converts every file and counts (`prep/core/src/census/`).
It doesn't stop at a failed file: every error is listed with its path, also inside archives. The report has counts, sizes and histograms, and the paths and names
of files; no text, pixels, table contents, hashes of content or other game data, so it can be committed. Error messages lose what is in brackets or quotes, and their numbers.
A second file, `<report>.tev-states.txt`, has the materials' TEV states for `tests/tev/run.py --states FILE --list`. A third,
`<report>.loaded.txt`, has a line for every file of the disc that is loaded whole: its bytes on the Wii once unpacked, then here for the CPU and for the GPU. With the game's own lists of
files that gives what each heap needs. A fourth, `<report>.bends.txt`, lists the materials, effects and layouts that bend the copy of the screen, by the size of their indirect matrix. **It has names of materials and
textures**, so it stays out of the repository. `<report>.textures.txt` has a line for every texture record: bytes on the Wii and here, formats, sizes, and the file it is in.
`<report>.colors.txt` has the models with shapes whose vertices all have the same color, and the bytes that one color for each such shape would save. `<report>.placed.txt` has the
objects that each zone places, by layer, and the layers of each scenario. **It has names of zones and objects**, so it stays out as well. `python3 tools/stage_files.py <report.md>` makes the
archives and bytes of every stage and scenario out of it. The report's table "Less without a loss" counts what collision files, joint
animations and tables would take in tighter layouts that nothing writes yet (`census/less.rs`). `<report>.parts.txt` has what is inside each archive: every file with its size, also packed as LZ4 and
counted as zlib and Yaz0, and running numbers that are equal where files, pictures, shapes or draws are. `python3 tools/stage_parts.py <report.md>` adds that up by kind for the
always loaded files and the five fullest galaxies. A dump that fails the checks gives no report.
`--unchecked` takes a test disc.

"Textures" also counts the textures that move another one, by the kind of file, format and size.

Scenes are those of `--scenes`, the same file `pack` takes. Without one, everything is scene 0.

"Samples" lists every bank and wave file with its converted bytes, number of waves and longest wave. "Samples of a stage against memory" adds them up for each stage and scenario, with Mario and
with Luigi, and says whether all of it fits at once ([audio.md](audio.md#samples-of-a-scene-a04)). Which banks a stage loads is in `prep/core/src/census/stages.txt`; `tests/audio` compares that list
with what the game's own code loads. "Banks of instruments" lists what the console's check
of a bank (`src/sdk/ax/check.cpp`) would stumble over: the field, its place and size, and how far it leads behind the bank's end. Only the command line has the census. It watches the converters and changes nothing in them, so packs are the same with and without it.
