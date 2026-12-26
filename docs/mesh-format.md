# Mesh format (GXBM)

How a J3D model's shapes are stored for the NV2A. The structs, constants and checks are in
[`include/gxb/mesh.h`](../include/gxb/mesh.h); this file has the rules for filling them in and drawing from them.
Written by P05, drawn by G06, read by G04's vertex programs. A change to either file raises `GXB_MESH_VERSION`.

A mesh replaces a model file's `VTX1` and `SHP1` blocks. Everything else in the model (joints, envelopes, draw matrices,
materials, textures) stays J3D data, made little-endian by P05.

## What was decided

| question | choice | why |
|---|---|---|
| Streams | One interleaved stream per shape | One run of memory per vertex. The NV2A still takes an address and stride per attribute, so any one can be redirected at draw time |
| Stride | The sum of the attributes, always a multiple of 4, no padding | Vertices are stored in first-use order, so a 32-byte line that ends mid-vertex is used by the next one. Padding 20 bytes to 32 would cost 60% more memory. The commonest layout is 16 bytes, two to a line |
| Position | s16 x4 when the source is s16, else float | Exact copy of the source. All shapes of a model share one scale, so seams stay closed |
| Matrix index | In the position's `w` | Free for s16, where it would be padding. One attribute fewer to fetch |
| Normal | 11:11:10 packed, 4 bytes | GX has 6 or 12. The program normalizes it anyway for lighting |
| Color | Bytes R, G, B, A (`UB_OGL`), not D3DCOLOR's B, G, R, A | Same bytes as `GXColor`, so nothing swaps, on the PC or in game. Prime-X draws with it |
| Texture coordinate | s16 x2 with a scale, else float x2 | 4 bytes instead of 8 |
| Batches | Matrix groups merged up to 16 matrices | Fits the constants (below). Fewer draws, and shared matrices are sent once |
| Texture-matrix index | None stored | The game only ever derives it from the position's matrix index |
| Indices | 16-bit, stored as ready push-buffer words | The NV2A has no index buffers: indices always travel through the push buffer. Stored this way they can be run in place or copied as they are |
| List or strip | Whichever the size rule picks, per batch | Strips halve the indices when they are long, and cost more when they are short |

## File and memory

| section | holds | memory |
|---|---|---|
| CPU | `GxbMesh`, then the tables | the model's heap |
| GPU | vertices | contiguous |
| CMD | command segments | contiguous **and cached**, written back once after loading |

Each section starts 32-byte aligned and its size is a multiple of 32, padded with zeros. An offset needs one base added: its own
section's. Loading is: read the three sections to their places, call `gxb_mesh_validate`, store the two GPU addresses in
`rt_gpu_base` and `rt_cmd_base`. Nothing else is written, and all instances of a model share one mesh.

**In a converted model file**: `VTX1` and `SHP1` are gone, and a block takes their place, starting 32-byte aligned: `u32 'MSH1'`
(0x4D534831), `u32` block size, 24 zero bytes, then the CPU section. The other two sections are pack files of their own,
`<path>/vertices` and `<path>/commands`, because each goes to its own kind of memory. The rest: [model-format.md](model-format.md).

**CPU table order**: header, shapes, layouts, batches, palette, source positions, no gaps. Readers use the offsets, not the order.

## Filling it in

All output must be the same bytes on every machine: integers and exact `f64` steps, first-use order, no hash-map order. Unused and
reserved fields are 0.

### Shapes

One `GxbMeshShape` per entry of `SHP1`, in **shape number** order (after `SHP1`'s index table), including shapes that draw nothing.

- `gx_attrs`: bit n set when the shape's descriptor list has GXAttr n with a type other than `GX_NONE`. Except NBT: GXAttr 25, but bit 21 here.
- `mtx_type`, `src_group_count`: `mShapeMtxType`, `mMtxGroupNum`.
- `cull_center`, `cull_radius`: if every batch of the shape uses the same single matrix, a sphere around the decoded vertices: center =
  middle of their box, rounded to `f32`; radius = largest distance from that `f32` center in `f64`, rounded up to the next `f32`. For
  `mtx_type` 1 and 2 (billboards) the center is 0, because they turn about their origin. Otherwise center 0 and radius -1: never cull. An empty shape gets 0 and -1.
- `SHP1`'s own radius, min and max are dropped. The decompiled code copies them into `J3DShape` and never reads them.
  G06 sets those fields from the sphere. Joint boxes, which the game does use, stay in `JNT1`.

A shape with more than 65,535 vertices is a conversion error, since a shape has one vertex offset and 16-bit indices. So is a matrix group
whose chosen primitive has over 131,070 indices, since groups aren't split.

### Decoding the source

GX arrays: position 3 values, normal 3, NBT 9 (normal, binormal, tangent), texture coordinate 2, color 4 bytes. NBT has one index, or three with
`GX_NRM_NBT3`: then the binormal and tangent are the second and third vector of their own index's element. NBT uses the format list's entry for
the normal. Integers are divided by 2^frac from that list, but normals have a fixed scale: 2^14 for s16, 2^6 for s8.

`J3DShape` sets an array's stride from f32 or not: 12 or 6 bytes for a position, 8 or 4 for a coordinate, 4 for a color. So the game's
models should have s16, f32 and RGBA8. The converter also reads u8, s8, u16 and the other color formats, at those strides. A missing component (XY positions, S-only coordinates, RGB) decodes as 0, alpha as 255. Primitives other than
triangles, strips, fans and quads are errors.

Convert only vertices that a display list uses. A vertex has its attributes in GXAttr order, NBT in the normal's place, whatever the order of the
descriptor list. Read a list until its size runs out or a 0 command byte; anything but zeros after that is an error. So is the highest
index (0xFF, 0xFFFF), which makes GX skip the vertex.

### Attributes

In this order in the vertex, each present only if the source shape has it:

| slot | attribute | format | when |
|---|---|---|---|
| 0 | position | `S16X4` = x, y, z, row; `pos_frac` = the source's frac | source is s16, s8 or u8 |
| | | `F32X4` = x, y, z, row | f32 or u16, shape has `PNMTXIDX` |
| | | `F32X3` | f32, shape has none |
| 2 | normal | `CMP` | every normal, binormal and tangent the shape uses is within 1/32 of length 1, or is 0 |
| 5, 6 | binormal, tangent | `F32X3`, all three alike | otherwise |
| 3, 4 | color 0, 1 | `RGBA8` | |
| 9..15, 8 | texture coordinate 0..6, 7 | `S16X2` + `tex_frac` | rule below |
| | | `F32X2` | otherwise |

Slots 1 and 7 stay free for streams made at run time.

**Row** is 3 x the vertex's place in its batch's palette, so it adds straight onto a constant address, like GX's own
`PNMTXIDX`. In an s16 shape without `PNMTXIDX` it is 0.

**CMP**: divide by the length in `f64` (0 stays 0), then x = `floor(x * 1023 + 0.5)`, y the same, z = `floor(z * 511 + 0.5)`;
`word = (x & 0x7FF) | (y & 0x7FF) << 11 | (z & 0x3FF) << 22`.

**Texture coordinates**: an s16 source is copied with its frac. For an f32 source, take the largest frac from 15 down to 12 at which
every value the shape uses rounds (`floor(v * 2^frac + 0.5)`) into s16, and store that. If none fits, `F32X2`. The error is at most 1/8192:
1/32 of a texel on a 256-texel texture.

**Layouts**: equal layouts are stored once, in order of first use by shape. For an empty shape the format rules above
hold trivially: `CMP`, and `S16X2` with frac 15 for an f32 source.

**Vertices**: two source vertices are one if all their output bytes are equal, within a shape. They are numbered in the order the display lists first
use them, through the groups in order. Each shape's vertices start on 32 bytes.

### Batches

Each batch is one draw: a palette and one command segment. Go through a shape's matrix groups in order:

1. **Resolve slots.** Keep ten current matrices for the shape, all unset at its start. For `mtx_type` 3 a group writes its table into them,
   skipping `0xFFFF`, which means "still loaded from the group before". For other types slot 0 = `mUseMtxIndex`. A vertex that uses an unset slot is an error.
2. **List the group's matrices**, in slot order, once each: those its table names, and those a vertex uses from earlier groups.
   Without `PNMTXIDX` the list is slot 0's matrix alone.
3. **Merge** into the open batch if the two lists together have at most 16 entries (1 without `PNMTXIDX`) and the batch's triangle list stays within
   131,070 indices. New matrices go at the end of its palette. Otherwise start a new batch. Groups are never split or reordered.

So a palette has no `0xFFFF`, and a shape with one group keeps its slot numbers. If a file has `TEXnMTXIDX` itself, each value
must equal that vertex's `PNMTXIDX` or `PNMTXIDX` + 30; anything else is an error. It is then dropped.

Triangle order never changes: blended materials depend on it.

**Triangle list**: strip triangle i is (i, i+1, i+2), or (i+1, i, i+2) for odd i; fan (0, i+1, i+2); quad (0, 1, 2), (0, 2, 3). Leave out
triangles with two equal output indices, here and in the strip's runs of 3. GX strips stay whole.

**Strip**: each GX strip is a run; each fan, quad or list triangle is a run of 3. Join runs by repeating the last index, then the new run's
first; repeat that first one again if the strip had an odd length before joining. Every run then starts at an even place, which keeps its
winding.

A GX primitive with fewer than 3 vertices (4 for a quad) adds nothing to either.

**Choose** the strip if `4 * strip_length <= 3 * list_length`, else the list. After all merging is done, a batch whose list is empty is
dropped. A shape left with no batches stores no vertices, and its formats are chosen as if it never had any; in any other shape every vertex stays, drawn or not.

GX front faces are kept as they are; the cull mode belongs to the state layer (G05).

### Command segments

Little-endian 32-bit words, packed in batch order with no gaps:

| words | meaning |
|---|---|
| `0x000417FC`, prim | begin: 5 triangles, 6 strip |
| `0x40001800 \| n << 18`, n words | n <= 2,047 index pairs, first index in the low half. Repeat until under two indices are left |
| `0x00041808`, index | only for an odd last index |
| `0x000417FC`, 0 | end |
| `0x00020000` | return |

`gxb_mesh_cmd_words(index_count)` gives the length without the return.

### Header extras

- `draw_mtx_count` = `DRW1`'s matrix count minus `EVP1`'s envelope count, as `J3DModelLoader::readDraw` does.
- `first_pos`, `first_nrm`: element 0 of the source arrays, decoded, 0 if there is no array. `MirrorCamera` takes a mirror's plane from them.
- **Source positions** (`GXB_MESH_HAS_SRC_POS`): each output vertex's source position index, for all shapes. Written only for models with a
  material name containing `Fur`, the test the game itself uses. `src_pos_count` is `INF1`'s vertex count for every model.

## Drawing

**Identity.** J3D hides, swaps and animates whole shapes and materials, never matrix groups. Shape numbers, and so
`J3DShapePacket`, `J3DMatPacket`, the material's shape pointer and draw order, are unchanged. Inside a shape, **a batch takes the place of a matrix group**:

| J3D | becomes |
|---|---|
| `mMtxGroupNum` | `batch_count` |
| `J3DShapeMtx::getUseMtxNum`, `getUseMtxIndex(i)` | `palette_count`, `palette[palette_first + i]` |
| `J3DShapeDraw::draw` | run the batch's segment |
| `mVcdVatCmd`, `sOldVcdVatCmd` | pointer to the shape's `GxbMeshLayout`; equal pointers mean no format change. The 192-byte list is gone |
| `mHasPNMTXIdx`, `mHasNBT` | `gx_attrs` bits 0 and 21 |
| `sMtxLoadCache[10]` | must grow to 16 entries |
| `addTexMtxIndexInDL`, `addTexMtxIndexInVcd`, `downFracVtx` | do nothing |

Loops over groups (`J3DShape`, `J3DModelX::shapeDrawFast`, `NormalMapBase::drawShape`) keep their form. Code that loads slots by hand and draws group 0
(`KirairaChain`, `PlantLeaf`, `ShadowVolumeFlatModel`) works while its model has one batch. `gxb::model::check_one_batch` ends the program
with the model's name if it has more: the matrices are loaded once, by the game, so the other batches would have none.

**Order of work for a shape**, after its material:

1. If the layout changed: `gxb_mesh_format_word` for all 16 slots, and the scale constants.
2. For each present slot, `NV097_SET_VERTEX_DATA_ARRAY_OFFSET` = `rt_gpu_base + vtx_off + offset[slot]`.
3. For each batch: send the palette matrices that changed, then run the segment.

**Running a segment**: either call it (`rt_cmd_base + cmd_off`, bit 1 set; it returns by itself), or copy its words, without the
return, into the push buffer. RXDK's own header says to copy small ones, because a GPU jump is slow to start, and to keep those in cached
memory. That is why CMD is its own section. The layer copies up to 32 words and calls above (O09, `COPIED` in `src/sdk/gx/draw.cpp`): reading and copying more likely costs the CPU more than the jump
costs the GPU. Only a console can tell. Calls don't nest, so a recorded push buffer that is itself called must hold copies.

### Contract with the vertex programs (G04)

- Position = `v0.xyz * 2^-pos_frac`, w = 1. Not `v0.w`: use `DPH`, or build it. Texture coordinate n = `v[slot].xy * 2^-tex_frac[n]`.
- If the shape has `PNMTXIDX`, `A0 = v0.w`, and the matrix is `c[A0 + POS]`..`+2`. If not, use slot 0 with no `A0`. That choice is part of the
  program's key: it comes from `gx_attrs`, not from the layout. For `F32X3`, `v0.w` reads 1.
- A texgen from the position or normal in a `PNMTXIDX` shape uses the vertex's own matrix: `c[A0 + POS]` for a position source, `c[A0 + NRM]` for a normal
  source, then the post matrix. This is what `initEnvelopeAndEnvMapOrProjMapModelData` sets up on the Wii.
- Constants, at most:

| rows | for |
|---|---|
| 4 + 2 + 4 | projection, small numbers, channel colors |
| 40 | 8 lights x 5 |
| 12 + 12 + 3 | texgen and post matrices for 4 units, fog |
| 2 | position scale, texture-coordinate scales |
| 96 | 16 matrices x (3 position + 3 normal) |
| **175 of 192** | 17 spare |

At 20 matrices it would be 199, which is over. Separate normal matrices stay because J3D builds them for uneven scaling and bump scaling.
The skinning part takes about 5 of the 136 instructions: load `A0`, scale, three dot products.

## Vertices the CPU writes

As far as the decompiled code shows, the game does this in one place on models: fur. `CShader::calc` pushes every position along its normal by a length read from a map, once per shell, into a
full copy of the positions. The J3D cluster and skin deformers are compiled in but nothing in the game sets them up. Color-array
animation isn't used either.

- **Any attribute can be replaced at draw time**: point its slot at another buffer with its own format and stride, one entry per vertex in mesh
  order, and leave the rest on the mesh. The file never changes and stays read-only.
- To fill one from per-position data: `out[v] = in[src_pos[v]]`.
- Frame-written streams live in the per-frame vertex budget, double buffered. A float position stream costs 12 bytes a vertex a
  frame. Send `NV097_BREAK_VERTEX_BUFFER_CACHE` after rewriting memory the GPU has read.
- **Fur does this** (`src/fx/misc/fur.cpp`): one slot-1 stream a shape, written when the model is set up, with the way to the tip of the hair, `s16[4]`. The program moves the
  position by way x length of the shell. No per-frame writes, and 8 bytes a vertex in place of 6 or 12 for every shell. `src_pos` finds the vertices
  shared with non-fur shapes (they stay) and gives split vertices one direction.
- Geometry the game builds itself (`GXBegin`, water, ropes) is G05's. It should use the same slots and formats.

Never read the GPU section with the CPU in play. It may be uncached.

## Checks

- `gxb_mesh_validate`: every count, offset and enum. Reads the CPU section only. Runs on every load.
- `gxb_mesh_validate_deep`: every command word, index and matrix row. For tests and for P05, which must run the same checks on its output.
- `python3 tests/mesh/test_mesh.py`: builds a sample, damages it 44 ways and 100,000 random ones, and checks sizes for 32-bit targets.
  Its `build()` is a small reference for the rules above, for one s16 shape.

## Sizes

Fixed: header 96, layout 48, shape 40, batch 20, palette entry 2. A model with one shape, one layout and one batch of 10 matrices has a 224-byte CPU section.

The test's sample is a skinned tube: 32 x 24 quads, 1,536 triangles, 13 matrices in 2 groups, 800 positions and normals (s16), 825 texture coordinates. The two groups
become one batch. GX counts arrays and display lists only.

| source strips | GX bytes | vertices | commands | CPU | GXBM total | |
|---|---|---|---|---|---|---|
| 64 triangles each | 24,128 | 13,216 | 3,296 | 256 | 16,768 | -31% |
| 6 triangles each | 28,224 | 13,216 | 5,216 | 256 | 18,688 | -34% |
| 2 triangles each | 36,736 | 13,216 | 9,248 | 256 | 22,720 | -38% |

The CPU column leaves out the source-position map (2 bytes a vertex; only fur models have it). The sample is kind to us: it is smooth,
so few vertices split. A hard-edged mesh, where most corners need their own vertex, can come out larger than GX. J3D's
run-time objects shrink too: 192 bytes of register list per shape, and fewer group objects.

## What this rests on

| fact | source |
|---|---|
| Attribute type codes, format word, slot count, offset masking | Prime-X `nv2a.c` (`attr`, `emit_vertex_arrays`), xemu `nv2a_regs.h` |
| Bit layout and scale of packed normals | Prime-X `gx_vtx.c` (`put_nrm`), xemu `vsh.c` |
| Indices stop at 65,535; starting past that froze a console | Prime-X `nv2a.c` (`xgx_draw`), xemu's notes |
| A draw takes over 131,070 indices | xemu's notes: 0x0FFFFF tested on a 1.0 console. Our limit is what older xemu accepts |
| Method numbers, 11-bit count, call and return words | xemu `nv2a_regs.h`, `pfifo.c` |
| Copy small segments, call large ones | RXDK `d3d8.h`, comment on `D3DPUSHBUFFER_RUN_USING_CPU_COPY` |
| J3D behavior | Petari at the pinned commit |

**Unverified**, to be settled on a console: that `ARRAY_ELEMENT16`/`32` segments run by a call under RXDK's push buffer (G03); that D3D8 leaves
subchannel 0 on the 3D class, as Prime-X's code assumes (G03); that a cached contiguous block written back once is safe for the GPU to read (S03); the
32-byte vertex fetch line and the size of the cache for already-transformed vertices (from memory; they affect speed only); how many constants
D3D8 keeps for itself (G03, G04).

## Vertices without a position

GX takes the highest index of an array (0xFF or 0xFFFF) for "no vertex" when it is the position's, and leaves that vertex out. `StarManFort.bdl` has some. The converter does the same; for colors, normals and coordinates it is an index like any other.

## Open questions for the census

| question | default until then |
|---|---|
| Are there f32 positions worth storing as s16? | No, keep f32: planets are large and errors show as cracks |
| Do any shapes exceed 65,535 vertices, or lack a first matrix? | Answered by the real disc (P12): no. The largest has 31,536 |
| Do attributes exist that the shape's material never reads (often color)? | Kept: the game swaps materials |
| Are many color arrays one constant value? | Kept, 4 bytes a vertex |
| Would reordering opaque triangles for the vertex cache pay? | Source order. O09 decides with console numbers |
| Which size rule for strips is fastest, not just smallest? | 75%, as above |
| Do models beyond fur need source positions? | None |
