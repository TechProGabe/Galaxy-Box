# Converted models, animations and program data

What the PC tool makes of J3D files and `main.dol`. Written by `prep/core/src/conv/j3d/` and `prep/core/src/conv/dol.rs` (P05), read by D05,
D06, G05 and G06. Meshes have their own page: [mesh-format.md](mesh-format.md). Textures: [texture-format.md](texture-format.md).

## Rules for all of them

- **Same layout, other byte order.** A block keeps its size, offsets and tables. Every number is swapped by its type, so Petari's structs fit
  the loaded bytes.
- **Tags are numbers.** The game compares `'J3D2'`, `'bdl4'` and `'INF1'` as 32-bit integers, so in the file their letters are reversed: `2D3J`.
- **What the game doesn't read is 0**: padding, tables without code, sound data after an animation's last block.
- Every number is swapped once. If two tables claim the same bytes with different types, the file is refused.
- A table that is needed but missing, or reaches past its block, is an error that names the block. The game would read whatever is there.

## Models

| pack file | kind | goes to |
|---|---|---|
| `<path>` | model | the model's heap. Blocks for the CPU |
| `<path>/vertices` | model, GPU | contiguous memory |
| `<path>/commands` | model, GPU | contiguous **and cached**, written back once after loading |
| `<path>/pixels` | texture, GPU | contiguous memory, 128-byte aligned |

Empty parts aren't stored. A `.bmt` (`bmt3`) has only `<path>` and pixels.

Accepted, by the first eight bytes: `J3D2` with `bmd2`, `bmd3`, `bdl3`, `bdl4`, `bmt3`. The type stays in the file.

| source block | in the converted file |
|---|---|
| `INF1`, `EVP1`, `DRW1`, `JNT1` | swapped |
| `VTX1` | gone |
| `SHP1` | `MSH1`: 32 bytes of block header, then the mesh's CPU section |
| `MAT3`, or `MAT2` in `bmd2` | swapped |
| `MDL3` | gone |
| `TEX1` | same header and `ResTIMG` structs; each `imageOffset` leads to a texture record, not to texels. Equal textures share one |
| others | gone; the loader skips them |

**`MDL3` isn't needed.** The loader reads `MAT3` in full either way. `MDL3` adds three things: a GX display list per material, which
means nothing to the NV2A; offsets for patching that list; and `mCurrentMtx`. `J3DMaterial::calcCurrentMtx()` makes the last from `MAT3`'s
texture coordinate generators, so G06 calls it once after creating a material. A file with `MDL3` and no `MAT3` is refused.

**Checked again on the console.** J3D checks nothing, so its loaders first call `gxb::model::check_model` and `check_animation` (`src/sdk/model/check.cpp`): one walk over
tables, counts and numbers. A damaged file ends the program with the block's name instead of a crash later. It refuses a little more than the PC tool: a material or
shape that isn't in `INF1`'s list or is there twice, 255 stages, a cull mode, filter or `bool` out of range, flags 0x10 and 0x100 in `INF1`,
fog whose near plane is behind the camera, fewer blended matrices than envelopes, a new material whose number is below one before it. All of these make the Wii's code
read or write outside its memory too, so no real file should have them. That is a guess until a real disc has been through it.

**Indirect data** (`MAT3` + 0x18) is one record per material, not per init data entry, and is only there if its offset is more than 4 past the name table's,
the loader's own test.

**`EVP1`'s inverse matrices**: all joints' are kept when the block has them, because the level-of-detail path indexes them by joint and not
by envelope.

**Exact textures.** A texture is stored without loss, whatever the usual rule says, if

- an enabled indirect stage of any material reads it: its texels are offsets, and errors in them move the picture. It is never stored in a
  compressed format either, even one that would be exact, because the console has to change its bytes; or
- its name contains `ormal`, the test `NormalMapBase` uses for normal maps. The same holds for them, and for the file `x.bti` beside a
  model with a texture called `Nswap_x`.

The exception list still wins; its key is `<path>:<texture name>`. A texture that only an animation (`.btp`) puts in an indirect
stage can't be known here and needs an entry there.

Limits: 4,096 textures and 64 million texels a file, two million display-list vertices, 64 MB of GPU data.

## Animations

One file each, kind animation, same size as the source or smaller. The type must have its own block; the loader would take any.

| file | type | block | tracks |
|---|---|---|---|
| `.bck` | `bck1` | `ANK1` | joints, keys |
| `.bca` | `bca1` | `ANF1` | joints, every frame |
| `.btk` | `btk1` | `TTK1` | texture matrices, keys |
| `.brk` | `brk1` | `TRK1` | TEV registers and constants, keys |
| `.bpk` | `bpk1` | `PAK1` | material color, keys |
| `.bpa` | `bpa1` | `PAF1` | material color, every frame |
| `.btp` | `btp1` | `TPT1` | texture numbers |
| `.bva` | `bva1` | `VAF1` | visibility |
| `.blk` | `blk1` | `CLK1` | cluster weights, keys |
| `.bla` | `bla1` | `CLF1` | cluster weights, every frame |
| `.bxk` | `bxk1` | `VCK1` | vertex colors, keys |
| `.bxa` | `bxa1` | `VCF1` | vertex colors, every frame |

A pool of values is swapped as far as some track reads it. A key track with 0 keys reads nothing, with 1 key one value, else 3 values a key, or 4 if its
two tangents differ.

`.bas` (`JAUSoundAnimation`) has no signature and goes by its name: a count, a 32-bit pointer that is 0 in the file, then 32-byte records.

Models and animations are known by content, not name: the sound data has `.bmt` files that are something else.

## Program data

`main.dol` itself never gets into the pack. Its SHA-1 must be RMGE01's, since the addresses hold for that build only.

| pack file | kind | Petari's symbol |
|---|---|---|
| `programdata/storyprogresstable.bcsv` | program data | `StoryProgressTable_bcsv_start` |
| `programdata/powerstarnumtable.bcsv` | program data | `PowerStarNumTable_bcsv_start` |
| `programdata/errormessagearchive.arc` and files below it | archive, and what they are | `ErrorMessageArchive_rodata_start` |

Each goes through the converter for its type. The paths don't depend on where `main.dol` was.

**The built-in font** needs no entry: it is `/LayoutData/EmbeddedFont.arc` inside the error message archive, which is where
`GameSystemFontHolder` opens it.

## Tests

`cargo test` in `prep/`: made-up models with strips, fans, quads and lists, all index and number types, one and many matrices. A second, slow decoder that
shares no code with the converter reads the source the way GX does, and every triangle must match in order, corner by corner. Also truncated and
damaged files, and a hash of the output that must be the same on every machine.

`python3 tests/model/run.py`: converted models and animations through the game's J3D classes ([renderer.md](renderer.md), "3D: J3D models").

`python3 tests/mesh/test_model.py`: the same comparison in C++ with `include/gxb/mesh.h`, including `gxb_mesh_validate` and `_deep`.

**Not checked**: any real file. Offsets and types come from Petari's code. The first run over a real disc may show tables that overlap
or fields used in ways the code doesn't show; it stops with the file's name.
