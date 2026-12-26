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

Little-endian, versioned, read with plain sequential reads.

| part | contents |
|---|---|
| Header, 4 KiB | magic, format version, tool version, disc ID, sizes, SHA-1 of the table of contents |
| Table of contents | per file: path hash, offset, stored size, loaded size, type, flags. Then a SHA-1 for each 1 MiB of data |
| Data | files grouped by the scene that loads them, 2 KiB aligned |

- **Root hash.** The SHA-1 of the table of contents covers every chunk hash. The same dump and tool version must
  always give the same bytes, so the XBE carries the list of root hashes it accepts. All encoders must therefore be
  deterministic: integer math, fixed ordering, no timestamps.
- **Split** at 1.9 GiB into `GALAXY.GXP`, `GALAXY.001`, and so on, because FATX and XISO both cap file size.
- **Compression**: LZ4 blocks where it saves over 15%, with the decompressed form usable in place. Test the speed
  on a console before turning it on for a file type (M06).
- **Grouping** by scene keeps seeks down. A stock 5400 rpm drive or a DVD is the case that matters.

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
