# Prep tool

Turns the player's own dump into a pack the Xbox can load. Works on Mac and Windows, and takes no setup.

## What the player does

1. Open the page (web link, or double-click `Galaxy-Box Prep.html` from the release zip).
2. Drop in the dump.
3. Pick **Hard drive folder** or **Xbox ISO**, and where to save it.
4. Wait for the progress bar. Copy the result to the Xbox.

One screen, large text, plain errors that say what to do next. It says clearly that nothing is uploaded.

## Why a web page

An unsigned Mac app gets blocked by Gatekeeper, and an unsigned Windows app gets a SmartScreen warning.
Getting past those means telling people to weaken their security, which we won't do. A web page needs no
install, no signing and no exceptions, and one build covers both systems.

Checked with Chromium on Linux, page opened as a local `file://`:

| needed | result |
|---|---|
| Counts as a secure page | yes |
| Save and folder pickers available (big files without filling memory) | present; writing a multi-GB file is still to be tested in P08 |
| SHA-1 | about 780 MB/s |
| AES decryption | about 760 MB/s |
| Web Workers from inline code | yes |
| Shared memory between workers | no, so each worker gets its own copy and passes buffers |
| Browser private storage (OPFS) | no on `file://`; don't depend on it |

Rules that follow: one HTML file with the WASM and scripts inside it, no network requests at all
(enforced with a Content-Security-Policy), no shared-memory threads. Chrome and Edge are the supported
browsers. Safari and Firefox have no save picker, so they get the pack as several smaller downloads; the
XBE already reads split packs. P08 tests a downloaded copy on a real Mac and a real PC with security settings
at their defaults.

## Input

| input | key needed | note |
|---|---|---|
| `.rvz` (Dolphin) | no | **Recommended.** Partition data inside is already decrypted |
| Folder from Dolphin's "Extract Entire Disc" | no | Checked per file |
| `.iso`, `.wbfs` | yes | Encrypted. The player drops in their own console's key file as well |

The tool has no keys and doesn't say where to find any. For an ISO without a key it says: "Open this in
Dolphin, right-click it, choose Convert File, pick RVZ, and drop that in instead."

## Validation

In order, stopping at the first failure with the reason:

1. Disc ID is `RMGE01`. Another region or game is named in the message.
2. `main.dol` SHA-1 is `9a71008ae1ee9010e267fa67d1f0b0d4f0e895dd` (from Petari's config).
3. Every file's path, size and SHA-1 matches `prep/manifest/rmge01.json`.
4. For a full `.iso`, the whole-image SHA-1 is also checked. Two public databases list
   `a36105c9fbfff6041dc5babf4318c6a216ad470a` (MD5 `f99a97f9ae4dccd1db45e9aaab9cebd8`). Treat it as unconfirmed until
   the owner's dump matches it.

The manifest doesn't exist yet: the owner generates it once from a dump that passes steps 2 and 4 (P02). It
holds paths, sizes and hashes only.

## Pack format: `GALAXY.GXP`

Version 1. `prep/core/src/pack/format.rs` is the same thing as code, with size checks; change both together and raise the version.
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
| 0x008 | u32 | `format_version` | 1 |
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
| 0x00 | u32 | `format_version` | 1 |
| 0x04 | u32 | `file_count` | |
| 0x08 | u32 | `scene_count` | |
| 0x0C | u32 | `chunk_count` | ceil(`data_sectors` / 512) |
| 0x10 | u32 | `data_sectors` | equals the header's |
| 0x14 | u32 | `names_size` | equals the header's |
| 0x18 | u8[8] | `disc_id` | equals the header's |
| 0x20 | u8[20] | `names_sha1` | |
| 0x34 | u8[12] | `reserved` | |

File, 24 bytes, sorted by `path_hash` ascending, no two equal:

| at | type | field | |
|---|---|---|---|
| 0x00 | u64 | `path_hash` | see below |
| 0x08 | u32 | `first_sector` | |
| 0x0C | u32 | `stored_size` | bytes in the pack, without padding |
| 0x10 | u32 | `loaded_size` | bytes in memory; equals `stored_size` when not compressed |
| 0x14 | u16 | `kind` | `Kind` in `format.rs`; never 0 |
| 0x16 | u8 | `flags` | bit 0: the GPU reads it, load into the contiguous block. Others are 0 |
| 0x17 | u8 | `compression` | 0 = none. 1 is reserved for LZ4 (M06); version 1 readers refuse it |

Scene, 16 bytes, sorted by `scene` ascending: u32 `scene`, `first_sector`, `sector_count`, `file_count`. A scene's files are next to each
other, in load order, so one scene is one sequential read. Scene 0 is for files not tied to one scene.

Then one 20-byte SHA-1 per chunk, in order.

Files fill the data with no gaps or overlaps, and so do scenes. Every file starts on a sector. An empty file takes no space and has the
`first_sector` of whatever follows.

### Paths and names

- A path is printable ASCII, up to 255 bytes, `/` between names, no leading `/`, no backslash, no empty, `.` or `..` names. It's stored in
  lowercase.
- `path_hash` is 64-bit FNV-1a over the lowercase path: start at `0xcbf29ce484222325`; for each byte, XOR it in, then multiply by
  `0x100000001b3`, modulo 2^64. The writer fails if two paths share a hash.
- Names are the paths in the same order as the file entries, each ending in a zero byte. Only the PC tools and test builds need them. The console
  never has to load them.

### Root hash

The root is the SHA-1 of the table of contents. The table holds every chunk hash and the names hash, so the root covers all contents. The same dump
and tool version must always give the same root, so the XBE carries the list of roots it accepts. All encoders must be deterministic:
integer math, fixed ordering, no timestamps, no host paths. The root does **not** depend on the part size or the tool version text, so a pack
saved as several smaller downloads is accepted too.

### Memory

- **Console**: the table is 24 bytes a file, 16 a scene and 20 per MiB of data. 10,000 files, 100 scenes and 2 GiB come to about 283 KB. Hash the table in one
  pass at boot, then keep only the files and scenes (242 KB); the chunk hashes sit at the end so they can be dropped, and read again
  for a full check. The full check needs one read buffer, not a whole chunk: SHA-1 can be fed in pieces.
- **Writer**: 64 KiB of buffer, plus 20 bytes per MiB of data and one entry and path per file. At the end it builds the table and names, 8 MiB at
  most. It never holds file data; the caller holds one converted file at a time.

### Later

- **Compression**: LZ4 blocks where it saves over 15%, with the decompressed form usable in place. Test the speed
  on a console before turning it on for a file type (M06).
- **Grouping** by scene keeps seeks down. A stock 5400 rpm drive or a DVD is the case that matters. The scene list comes from the census (P09);
  until then `gxprep pack --scenes` takes one as text.

### Command line

`gxprep pack <folder> <out folder>`, `list`, `verify` and `root`; `gxprep help` has the options. `verify` names each damaged chunk and
the files in it. `pack --raw` stores files unconverted, for test packs: without it, a file that no converter claims is an error.

## Conversion

| Wii data | becomes |
|---|---|
| Archives (RARC, Yaz0) | flat file lists; the archive API reads the table of contents |
| Models (BMD, BDL) | little-endian J3D header data; shapes as NV2A vertex and index buffers |
| Animation (BCK, BTK, BRK, BTP, BVA, BPK, others) | little-endian, same layout |
| CMPR textures | DXT1, no quality loss |
| RGB5A3, RGBA8, palette textures | DXT1 or DXT5 by content; an exception list stays 16- or 32-bit |
| I4, I8, IA4, IA8 | 8- or 16-bit luminance formats, or DXT where the error is small |
| Odd-sized textures | resized to powers of two unless drawn 1:1 |
| Tables (BCSV), collision (KCL), particles (JPC), text (BMG), layouts (BRLYT, BRLAN), fonts (BRFNT), cameras | little-endian, same layout |
| Sound banks and sequences | little-endian; samples to Xbox ADPCM with loop points realigned |
| Streamed music (AST) | Xbox ADPCM, interleaved for streaming |
| Movies (THP) | kept as is; the console decodes them |
| Data from `main.dol` (three tables, built-in font) | extracted to files |

Every file on the disc must match a converter or a named "copy as is" rule. An unknown type is an error, never
a silent copy, because an unswapped file shows up later as a mystery crash. Converters are written from
Petari's struct definitions.

## Code

Rust, one library compiled twice: to WASM for the page, natively for a command-line build used by CI and
developers. Layout: `prep/core` (library), `prep/cli`, `prep/web`, `prep/manifest`. Tests use small files made by the
tests themselves, never game files.

`gxprep census` prints counts only: file types and sizes, texture formats, TEV stages and textures per material,
indirect stages, vertex counts, bones per packet, bytes loaded per scene. The renderer and memory work depend on this
report. It has no names of anything but file types and scene numbers.
