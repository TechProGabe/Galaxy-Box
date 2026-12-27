# Renderer: GX on the NV2A

Start from Prime-X's GX layer (`xbox/src/sdk/gx/`, `xbox/src/hw/nv2a*.c`). The state tracker, vertex-program generator,
combiner generator and fog code don't depend on nxdk and move over. `nv2a.c` is written against nxdk's pbkit
and is rewritten on RXDK's `BeginPush`/`EndPush`.

## The hardware gap

| | Wii GX | NV2A | what we do |
|---|---|---|---|
| Texture stages | 16 TEV stages, 8 textures | 8 combiner stages, 4 textures | merge stages; split into passes when it doesn't fit |
| Lights | 8 per channel, fixed function | vertex program, 136 instructions | generate a program per light and texture setup |
| Matrices | 10 per packet | 192 constants | index the matrix per vertex, larger batches |
| Indirect textures | 4 stages, general | bump offsets, dot products | one way for all: "Bending" |
| Vertex data | separate index per attribute | one index per vertex | rebuilt on the PC |
| Screen copies | EFB to texture | render to texture, or draw from the back buffer | shared pool of targets |
| Reading depth or color back | `GXPeekZ`, `GXPeekARGB` | stalls the GPU | visibility counts, two pictures late: "What the game reads back" |

## Pipeline

**Static models** are converted on the PC. J3D's material packets set GX state as usual; shape draws become "bind buffer,
set matrices, draw indices".

**State** goes through one cache. Only changed registers reach the push buffer, shader constants above all: they were the largest
part of drawing in Majoras-X. Color and depth must be tiled; log it at boot. Opaque packets are already sorted by material in
J3D; keep that order.

**Shaders** are generated once per distinct state and cached. The list of states seen during play is kept
on the hard drive and they are made during the next load, so only a first visit makes them while it plays.

**Lighting and skinning** run on the GPU. The CPU still builds bone matrices.

**Frame**: 640x480, 32-bit color, 24-bit depth. The game's 640x456 image fits inside; the extra lines are
overscan. Widescreen works as on the Wii: the same 640 pixels stretched, with a wider camera and layout. The game
has this built in, so set its own 16:9 switch from the Xbox's setting.

**Where the picture goes (U09).** A TV hides the edges of what it gets, and an Xbox's 640 columns are wider on it than a Wii's. In
microseconds of a 480i line:

| | 640 columns take |
|---|---|
| Wii, 4:3 and 16:9 | 49.63 and 50.81 |
| Xbox with the Conexant or the Focus chip | 52.42 and 53.33 |
| Wii and Xbox, 480p (a line is half as long) | about the same |

So in 480i the game's picture is drawn 608 columns wide at 4:3 (the game's own layouts are 608 units wide) and 620 at 16:9, with the
Focus chip 596 and 608, 4 columns left of the middle; in 480p it keeps all 640. The log's `encoder` says which chip there is. `core::picture_area()` in `include/gxb/video_core.h` has the numbers. The picture isn't
drawn and then made smaller: the GX layer's target (`gx::Target`) scales viewports, scissors, clears and the sources of copies, so it
costs no pass and no memory, and there are 5% fewer pixels. With width and height at 100% and no move it is pixel for pixel as it was.

- A copy of the screen has the size of what was drawn, and the game's 0 to 1 still spans it. Bends are scaled in the same way.
  `tests/nv2a` draws every test page at 600 x 450 too, and both halves of the cells must agree there.
- A copy that is used one to one is as wide as the picture, so its pixels still fall on pixels.
- Clears of the picture aren't at multiples of 16 pixels any more.
- What the CPU draws (loading, options, the crash screen) is not moved. It is inside columns 52 to 588 and lines 39 to 441.

## TEV to combiners

`src/gx/tev/`. Fill a `State`, `canonicalize()` it, look up `hash()`, and `compile()` when it is new. The result is 1 to 4 passes with
the raw combiner words, which texture and coordinate each unit binds, where each constant comes from (`load_const()` per draw), and
the pass's blend, depth, alpha test and write masks in GX's own numbers.

**How stages are saved.** Color and alpha are scheduled separately. Unused results are dropped, so an opaque material pays nothing for
alpha. Copies cost nothing. A product feeding a sum joins it, and two lone products share a stage. With fog off, the last
`a*(1-c) + b*c + d` moves into the final combiner, which does exactly that for free.

**How passes are split.** Only when one doesn't fit. The final color is followed back through stages that just add or multiply:

| material | passes after the first | limit |
|---|---|---|
| opaque | frame buffer times a number or a color, plus the rest | depth is EQUAL after the first pass, so alpha-tested pixels stay out |
| `SRCALPHA` or `ONE` blending, subtract | each adds its share with destination `ONE` | sums that clamp in GX come out too bright, and are flagged |
| other blends, or the last stages subtract, bias, scale or compare | none | plain fallback with an error code |

`overlap` is set where a split draw goes wrong if it overlaps itself: anything blended or without depth writes.

**What isn't exact** gets reason bits (`why`) and a worst case (`max_error`, in 1/255 steps):

| reason | hardware limit |
|---|---|
| rounding adds up | results are 8 bits plus a sign, rounded once more than GX does; about one step per multiplying stage, so 3 in a row can exceed 2 |
| leaves -1..1 | combiner registers stop there, TEV's reach -4..4. The last stage's alpha is cut to 8 bits as in GX if it is only a sum that can pass 255 and is tested |
| 8-bit wrap | GX takes the low 8 bits of what a stage reads as a, b or c. A register that the draw came with is exact (below); of what an earlier stage left, combiners clamp a negative value to 0 |
| compare on computed | one step of rounding can flip it. Compares on textures, colors and constants are exact |
| alpha test pair | the NV2A has one alpha test. Pairs that amount to one are exact. So are those that let a range through or all but a range: two selects, 3 stages, give every alpha outside it one value, and the test is for "not that one". Only where the stages for it are missing, or for stranger pairs, is it wrong |
| clamp, fog across passes | the frame buffer clamps later than GX would; fog can't follow a multiplying pass exactly |
| indirect | offsets times a matrix are drawn ("Bending"). Any other kind leaves the picture in place |

The rounding reason is a worst-case bound, not a visible fault: don't paint those pink.

**Constants have no sign**, so the state says for each TEV register whether its value is positive, negative or mixed
(`State::reg`). Mixed costs one step of precision. The tracker must set this from the real values. That is for registers read as d, which keeps the sign.
As a, b or c the processor takes the low 8 bits (`load_const()`: 300 is 44, -94 is 162), so they are exact, and a register that is only read so has no class in
the canonical state. One that is read both ways needs two constants; if there is no room for both, one has to do (`loose`), as more passes would be worse.
A d above 255 still counts as 255.

**Beside the Wii's with the disc's materials** (`tools/owner/colors.py`, nine stages): this was what made some things too bright (a boss's shell, Lumas) and a room's walls
nearly black: registers of -94 or 821 read as a, b or c. An unclamped color past 255 and a d past 255 are there too, but on 104 and 30 pixels of 72 pictures and 6 of 255 off at most, so nothing is done for them.

**Fog** has its own final combiner words, from `fog_words()`, and expects FOG.a = 1 for no fog.

**Measured with software models on made-up states** (`tests/tev/run.py`, seed 1, 5,000 states a group). The mix is a guess until the census:

| | exact | approximate | of those, rounding only | fallback | more than one pass |
|---|---|---|---|---|---|
| realistic, 1 to 5 stages | 65.4% | 34.5% | 32.8% | 0.1% | 0.3% |
| heavy, 6 to 10 stages, up to 8 textures | 9.4% | 75.8% | 66.1% | 14.7% | 25.1% |

Of the realistic states flagged for rounding only, 96% stayed within 2/255 on every pixel tried; the worst was 5. Heavy states fall back mostly
because they read more than 4 textures and end in a stage that can't be split.

**On the real disc's materials** (P12, `run.py --states` with the census of the owner's disc): 1,077 different states, 7,892 materials. **None falls back, none needs a second pass**, 1.92 combiner stages
on average, 8 at most. 1,479 materials are exact. With random inputs 5,972 are off by 1 or 2 of 255 at most, 1,321 by 3 to 8, and 447 (97 states) by more than 32, nearly all of those from "8-bit wrap" and "leaves -1..1": whether
their real inputs ever get there has to be seen in the picture. 1,025 materials have an indirect stage.

**Not checked on a console.** The combiner model follows the OpenGL extension for this unit and xemu's source. Unknown on hardware:
exact step size and rounding, whether 0.5 is exact in the mux test that compares depend on, and writing to T0-T3, V0 and V1 as spare registers.
`run.py --float` runs the model without rounding, as xemu does.

**Census:** one state per line, the hex of `gxb::tev::State` (`tev.h`), then how often it was seen and a name:
`python3 tests/tev/run.py --states FILE --list`. `tests/tev/materials.txt` is an example. Multiplicities weight the counts.

## Vertex programs

Code: `src/gx/vp/` (API in `vp.h`). One program per distinct state, made on the console the first time the state is seen:
`vp_resolve` turns GX state into a 40-byte key with nothing in it the code doesn't depend on, `vp_hash` finds it in the cache, `vp_generate`
writes the program. `vp_put_*` turn GX values into constant rows. The input state uses GX's own numbers and the list of up to 4 coordinates
the pass reads, because an NV2A program has only 4 to give.

**Memory**: 20 bytes of counters. The caller lends 25,600 bytes of scratch per `vp_generate` call. A cached program needs 16 bytes an instruction.

### Constant rows

Fixed for every program, so changing programs resends nothing. `VpProgram.reads` lists the rows a program uses.

| rows | for |
|---|---|
| 0-3 | projection with the viewport folded in |
| 4 | 0, 1, point size, 2^-pos_frac |
| 6-9 | material 0, ambient 0, material 1, ambient 1 |
| 10-33 | 8 lights x position, direction, color |
| 34-45 | attenuation of lights 0-3, then 4-7: rows a0, a1, a2, k0, k1, k2, one light per lane |
| 50-52 | fog |
| 60-71, 72-83 | 4 units x texgen rows, 4 units x post rows |
| 84-131, 132-179 | 16 position matrices, 16 normal matrices, `c[A0 + row]` |
| 5 | fur: how far along its stream a shell is, `vp_put_shell` |
| 46 | the size of the picture that is bent, for what is behind the eye |
| 47-49, 53-57, 180-191 | free |
| 58-59 | D3D8's: it writes the viewport there unless given `D3DSCM_NORESERVEDCONSTANTS` |

Texture-coordinate scales have no row: `vp_put_unit` folds them, and the post matrix where it can, into the unit's own rows. D3D8 also writes rows 0
and 1 when it selects its built-in pass-through shader; send the projection again after that.

### Length

Counted by `tests/vp`, which fails if one grows. Prime-X's generator is given where it was run on a similar state (its position has no scale step).

| state | instructions | Prime-X |
|---|---|---|
| unlit, 1 texture, one matrix, float position | 9 | |
| unlit, 1 texture, skinned s16 position | 11 | 15 |
| 1 light, 1 texture | 25 | 29 |
| 2 lights, 1 texture | 29 | 35 |
| 3 lights, 2 textures | 34 | 45 |
| 3 lights with angle and distance curves, 2 textures | 52 | 74 |
| 2 lights, environment map and 1 texture | 31 | |
| 2 lights, a highlight on channel 1, 1 texture | 47 | |
| 8 lights, 4 texture matrices | 62 | 83 |
| 8 lights with both curves, 4 texture matrices, exponential fog | 100 | doesn't fit |
| the same 8 lights plus 8 highlights | too long: lights are left out | |

Linear fog adds 1 when `vp_put_fog` finds it is a straight line in view depth: near and far are the camera's, depth range 0 to 1, and the
fog ends within about 250 times the near distance. Otherwise 3. A constant texture matrix adds 1 or 2.

What costs an instruction for nothing: a channel the pass's combiners don't read (clear its bit in `VpState.colors`), and spot or distance
curves that are 1 everywhere (`vp_put_light` reports them; pass its answer in `ang_one` and `dist_one`).

Every program with the same matrix kind and position scale computes the position with the same operations, so the passes of one draw get the same depth.

### Approximations, all reported

| what | then |
|---|---|
| Longer than 136 instructions, or out of registers | the highest-numbered lights are left out until it fits (`VpProgram.lights_dropped`). Without lights every state fits |
| Embossing (`GX_TG_BUMPn`) | the coordinate it would shift, unshifted |
| Texgen, lighting or color from an attribute the vertex lacks | (0, 0, 1), a normal facing the camera, white |
| `GXSetFogRangeAdj` | not applied |
| A state GX doesn't have | an error code and a plain program: position only, white |

Not reported, known to differ from GX: lit colors keep fractions where GX rounds each light to 8 bits (87% of outputs equal, 13% off by 1 of 255, 0.15% by 2);
exponential fog is exact at vertices, not per pixel; where q is 0, GX halves s and t and clamps them to -1..1, we divide by it;
a light exactly at a vertex gives no diffuse light, where GX without attenuation gives full.

### What the state layer has to set (G03, G05)

- Execution mode program, constants addressed 0..191, `NV097_SET_TRANSFORM_PROGRAM_CXT_WRITE_EN` 0.
- Fog unit: LINEAR with `FOG_PARAMS` (2, -1, 0). `oFog.x` is the amount of fog **color**; the factor is then 1 - `oFog.x`, 1 for no fog, clamped per pixel.
- `oD1` reaches the combiners only with `NV097_SET_SPECULAR_ENABLE`, and its alpha only if the light control keeps separate alpha.
- `oPts` counts only with point parameters enabled; otherwise the fixed point size wins.
- Outputs a program doesn't write hold leftovers. The combiners must not read a unit or color the pass didn't ask for.
- A program stores x, y in pixels of the target, z in depth units, w. Viewport changes only touch rows 0-3 (and fog's).

### Where the hardware facts come from

| fact | source |
|---|---|
| Instruction encoding, one constant and one input per instruction, paired ILU results only in r1, outputs already divided by w, missing input components read 0, 0, 1, fog unit setup | Prime-X, drawing on consoles |
| 0 x infinity = 0 in MUL and MAD, RCC's range, `oD` clamped to 0..1, `oPts` and `oD1` rules, leftovers in outputs | xemu's source. **Not checked on a console by us** |
| Rows 58-59, rows 0-1 | RXDK's D3D8 source |
| DPH; RCC for the divide (Prime-X uses RCP); packed normals reading w = 1 isn't relied on | Microsoft's instruction set, xemu. **Not drawn with on a console yet** |
| GX's formulas | Dolphin's software renderer |

Whether some instruction orders stall is unknown to us; the counts above are what we optimize. O10 can measure it.

## GX state layer

`src/sdk/gx/` defines the GX and GD functions the game links against (card G05). [calls.def](../src/sdk/gx/calls.def)
lists every one: done, done in part, rightly nothing, or a stub that logs its name once.

```
GX calls (api, frame) ─┬─ SDK copy of the registers ─┐
GD calls (gd) ─ game's display lists ── run_list ────┼─► hw: GX registers + dirty bits ─► draw ─► push buffer
GXPosition.., raw FIFO bytes (stream) ───────────────┘      vertices ─► ring ───────────────┘
```

- **One path for state.** Calls, lists and FIFO bytes all end in the same register image. As in the SDK, some registers
  are written at once and some with the next draw, and a list changes the chip but not the SDK's copy of it.
- **A word is sent only if the GPU doesn't have it.** Dirty bits decide what is worked out again; then every state word and
  constant row is compared with what was last sent. In the random test that is 58 words a pass instead of 331.
- **Draws join** when nothing changed and the primitive is a list (quads, triangles, lines, points).
- **Vertices** go to the ring as floats, whatever the format. Streams are big-endian, as GX reads them; arrays set with
  `GXSetArray` are the game's own memory, so little-endian. Quads, fans and strips are drawn as they are.
- **Several passes:** up to 16 primitives of a draw that reads the frame buffer are drawn one by one through all passes.
  Larger ones go pass by pass, which is wrong only where the draw overlaps itself, and are logged (`tev_overlap`).
- **Textures** are `GxbTexture` records ([texture.h](../include/gxb/texture.h)); the pointer in the `GXTexObj` leads to one. The
  sampler words come from the game's `GXTexObj` by the converter's rules. Any other pointer (a screen copy, texels made by the CPU)
  is asked of the driver.

### What the driver has to provide (G03)

[backend.h](../src/sdk/gx/backend.h) is the contract: push-buffer room, fences, the vertex ring, textures by pointer, copies.
The layer writes NV097 methods itself. The driver owns the targets, `CONTROL0`, the depth format and presenting. Order:
`gx_set_driver`, `gx_set_target`, then the game's `GXInit`.

Until there is a driver every call is safe: state is kept, draws and copies are dropped, waits return at once. The log says so
once (`stub: gx: no_driver`, through `gxb_log_stub`), and so does every other note.

- Call `GXFlush()` before anything else uses the GPU, `gx_state_lost()` after it. `gx_constants_lost(0, 2)` if only
  D3D8's viewport rows were overwritten.
- Call `gx_poll()` once a frame or from the vertical blank: it runs the draw-done and draw-sync callbacks. In the game
  `gxb_frame_steps()` does, through `GXWaitDrawDone()`, when the picture before the current one is done.
- `gx_load_slot` and `gx_draw_mesh` draw converted meshes with GX's current state (G06).

### Memory

| what | bytes | where |
|---|---|---|
| List of programs | 47,104 | start of the block the game gives `GXInit` for the FIFO ("Programs made while a stage loads") |
| TEV programs | 49,136 | the same |
| Vertex programs | 40,960 | the same |
| Scratch for the generator | 25,600 | the same |
| Vertex ring | 524,288 | the driver's, contiguous (ledger line `frame.ring`). Its last 3,072 bytes are the palettes of the fonts |
| Static data | 13,787 | no single object over 6 KB |
| Code and constants | 134,291 | in the program: 68,185 for this layer, 66,106 for the TEV and vertex program generators |

The FIFO block has 163,840 bytes, of which 162,816 are used; the Wii has 512 KB (`GX_FIFO_SIZE` in `GameSystem.cpp`). The caches drop the program that was unused longest. Programs are copied into the push buffer, so
one may be dropped while the GPU still draws with it. The ring is cut into 8 parts with a fence each; a part is written
again only when its fence has passed. Its size comes from counting the game's own drawing in the source, not from a
measurement: `gx_stats.ring_bytes` and `ring_waits` will tell.

**Vertices written while the GPU runs.** It fetches them by lines of memory and keeps the lines. Whatever starts it in the middle of a picture (a visibility count,
`GXDrawDone`, `GXFlush`, a full segment of the push buffer, a fence) lets it fetch the end of the last vertices, and with it memory where the next ones aren't written
yet. On the console single corners of later shapes then came from what lay there before (G17). So after each start the next vertices begin at least 128 bytes on, and the GPU
forgets its lines (`NV097_BREAK_VERTEX_BUFFER_CACHE`) before it draws them. Swapping the pictures is such a start too, so no line lives longer than a picture.

### Programs made while a stage loads

Card G16. A new state costs a moment when it is first drawn, so what a stage needed is noted, kept on the drive, and made during its next load.

**What a new state costs**, x86 instructions on the made-up console: 7,700 to make the TEV state canonical, 9,400 to compile it, 27,500 for a usual vertex program. All of it is about 45,000, some 0.1 ms.
Not every program is that cheap. On a Mac, over 1,500 random states each, the longest TEV state took 9 times the middle one and the longest vertex program 50 times: 6.7 million instructions, with
more lights than fit. That is several milliseconds for a single program.

**The made-up stage with 120 objects**, the same program started twice with the drive kept:

| | first visit | second visit |
|---|---|---|
| made while the stage draws | 12 TEV, 3 vertex | 0 |
| most in one picture | 11 | 0 |
| made while loading | 0 | 13, up to 8 a picture |

- **The first visit** makes programs as they come up, as before. They are in the list a minute later at the latest, or when the next stage loads.
- **The list** (`shader_list.cpp`) has what programs are made from: raw TEV states and `VpKey`s, 52 to 292 bytes each, and which of the last 96 stages needed them. Never the programs, so a list from an older build
  can't put a wrong one on the GPU. If those bytes get another meaning, `LIST_VERSION` has to change. It takes 46 KB. When it is full, the stage that wasn't visited for longest goes.
- **The files**, `E:\TDATA\<title id>\shaders\0.bin` and `1.bin` (`src/port/shaders.cpp`): a save goes over the older one, with a number and a checksum. A power cut leaves the other. If both are gone, the list starts
  again, and nothing else is lost. The settings' thread does the work, never while the game saves. In developer builds a script neither reads nor writes them, as with the settings.
- **Main makes them** between two pictures, 8 at a time, fewer if they are long. It stops when a stage's programs would push each other out of the caches.
- `gx_stats.made_early` counts them, `tev_misses` and `vp_misses` only what drawing had to wait for.

### Not as on GX

A normal build logs only the first inexact TEV state of a run. A developer build logs each of the first 128 once, when it is first drawn, with its model or layout
and its material, as `gx: state HASH OFFSET: bytes`: the state (joined, it is a line for `tests/tev/run.py --states`), why it is inexact and by how
much at worst, the TEV registers, the constants, the channels with their colors, and every light they use.

Each is logged once, by name, with its values ([notes.def](../src/sdk/gx/notes.def)): a mesh that blends by alpha and sets a constant one, unless only its first layer matters, indirect stages of a kind the game doesn't have, Z textures other than
`clearEfb`'s constant one, coplanar offsets, line and point texture offsets, the copy filter, copy gamma,
repeating a linear texture or the padded side of another, a `TEXnMTXIDX` that isn't the vertex's own matrix. Fog set by a display list is
worked back from the registers, which hold about 11 bits of it.

`gx_set_census` writes each TEV state as a line for `python3 tests/tev/run.py --states FILE --list`.

`python3 tests/gx/run.py` checks all of it on a PC (`--sanitize` too): random calls against a slow reference on a small model of the
NV2A, the same calls with everything sent again, evictions, a ring that wraps under a slow GPU, lists, and that every call in
Petari's source is listed and has Petari's signature. The builds use Petari's headers directly; `libc.h` evens out its C headers, whose `uint32_t` is another
type than in `src/gx/`. The model checks words, not pixels: nothing here has run on a console yet.

## The driver

`src/nv2a/` (card G03) puts the layer's words into Direct3D's push buffer. `driver.cpp`, `copy.cpp` and `tiles.cpp` don't know Direct3D
and also build on a PC; `device.cpp` is the console's half. It runs only in `GXB_GFX_TEST` and `GXB_START_GAME` builds.
Nothing of it has run on a console yet.

### What Direct3D still does

| when | calls |
|---|---|
| start | `Direct3D_SetPushBufferSize`, `CreateDevice`, `GetDesc` of the buffers, `SetWaitCallback`; `BlockUntilIdle` and `SetTile` only if the tile check fails |
| every draw | `BeginPush`, `EndPush` |
| now and then | `KickPushBuffer`, `InsertFence`, `IsFencePending` |
| every frame | `Swap`, `GetBackBuffer2` |
| when the game ends | `SetGammaRamp`, for a black screen |
| when the game asks what can be seen | `BeginVisibilityTest`, `EndVisibilityTest` (which kicks), `GetVisibilityTestResult` two pictures later |

No Direct3D state, draw or clear. None of these sends a method the layer keeps a copy of. Anything new that does must stand
between `GXFlush()` and `gx_state_lost()`, as the screen copy does.

**Room is asked for before a primitive, never inside one.** When `BeginPush` passes the end of a 32 KB segment, it writes a fence of
Direct3D's own first (`0x1D70`, `0x1D90` twice), whatever was pushed before. Between a primitive's begin and end the chip refuses such
methods, and Direct3D answers the chip's error with `int3` in its interrupt code, where the console stopped with nothing in the log (G17). So
`draw.cpp` puts all of a primitive into one chunk of 512 words, and cuts longer strips and lists between two triangles. All three chip
models refuse a state method inside a primitive. In the graphics test the error stands on the screen; all other builds write it to the
log and go on (`src/hw/chip_error.cpp`, [testing.md](testing.md#logs-on-the-console)).

**A texture begins on a multiple of 128 bytes.** The chip answered an address on a multiple of 64 with a data error, seen on the console
(G17). Screen copies are rounded up to it, because the next one lies right behind. The layer leaves out a texture that lies elsewhere, or
whose rows aren't of 64 bytes, and notes it once (`tex_place`).

**The GPU can't call.** The push buffer knows a word to call commands elsewhere (address, bit 1 set) and one to come back (`0x00020000`). O09 used them for the models'
index lists over 32 words. On the console the game's first picture with two such lists stopped the chip at the second call: it does come back from the first, but
the active bit of its subroutine register stays set, so the next call counts as one inside a call, an error (`0x3228` = `0x2.......`, `0x324C` = the
first call's address with bit 0 set). Linux's nouveau knows it of the NV20 (commit `ee508b821c20`), and Direct3D's `RunPushBuffer` only jumps, there and back.
xemu clears the bit and shows nothing. So all commands are copied: on the console the title and the file select pushed at most 100,136 bytes a
picture and never waited for the GPU. A jump back written into a list's end would do for one use at a time only, and the same model is often drawn several times. All three
chip models refuse a call.

### Buffers and waits

| what | bytes | ledger line |
|---|---|---|
| Push buffer, kicked every 32 KB | 1,048,576 | `push` |
| Vertex ring | 524,288 | `frame.ring` |
| Two color buffers and depth, 640 x 480 x 32 bits | 3,686,400 | `video` |
| Screen copies | up to 1,781,760 | `copies` |

All write-combined, taken once at the start. Nothing is allocated per draw.

- The CPU is at most one frame ahead: `present()` waits for the frame before the one just sent.
- A picture is shown by `gxb_frame_show()` after its game steps, not when it is drawn, because the game may copy the screen until then.
  It is 640x456, in the middle of the 480 lines (`gxb_video_place`).
- Our own wait loop polls the fence, and in the game sleeps through the OS layer in between, so that other threads run. Direct3D's `BlockOnFence` forgets all but its newest 64 fences.
- `gxb_mem_gpu_sync()` runs once a frame, before the first word. Textures and meshes that are written in the middle of a frame need `gx_data_written()` before the draw that shows them. Movies
  didn't have it: on the owner's console they had flashing dark dashes, more where something moved, and more in the lower part of the picture. That is what lines of 32 bytes look like that are still in
  the processor's cache: the chip shows the picture before in those places, and what was decoded last is what the cache still holds. So the chip doesn't seem to see that cache.
  Two programs fit: nxdk's `pbkit.c` says of a word for the chip, written through the cache, that it only works with a `wbinvd` after it, and Direct3D does the same once when it starts.
  The made-up console looks at each texture and vertex that the chip reads (`tests/console/written.h`), and every tool that plays on it says who wrote what is still in the cache. The call costs one more `wbinvd` in each frame with a new picture. How long that takes is in the log, `cache ... us` in the line `gpu: frame`.
- Every 600 frames the log has the most of everything (push-buffer bytes, how far the GPU was behind, ring, cache time, copies) and each
  wait with its frame, length and reason: push buffer full, fence, frame, flip, other. 96 waits are kept, the rest counted.

### Tiles

Color and depth are 32-bit, linear, with a pitch of 2,560. Direct3D sets the tiles; we read them back from the memory
controller and from the graphics unit's copy, for both color buffers and compressed depth. If they are wrong the log says so, we set them once ourselves
and check again. If that fails too, drawing goes on without them and `nv2a::tiled` is false.

### Screen copies

`src/nv2a/targets.cpp`. `GXCopyTex` draws a quad from the back buffer into a linear texture in the pool (`copies`, 1,781,760 bytes) and is
found again by the game's pointer. All of it is push-buffer work in order with the draws, so the CPU never waits and a copy may come in the
middle of a picture. Copies are made by drawing code, so two game steps for one picture don't make more of them.

**Formats.** A copy takes no more bits than GX's own:

| GX | kept as | bytes for 640x456 |
|---|---|---|
| RGB565 | R5G6B5 | 583,680 |
| RGB565, to be bent ("Bending") | linear like the others until a console has shown that it draws into a swizzled surface; then R5G6B5, swizzled, 512x512 with the last lines repeated | 583,680; 524,288 |
| I4, I8, `CTF_A8`, `R8`, `G8`, `B8`, `R4` | 8 bits, read back in all four channels | 291,840 |
| IA4, IA8, `RA4`, `RA8` | 8 bits and 8 bits of alpha | 583,680 |
| RGBA8 and the rest | 32 bits. Over half the pool (a whole screen): R5G6B5 with dithering, alpha reads as 1, which no effect looks at | 583,680 |
| Z8 and other depth | 16 texels of zero, "as near as can be", logged once. No effect of the game asks any more: next section | 64 |

Intensity is GX's `(66 r + 129 g + 25 b) / 256 + 16`. Half size averages 2x2. All but the one to be bent are linear: clamped, no mipmaps, which is how the game reads
every one of them. The screen is 640x456 at line 12 of 480; what a copy asks for beyond the target repeats the edge.

**The pool.** Large copies fill it from the bottom, small ones from the top. When it is full, what the picture hasn't used goes first, oldest
first; then what it has both made and read; last what it read from an earlier picture, because that can't be taken again. A copy nobody has read
yet never goes: the new one is dropped and logged. A draw with a copy that is gone logs `tex_unknown`. Textures of the pool are asked
for again after every copy and every picture, so one that stays bound counts as used.

**What the game says** (`include/gxb/gpu.h`, in patches): `gxb_copy_bends()` before a copy, whether it is for bending. `gxb_copy_done()` after an effect's last read, so its memory serves the next effect of
the same picture. `gxb_copy_again()` shrinks an earlier copy. `JUTTexture(w, h, format, true)` has no memory for texels that only a copy would write.

| who | copies | when | becomes |
|---|---|---|---|
| `CaptureScreenDirector`: water, indirect effects, mirrors, wipes, pause (`ScreenPreserver`) | 640x456 RGB565 | every picture, or once and then held | kept. Exact as on GX when held, in 512 columns when made to be bent |
| `ScreenAlphaCapture` in `fillSilhouetteColor` | 640x456 alpha | every picture | not made: the shadows are in the stencil |
| `WaterCameraFilter` | 640x456 RGB565 | camera under water | kept, given back |
| `BloomEffect` | 640x456 RGBA8; 320x228, 3 of 160x114, 2 of 80x57 RGB565; 160x114 I8 | bloom areas | the first in 16 bits; the others drawn by `src/fx/post`, given back |
| `BloomEffectSimple` | 320x228, 2 of 160x114, 2 of 80x57 RGB565; 160x114 I8, R, G or B | bloom areas | drawn by `src/fx/post`, given back |
| `ScreenBlurEffect` | 640x456 RGBA8; 320x228 Z8 | blur areas, read in the next picture | 16 bits; 8 bits that say what was far |
| `DepthOfFieldBlur` | 320x228, 2 of 160x114 RGB565; 128x2 R; 320x228 Z8 | areas and demos | drawn by `src/fx/post`, given back, without the last two |
| `MR::drawFullScreenBlur` (`CenterScreenBlur`, Mario) | 128x64 RGB565 | while it lasts, read in the next picture | shrunk from the screen's copy: the game draws it below the picture, where we have no lines |
| `MarioActor` cold water, raster scroll | 115 strips of 640x4 RGB565 and two `GXDrawDone` | effect | one whole copy, no wait; each line samples its own middle |
| `MarioActor::captureScreenBox` | a box around Mario, RGB565, clears alpha | two states | kept, given back |
| `CollisionShadow` | 160x160 alpha | that kind of shadow | kept |
| `NormalMapBase` | 128x128 RA8 | each draw | kept |
| `GalaxyMapController` | 320x228 RGB565 | once, held | kept |

**Cost**, counted on the model: silhouettes, both blooms, the screen's copy and both blurs in one picture are 18 copies, 1,109,376 pixels and
1,438,080 bytes at one time. With the water filter in place of the blooms it is up to the whole pool, because what earlier pictures left stays until its
room is needed; nothing of the picture itself has to go. An ordinary picture has only the first row: 262,144 pixels. The log's
600-frame report has the most bytes, the most pixels in a picture, and how many copies went early.

`tests/targets` runs random copies and draws against a slow reference, checks who goes when the pool is full, and draws the pause, the blur,
the blooms and the silhouettes through the game's own classes.

**Only a console can show** whether it draws into 8-bit and 8+8-bit surfaces next to a 24-bit depth buffer, how it rounds to 16 bits, and what the
pixels cost. The test program's page SCREEN COPIES has a cell for each. If a format fails, its surface and texture are one line in `targets.cpp`.

### Effects over the whole picture

`src/fx/post/post.cpp` (`include/gxb/post.h`): bloom, depth of field and what the screen blur needs. The game's classes keep their settings,
fades and places in the picture; their patches replace only the drawing.

**Small pictures never touch the screen.** GX can only draw into its frame buffer, so the game draws each step of a blur over a corner of the
picture, copies it out and puts the picture back. `gxb_draw_into()` draws straight into the pool: half the pixels, and no saved picture. A pass takes
up to four samples, one for each texture unit, where the game takes one.

**Depth is never read.** The Wii copies its depth buffer into a texture. Whether the NV2A's texture units can read a compressed depth buffer is
unknown, so the depth test does the sorting: quads over the whole picture that pass only where the scene is as far or farther write how
much blur there is into the frame buffer's alpha, and the blurred picture is blended by that alpha. The game's ramp is 8 bits of depth through a
table of 128; it becomes up to 5 levels, each but the first a quad. The usual ramp (242 to 248) needs 4. If the graphics test's cell DEPTH READ is right on a
console, one quad can replace them all: `read_depth` in `src/nv2a/targets.cpp`.

| effect | what is drawn | passes | pixels | texture reads | estimate |
|---|---|---|---|---|---|
| `BloomEffectSimple` | halves to 160x114, bright parts at 80x57, one ring of 8 | 8 | 433,200 | 478,800 | 1.3 ms |
| `BloomEffect` | the same first steps, rings of 12 at 160x114 and 36 at 80x57, then the saved picture and both in one | 21 | 1,109,298 | 1,700,880 | 2.6 ms |
| `DepthOfFieldBlur` | halves to 160x114, one ring of 4, the levels, the blend | 7 | 1,276,800 | 456,000 | 2.8 ms |
| the same, with the widest ramp | | 8 | 1,568,640 | 456,000 | 3.6 ms |
| `ScreenBlurEffect` | the last picture blended in, two copies for the next | 4 | 948,480 | 948,480 | 2.4 ms |

The estimate is `tests/fx`'s, not a measurement: for each pass the longer of 4 pixels a clock at 233 MHz (2 with more than two textures) and the
bytes it moves at 3.2 GB/s, which is half of what the memory can do, and 20 us for each change of target. Depth counts as if it weren't compressed. An
effect that is off sends no words and holds no memory. All four together would be 8.8 ms and 897,408 bytes.

**The setting** Bloom (`gxb_bloom`): full is the game's. simple leaves out the second drawing of the bright models and the saved picture: bloom areas glow as
`BloomEffectSimple` makes them, 1.3 ms and 433,200 pixels instead of 2.6 and 1,109,298. off draws neither, nor the bright models.

**Never two at once.** `ImageEffectDirector` has one current effect, which fades out before the next starts, so the dearest picture has 3.6 ms of these, not 8.8.

**Not as in the game**: sizes, rings, thresholds and strengths are the game's, and so are the pictures, within 0.1 of 255 on average for the simple
bloom, 1.3 for the other and for a depth of field with the widest ramp. The depth levels are the only thing simplified. The screen blur was made for
one step a picture. With more, its strength is taken to that power (`gxb_fx_trail`), so trails last as long in time. Its first picture has nothing to
blend and draws nothing.

### Shadows and constant alpha

GX has no stencil, so the game counts its shadow volumes in the frame buffer's alpha, copies that out and darkens the picture where it isn't 0. The NV2A has
one, in the same words as depth. In `src/sdk/gx/draw.cpp`, switched by three patches (`gxb_stencil` in `include/gxb/gpu.h`):

| what | on GX | here |
|---|---|---|
| `ShadowVolume*`: box, sphere, cylinder, ovals, line, flat model | behind the scene: back faces add 4 to alpha, front faces subtract 4 | the same draws and the same depth test; the stencil counts up and down, color and alpha aren't written |
| Mario behind a wall (`drawSilhouette`) | alpha 0x90 where Mario is behind something | the stencil is set there |
| what no shadow may fall on, drawn after the volumes | `GXSetDstAlpha(1, 0)` | the stencil goes to 0 with the draw, no extra pass |
| `fillSilhouetteColor` | alpha copied to a texture (291,840 bytes), one quad with a compare | one quad where the stencil isn't 0, which also clears it. Not drawn if nothing was marked |
| `CollisionShadow` | alpha: box added and subtracted, triangles, blended by alpha | the same, in alpha |
| `ShadowSurface*` | blended pictures of a shadow | the same; nothing special |

The volumes count what lies behind the scene, so the camera may stand in one and the near plane may cut one. A volume must end before the far
plane, as on GX. GX counts to 63, the stencil to 255. A pixel that fails the stencil test always keeps its value: RXDK's Direct3D says the chip
otherwise drops pixels too early.

**`GXSetDstAlpha`** writes one number in place of the fragment's alpha. The NV2A can't, so such a draw is split: color without alpha, then alpha alone,
as a blend with the constant color's alpha or, for 0, with nothing. The last part writes depth. A draw that blends by the alpha that is there gets its color first, and
goes primitive by primitive, or, if it is the kind that adds nothing where alpha is 0, lets only the first fragment of each pixel through by a mark in
the stencil. Nearly everything solid is drawn with 0 over alpha that is 0 already: the layer knows when all of it is and draws
once. `FallOutFieldDraw` says so itself, since only it knows. With an alpha test the alpha part takes two draws, or one for 255. Who needs this in the game:
`FallOutFieldDraw`, `CollisionShadow`, `MarioSearchLight`, `VolumeModelDrawer`, `MarioActor`'s special draws; ordinary objects and the shadows need none.

**Cost** by `tests/fx`'s count (see above), 640x456: the quad is 291,840 pixels, 0.8 ms, and nothing without shadows; on GX it was a copy more. The volumes: 13 on hills
383,370 pixels, 1.0 ms; 160 at once 3,042,588 pixels, 7.6 ms, 640 draws. That counts every pixel as 8 bytes of depth and stencil, which compression and the
chip's early test should beat. Large volumes cost most: 90 as tall as the picture on one spot are 24 ms.

**Only a console can show** whether the early depth test and the stencil get along. The test program's cells PASS COUNTS and FAIL COUNTS count the same volume in
the two ways the chip has. If only the second is right, `gx_stencil_on_fail` in `src/sdk/gx/hw.cpp` becomes `true`: volumes then count where the depth test fails.

### Water

Card G11. Code: `src/fx/water/`, `include/gxb/water.h`, and the patches of the classes below. Tests: `tests/fx/water`. No console has drawn any of this yet.

The common ones first. Which levels hold these objects is in the game's files, so the kinds of level are what the code says.

| class | where | what it asks of GX |
|---|---|---|
| `OceanBowl`, `OceanBowlBloomDrawer` | seas in a bowl; bloom in HeavenlyBeachGalaxy and OceanRingGalaxy | 25x25 points moved by the CPU, 4 stages, 5 textures, one of them a copy of the screen, bent |
| `OceanRing`, `OceanRingBloomDrawer`, `OceanRingPipe` inside and outside | rivers along a rail, water in tubes | 4 stages, 4 textures, bent. The inside of a pipe bends a texture by itself |
| `OceanSphere` | round seas; SkullSharkGalaxy and TearDropGalaxy have their own numbers | the same, on a ball |
| `WaterRoad` | roads of water in the air | near: 5 stages, 5 textures, writes depth. Far: 4 stages, nothing bent |
| `WhirlPool`, `WhirlPoolAccelerator` | whirlpools, funnels | as the ring |
| `WaterCameraFilter` | the camera under water | the whole picture bent, tinted by depth |
| `MarineSnow` | specks under water | one texture, blended |
| `WaterPlant` | sea grass | plain, and the only one with fog. Nothing changed |

There is no class for fog in water: the filter's tint does that.

**The contour**, the thin pale line on every surface, is where half the sum of two wave textures equals 20 exactly (`GX_TEV_COMP_R8_EQ`). That works because
the chip's combiners round to 8 bits. An emulator that computes them in floating point shows no line.

**Waves stay on the CPU.** The chip's vertex programs have no sine, and one surface has a few hundred points. The points go straight into the vertex ring, once each, 24 bytes,
and a list of indices joins them, where the game sends each point twice for each pass:

| what | ring, bytes | the game's own calls | instructions to draw | the game's own calls |
|---|---|---|---|---|
| `OceanBowl` | 15,000 | 57,600 | 164,613 | 1,192,976 |
| `OceanSphere` | 34,704 | 165,984 | 273,757 | 2,773,345 |
| `OceanRing` | 45,720 | 151,200 | 144,201 | 1,574,345 |
| `WaterRoad` | 20,280 | 74,880 | 152,029 | 864,477 |
| `WhirlPool` | 4,200 | 12,000 | 114,964 | 168,759 |
| `MarineSnow` | 71,616 | 260,160 | 130,328 | 11,304,851 |

The instructions are a PC's, with the test's own chip in them, so only their ratio says something. With bending, the bowl above water takes two passes and is drawn in 24
strips, one after the other, or its waves would blend in the wrong order: 542,645.

**Screen copies**: the one the game takes for everything that bends (512x512 in 16 bits). Water needs no other, so the pool's peak stays 1,438,080 bytes with blur or bloom.

What it costs, from `python3 tests/fx/water/run.py`, by the rule above. **An estimate, not a measurement**, with the bending counted:

| what | time | | what | time |
|---|---|---|---|---|
| bowl | 1.6 ms, near 2.1 | | road over the whole picture | 3.8 ms, 2.4 at 16:9 |
| bowl from below | 0.9 ms | | road, far | 2.5 ms |
| bowl's bloom | 0.8 ms | | whirlpool, funnel | 0.3, 0.5 ms |
| sphere | 1.0 ms, tear 1.2 | | 40 plants | 0.2 ms |
| ring | 1.0 ms, near 1.1, far 0.1 | | marine snow | 0.1 ms |
| ring's bloom | 0.5 ms | | filter under water | 1.9 ms |
| pipe outside, inside | 1.0, 0.6 ms | | no water | 0: no pass, no word |

Two steps in one picture draw the same as one; waves move once a step.

**Not as in the game**: the far parts of a ring move, where the game shows a still display list.

### Freeing what the GPU reads

The GPU is a picture or two behind. `gxb_gpu_let_go(start, bytes)` (`src/hw/gpu_free.cpp`) comes before memory with textures or meshes is
given back: before a heap is destroyed (`HeapMemoryWatcher`, `MoviePlayerSimple`) or emptied (`PlayerHeapHolder`), and before an archive or a file goes
(`JKRMemArchive`, `FileHolderFileEntry`).

- **It waits only for the draws that used that memory.** `draw.cpp` keeps, for each 64 KB, the number of the next fence at the last draw that used
  something there (4 KB, one store for the vertices and one for each texture of a draw). A scene ends after `GXDrawDone`, so its archives and
  heaps go without a wait, though main draws the loading picture meanwhile. A new fence is only made when none covers the last use.
- **It runs on the thread that frees.** The scene worker (priority 17) runs only while main sleeps. If main sleeps inside the layer, waiting for
  the GPU with a draw half done, the worker tries again 0.2 ms later. A more important thread takes priority 17 for the call, because it may
  have stopped main in the middle of a draw. All waits sleep, and none of them needs main to go on.
- **What goes by address is told:** the copies' pool, the textures and palettes that are set, names in the program caches and the
  log, and the GPU's vertex cache. Programs themselves don't depend on addresses.
- Nothing may be drawn from the memory once the call is made. A texture that is still set is reported as `tex_unknown`.
- Single frees of other memory (`delete` of a `JUTTexture`'s own texels, say) aren't covered: the GPU reads only converted textures and
  meshes, which lie in archives and files.

A wait is one line in the log: `gpu: 812 us until it was done with 4096 KB`. `tests/targets` (`free`) runs main, the worker and a loader on slow
GPUs that check each draw's vertices and texels when they get there: 500 scene changes without a wait or a leftover block, and 60 each at four
speeds without the `GXDrawDone`. Without the call the same test counts hundreds of reads of freed memory. `tests/mem` changes 500 scenes
with the game's own `HeapMemoryWatcher`: each heap is announced before it goes, and the next scene starts at the same address.

### When the GPU hangs

The wait loop never gives up, so the watchdog sees that no frame comes. Its report and the crash report have `[gpu]` lines: what the driver waited for,
the chip's status registers, and the push-buffer words around the place the GPU has reached (`[gpu]>` marks that line).

### The test program

`GXB_GFX_TEST=1 python3 tools/build.py` makes an XBE with fifteen pages instead of the game: a spinning lit model, blend factors, logic
operations, alpha compare, fog and light, texture formats, sampling, TEV with depth, screen copies, water, depth with stencil and alpha, bent pictures and fur, visibility counts, a skinned mesh, and what characters are made of: a second color with its own alpha, a shine, textures looked up by light and by normal. It uses no game data.

In every cell the left half is drawn by the feature and the right half is the answer, worked out by the CPU and drawn as
plain rectangles. **They must look the same**, except in DEPTH READ, where either answer is news. The text below says what else to look for. The last line has frame time, CPU
time, waits, push-buffer bytes and the tile check. A or right: next page. Left: back. L + R + Back + Black: dashboard. Pages turn
by themselves until one is turned by hand.

The page WATER has the strips, the contour and the specks in cells, and below them an ocean with everything at once: its frame time is what that costs.

### Checks on a PC

`python3 tests/nv2a/run.py` runs the real driver, layer and test pages against a model of the chip:

- Every header, method and value is checked against `methods.inc`, made from xemu's `nv2a_regs.h`. Two methods missing there come from envytools and nxdk.
- Random draws under a GPU that is slow, fast or in between equal a slow reference, and equal a run that sends everything again.
  No state word goes twice. About 1 constant row in 200 does: one that changed and changed back.
- Fences, a wrapping and a full push buffer, frame pacing, the hang report, right and wrong tiles, copies.
- What the game asks of the picture: the same answers in the same steps under a quick and a slow GPU, one to four steps a picture, and no wait.
- Which side is the front comes from the game's own shadow box (`ShadowVolumeBox::drawShape`): with `GX_CULL_BACK` the middle of the picture has the depth of the
  near side. And the ring and the tube, which are closed, look the same without culling. The ring was inside out until the owner saw it.
- All fifteen pages are drawn by a software renderer and both halves compared. `--pictures DIR` saves them as PNG.

The model can't show speed, tile and cache behavior, the chip's rounding and mipmap choice, or whether Direct3D does what we think.

## What the game reads back

On GX the game stops the chip at a point of the picture (a draw-sync token) and reads single pixels, `GXPeekZ` and `GXPeekARGB`. Three classes do:

| who | reads | for | here |
|---|---|---|---|
| `StarPointerPeekZ` | depth under each pointer | where star bits fly, what the pointer is on, what it does to snow, plants and the camera | planes one behind the other at that pixel; the count says how many are in front of the picture |
| `BrightObjBase`, for the lens flare | alpha at 17 places of a disc that it draws into alpha, at the depth of the sun or a bright object | how bright the flare is, where it is, or that there is none | the 17 points themselves, no disc |
| `TalkPeekZ` | depth at the speech balloon | nothing: no code uses the answer | not asked |

Mario behind things, bloom and depth of field don't read: they draw. `GXPeekZ` and `GXPeekARGB` still exist, have no answer and log it.

`src/fx/query.cpp` ([gxb/query.h](../include/gxb/query.h)) asks by the chip's count of pixels that pass the depth test. The points write nothing.

- **Points**: point i of a group of six is drawn 2^i times, so the bits of one count are the points. 17 points: 3 counts, 157 vertices.
- **Depth**: 128 planes from the nearest to the farthest, each 7% further away than the last, and 128 more close around the last answer. The distance is right
  to 0.2%, or 4% in the first picture after a jump. 2 counts and 256 vertices for a pointer.
- **When**: an answer is looked for only once `GXWaitDrawDone` has waited past its picture, as the game does before every picture anyway. That is two
  pictures later, in the same game step however quick the GPU was, and never a wait of its own. Until then, and in the other steps of a picture, the last
  answer holds. After four steps without a new question there is none: the thing isn't drawn any more.
- **Nobody is called back.** Whoever asked keeps the question's number and looks. A scene that is gone leaves nothing behind that could be written to.
- Sixteen bright objects and two pointers ask 52 counts a picture; 256 are kept.

**Only a console can show** that a point of size 1 is one pixel to the chip, and that it counts where nothing is written. The test program's page
VISIBILITY COUNTS shows both.

## 2D: layouts, text, J2D

The game's own nw4r and J2D code runs on the GX layer. The port adds `src/sdk/layout/`, called by small patches through `gxb/layout2d.h`.

| part | what it does |
|---|---|
| `tpl.cpp` | `TPLBind`, `TPLGet`. Binding twice does nothing, so `TexMap::ReplaceImage` always calls it. A missing texture or one without a record is fatal |
| `check.cpp` | Walks a `.brlyt`, `.brlan` or `.brfnt` once when it is opened. A broken file is fatal, with the reason and the byte |
| `glyphs.cpp` | Gathers a string's glyphs, up to 32 to a `GXBegin`. Written out when the sheet changes, when `CharWriter::SetupGX` runs and at the end of `Print` |

The checks cover what the game would follow, index or loop on, not whether a picture makes sense: a position that isn't a number still opens. An infinite texture
rotation is refused, because the game's sine never returns from it.

### Text

- A glyph's four coordinates are floats, not 16-bit fractions. For sheets with power-of-two sizes the values are the same, and the GX layer has a fast path for floats.
- No state is set per glyph. One sheet is one draw however long the text; a change of sheet costs one draw.
- UTF-16 and the game's tags need no patch: the tool leaves a tag's bytes in place and the code reads them as bytes.

### TEV setups

What `lyt::Material` makes when a file has no stages of its own, and some made-up stages. All go through the TEV cache, all in one pass:

| material | result |
|---|---|
| 0 or 1 texture, with or without two colors and vertex colors | exact |
| 2 textures, with two colors | exact; with vertex colors too, close (off by 3 of 255 at most) |
| 3 or 4 textures | close: off by 3 to 6 |
| mask, highlight, doubled detail, alpha test, added to the screen, compare | exact; three textures and a mask, close (3) |
| **5 to 8 textures** | **falls back**: the NV2A has 4, and a sum that is then blended can't be cut in passes |
| indirect stages | bent as on GX ("Bending") |

Whether the game's files hold any of the last two rows shows in the census, once S06 can open them.

### 4:3 and 16:9

The game does all of it. A layout is 608 units wide in both. With the widescreen flag the game narrows panes marked for it to 0.75, picks archives ending in `16x9`, and uses 832
for the 3D view's width. What the port must add: set the flag before the game starts, never change it while it runs, and pick the matching video mode (S08).

### Sharpness

- **Down:** the game draws 456 lines. Show them one to one, 12 black lines above and below in 480. Then integer positions hit texel centers and no row of a glyph
  is a mix of two. Stretching 456 to 480 would blur every line of text.
- **Across:** 608 units become 640 pixels, as on the Wii, so columns do mix. Filtering stays on, and panes are not moved to whole pixels: slow movements would jerk.
- **Offset: none.** The NV2A samples at pixel centers, as GX does. Direct3D 8's half pixel is Direct3D's, and the driver doesn't use it.

The chip cuts positions to 1/16 pixel. If a console shows seams or uneven rows, try 1/32 in `gx_set_target` first.

### Cost and memory

A made-up menu of 100 panes and 500 glyphs, from the chip model: 130 `GXBegin`, 100 draws, 2,400 vertices, 11,552 bytes of push buffer, 56,320 bytes of vertex ring. No
program is made after the first frame. A pane needs at least one draw, because each loads its own matrix.

On a Mac, not a console: 500 glyphs through GX take 46 us one by one as the Wii's code sends them, 30 us with floats, 13 us gathered.

The glyph buffer is 1,664 bytes, static. The checks and `TPLBind` keep nothing. The code is about 13 KB, nearly all of it the checks.

## 3D: J3D models

Card G06. The game's J3D runs as it is: joints, skinning, material animation, `DrawBuffer` and its order. Changed is what touches vertices.
Patches in `port/patches/src/JSystem/J3D*` and its headers, our code in `src/sdk/model/`, reached through `include/gxb/model.h` (Petari's files don't see `src/`).

| J3D | here |
|---|---|
| A shape's display list for each matrix group | `J3DShapeDraw` keeps the mesh, the shape's and the batch's number, and calls `gx_draw_mesh`. No GX display list of vertices exists |
| `J3DShapeMtx::load` through FIFO writes | `gx_load_slot` for each entry of the palette, up to 16. A shape with user data (skinned environment maps) also loads its texture matrices, once: vertices bring their own matrix |
| `mVcdVatCmd` | one empty list for all shapes. The mesh's layout goes with each draw |
| A material's `MDL3` list | made once from `MAT3` when the file is opened: `calc(j3dDefaultMtx)`, which includes `calcCurrentMtx()`, then `makeSharedDisplayList()` |
| `addTexMtxIndexInDL` | notes which texture coordinates get a matrix number; no list is rewritten |
| Vertex arrays | gone. `J3DVertexData` has the first position and normal as floats, for the mirror's camera |

Material lists are still GX lists that the layer reads on the CPU, once for all models in a row that share a material. The loader makes each on the stack, where the longest fits, and keeps as many bytes on the heap as it
has: 480 for a simple material, where J3D would set aside 2,368, the most that one can need. The source's lists were in the file, also exactly as long as they are. Patches change such a list in place and
never make it longer. Models from `.bmd` files, whose lists are made anew for each model, keep the full size.

**One of each, not two** (M10). J3D had two of each list that it changes while the game runs, and two sets of a model's matrices for drawing, normals and bumps, because the Wii's chip still read one while the
processor wrote the other. Here `GXCallDisplayList` reads a list, and a draw its matrices, before it returns, and the game computes and draws one after the other in the same thread. So both pointers lead to the same memory
(`J3DDisplayListObj`, `J3DMtxBuffer::createDoubleDrawMtx`, `createBumpMtxArray`). The arrays of pointers stay two: `J3DModelX` puts matrices of its own into one of them. If a second thread ever draws, this has to be looked at again.

**Two steps in one picture** (S08) draw nothing twice: `DrawBuffer` holds a model's packets from `add` to `remove`, and a step only computes matrices.
`J3DModel::entry`, which does add packets on every call, is for code that draws by itself; it has to be called once for each picture.

**Rigid environment maps**: the made list has the matrix for the camera at the time of opening, or none if the file asks for post matrices (flag 0x20 in `INF1`).
What the source's `MDL3` has there can't be known without real files. Compare a shiny rigid object with a Wii.

### What it costs

`python3 tests/model/run.py --only cost`: a made-up scene of a sky, 3 planets, 40 things, 60 coins, 12 skinned enemies of 12 joints and a player of 40 joints and 6 materials.
117 models, 288 joints, 87,072 triangles, all in the picture. 306 draws, no program made after the first picture.
The chip model counts what is pushed. A Mac measures the time, so only the ratio says something:

| | push buffer | drawing, on a Mac |
|---|---|---|
| before | 676,796 bytes | 311 us |
| now | 147,020 bytes, and 529,776 that nobody copies | 52 us |

### Cheap draws

Card O09. A real program on the made-up console, x86 instructions counted: a made-up stage with 120 of the game's own simple objects of 12 kinds, one picture.

| instructions a picture | before | after |
|---|---|---|
| All of `GameScene::draw`: 3D, shadow, 2D, the player | 2,285,186 | 964,251 |
| draws | 248 | 143 |
| `J3DShapePacket::drawFast`, 100 shapes | 1,262,170 | 271,043 |
| material and state lists, 81 | 359,448 | 193,543 |
| matrices, 180 | 303,504 | 32,330 |

The budget for this part is 7 ms, 5.1 million cycles. **Instructions aren't cycles**: how long the CPU waits for memory only a console can tell.

- **A batch's commands are copied into the push buffer**, read through the CPU's cache. See "The GPU can't call".
- **A register write that changes nothing ends at once.** Most of a material's list repeats what the material before set, so lists that are alike cost little without merging anything.
- **A picture that changes alone changes only its stage**: no TEV state, no key, no program is looked for. Programs are found by the registers they came from before anything is worked out.
- **Constants go out by row**: only those that changed and that the program reads.
- **Outside the picture, nothing is sent.** A mesh whose vertices all follow one matrix has a sphere (`cull_center`, `cull_radius`). `draw_outside` brings the picture's four sides and the camera's
  plane into the mesh's own space, so stretching and mirroring don't matter. Not with fur, which moves vertices, and not with `GX_CLIP_DISABLE`. The game leaves out whole objects before that.
- **The picture's clear is a clear** (`gxb_clear_picture`), no longer a quad. That also tells the layer that alpha is 0 everywhere. Without it, 97 of 151 draws of the stage went out twice for `GXSetDstAlpha`.

Merging shapes in the converter or recording whole models wasn't needed for this, and neither is done.

## Particles: JParticle

Card G09. The game's JParticle computes particles as it is: emitters, fields, children, animation, color tables. Only drawing changed. On the Wii each particle loads a matrix
and calls a display list. Here `gxb_draw_particles` (`src/sdk/particle/draw.cpp`) draws all particles of an emitter. Patches in `port/patches/`, under `JParticle/`.

- **Vertices are made on the CPU, in view space**, straight into the ring: place, color and texture coordinate, 24 bytes, plus 4 for a second color and 8 for a raw coordinate.
  Nothing is allocated. Color and alpha are in the vertex, so no register changes per particle.
- **Equal emitters join** when their state is the same: the layer sees draws of quads that follow each other.
- **Order is kept.** Particles go out as GX would draw them, also oldest first. Only sums (`ONE` as the destination factor) may be sorted by texture.
- **Flipbooks**: a texture for each particle. If the pictures differ only in where their pixels are, and there is no second texture, a piece of up to 256 particles is one draw with
  an address here and there in its words. Otherwise every change of texture is a draw. See the costs.
- **Ropes** are strips. Lines and points are quads as wide as GX makes them.
- **Alpha compare**: the chip has one test. An emitter whose alpha 0 can't be seen gets `GREATER 0`, which saves pixels and changes none.
- **Heat haze** (an indirect stage) bends the copy of the screen as models do: "Bending".
- **Two steps in one picture** (S08): steps compute, a picture draws once. Particles that point somewhere follow their last axis, which the source updates when it *draws*.
  Drawn every second step, they differ in 0.02 to 5.7 % of the pixels of the tests; all others in none.
- Colors and textures that the source leaves over from the emitter before (ropes whose first particle is hidden) are left over here too.
- **Files are checked** when they are opened (`check.cpp`): sizes, kinds, indices, key order. A broken one is a crash report that says what and where.

### Effects in use

M11, `src/sdk/particle/pool.cpp`. The Wii kept every effect in memory, with its objects and color tables. Here the file stays packed
([its format](prep-tool.md#effects)), and `JPAEmitterManager` takes an effect from a pool when an emitter begins, and leaves it when the emitter ends.

- **The pool** comes from the scene's heap and goes with it: 384 bytes for each emitter that the scene may have (96 to 192 KB for 256 to 512).
  Each manager has its own, since a scene is built while the one before still plays.
- **An effect that isn't there** is unpacked with its group of about 8 KB, and copied and built in its place by the game's constructors. The next one of the same group
  needs no unpacking: the last group stays unpacked, in 12 KB that all share.
- **One without emitters stays** until its place is needed. The one that had none for the longest time goes first. One with emitters never moves.
- **Nothing is left out.** If all have emitters and one more is asked for, the pool gets another 16 KB from the scene's heap, with a line in the log. An empty heap ends in the
  usual report. Raise `kForEmitter` when that line comes up.
- **While a scene loads** the game starts and ends each effect of each thing once, to see if it goes on for ever (`scanParticleEmitter`). So much of the
  pool is filled before the first picture.
- **The log** has a line when the scene is there and one every 600 pictures: emitters, how many effects were unpacked and how long it took, the most in one picture, the most
  effects at once with their bytes, and how many different ones the scene had.
- **The real disc**, by the census: 3,327 effects, 1,226,576 bytes unpacked and 2,754,268 with everything that is made of them; the largest has 3,140, the middle one 800. On the
  made-up console the observatory, two galaxies and the file select unpacked 329 to 521 effects in 25 to 38 ms while they loaded, and none in the first ten seconds of play.
  At most 11 different ones had emitters at once, about 10 KB. Not measured: a boss, a crowded place, a real console.
- What the game sees is the same: emitters in the same order, the same random numbers.

`tests/particle` (`pool`) starts and ends emitters of 200 effects 3,000 times in a small pool and in one that holds all: the same particles, the same pictures.

### Why not a vertex program

A program could turn one particle into four corners. Each of the four vertices would need the middle, size, sine and cosine, color and corner: 40 bytes, 160 a particle against 96.
It would save about 55 of a billboard's 190 instructions, but each emitter would load a program of its own, and the layer would need a second kind of vertex program.
The CPU's way writes less memory. The chip's point sprites end at 64 pixels.

### What it costs

`python3 tests/particle/run.py --only cost`, 1,000 particles in one emitter unless it says otherwise. Draws, words and bytes are from the chip model. Instructions are what the Mac's
CPU retired for drawing (ARM). There was no console.

| particles | draws | push buffer, words | ring, bytes | instructions |
|---|---|---|---|---|
| billboards | 4 | 48 | 96,000 | 131,000 |
| turned, upright, directed | 4 | 48 | 96,000 | 141,000 to 172,000 |
| points, lines | 4 | 48 | 96,000 | 152,000, 212,000 |
| pointing where they fly | 4 | 48 | 96,000 | 217,000 |
| the same, crossed | 4 | 68 | 192,000 | 248,000 |
| ropes, 10 of 100; crossed | 10; 20 | 64; 132 | 48,000; 96,000 | 197,000; 388,000 |
| flipbook, a random picture each, added | 4 | 798 | 96,000 | 220,000 |
| flipbook, a random picture each, blended | 12 | 5,408 | 96,000 | 428,000 |
| the same, but one picture is of another format or size | 753 | 6,406 | 96,000 | 2,987,000 |
| 50 equal emitters | 7 | 66 | 96,000 | 329,000 |
| 50 emitters of 10 kinds | 50 | 512 | 96,000 | 479,000 |

A step costs 106,000 to 237,000 instructions, and there can be two in a picture.

**On the Xbox, an estimate.** From the compiled Xbox code: the longest way through the loop for one particle, by kind, with turning, without crossing or a moving texture. A cycle for each
instruction, one more for four-wide ones and for ones that also read memory, 18 to 36 for divisions and roots.

| kind | instructions | cycles | 1,000 at 733 MHz |
|---|---|---|---|
| billboard | 190 | 248 | 0.34 ms |
| upright | 198 | 266 | 0.36 ms |
| point | 209 | 266 | 0.36 ms |
| directed | 253 | 422 | 0.58 ms |
| pointing where it flies | 398 | 718 | 0.98 ms |
| line | 501 | 760 | 1.04 ms |

Memory comes on top. A particle is read from about 5 cache lines. If each cost 200 cycles, which is an assumption, that would be 1.4 ms; the loop prefetches the next particle, so most
of it should overlap with the work. Without any help from that, lines and pointing particles would be over 2 ms. Only a console can tell. The GPU's fill cost isn't in this either.

**Over the limit**: the row with 753 draws, at some 4,000 instructions a draw. It needs pictures of different formats or sizes, chosen by chance, blended in order.
Whether the game has such an effect can only be seen in the real files.

## Fur, glass, haze, mirrors

Card G13. Code: `src/fx/misc/`, `include/gxb/misc.h`, the bending in `src/sdk/gx/draw.cpp`, `src/gx/tev/` and `src/gx/vp/`. Tests: `tests/misc`.
Numbers of pictures are of 255, from the chip model against GX's rules. No console has drawn any of this yet.

### Who needs it

From the game's code. Which levels hold these objects is in the files, so the kinds of level are what the code's names say.

| what | who | where |
|---|---|---|
| The screen, bent (`IndDummy`) | Power Star, capsule cages, shock waves, assembly blocks, breakable objects, rails, ice, Boos, beams, Tamakoro, some characters; particles; 2D | nearly every level: the first to get right |
| Haze over the whole picture | `HeatHazeEffect`, in haze areas | lava, desert |
| Water filter | `WaterCameraFilter` | the camera under water |
| Water | its own classes | card G11, by the same bending |
| Fur | `HoneyBee`, `HoneyQueen`, `Dodoryu`, `Unizo`, `JumpSpider`, the bee suit; planets and map objects with a material named `Fur` | bee levels, grass planets, some bosses |
| Mirrors | `MirrorActor`, `SimpleMirrorObj`, `MirrorReflectionModel`, `MapObjActor` | only in a mirror area |
| Normal maps | `SimpleNormalMapObj`, `NormalMapTestObj` | few objects |
| Textures the CPU writes, no other need | `SnowFloor`, `SnowFloorTile` (12 layers with a random texture) | snow |

### Bending

GX reads offsets from one texture, multiplies them by a 2x3 matrix and adds them to the coordinate of another. There is one way for models, 2D, particles
and the screen's haze: the state layer sees the stage and does the same on the chip. Nobody has to call anything.

- **Two offsets** (every use but one): the chip's bump environment. The offsets' texture is in one unit, the picture in the next.
- **Three offsets** (normal maps): two dot products, three units. They count from the picture's corner, so the coordinate isn't added.
- **The texels are changed once**, in place, the first time a texture is read for its offsets: the chip wants signed bytes in blue and green.
  Archives that share such a texture (`ONE_WAY` in [texture-format.md](texture-format.md#record)) share the changed texels.
- **A model's texture that only bends** and has no transparent texel is stored as G8B8, blue and green alone. If something draws it all the same, the log says `ind_drawn`.
- **A texture that is also drawn** is in the pack twice (`BOTH` in [texture-format.md](texture-format.md#record)), and each use reads its own. The bubble that brings Mario back is such a
  one: its ring bends and is seen, and with one form its clear edge was drawn as half a square of blue.
- **One map for both in the same draw** (two materials of the game's layouts): `split_maps()` gives the offsets a map number that nothing uses, which reads the same registers.
- **If the converter didn't see both uses**, the second form lies in a block of 64 KB (`frame.bends`). A texture that was drawn first keeps its texels and gets a copy for bending. One
  that bent first keeps the offsets, since the GPU may be reading them, and the picture gets the copy. That is impossible for 565 and 8888 textures, whose offsets
  take a color's place, and when the block is full: the log says `ind_shared` then. `gxb_texels_copy()` makes such a copy ahead of time.
- **A picture seen from the front** (the copy of the screen on a surface in space): the chip doesn't divide a bent coordinate by its q. The vertex program puts q
  into the place of w, so it is right between vertices too.
- **The matrix's registers are in the order 00, 01, 11, 10** (blue to s, blue to t, green to t, green to s), and the chip divides a signed byte by 128, not 127.
  xemu's `pgraph.c` and the numbers of Direct3D's `D3DTSS_BUMPENVMAT` say the first; the console showed both (GB21). Until then ours were 00, 01, 10, 11, so what
  green moves went the wrong way: only up and down in the water, and by 7.5 pictures in BEND FAR, whose half square of difference was the 128.
- **At 0 it costs nothing**: a matrix of zeros turns the stage back into a plain one.
- **The chip's matrix goes from -8 to 8, 8 itself not** ([Microsoft on `D3DTSS_BUMPENVMAT00`](https://learn.microsoft.com/en-us/windows/win32/direct3d9/d3dtexturestagestatetype)).
  More is a data error that stops the chip: the console refused 12.65 at 0x1B6C. For most textures 8 is eight times the whole picture. The copy of the screen has
  coordinates in pixels if it is linear, so there it is 8 pixels at the largest offset, and the game's files ask for up to 128. So the copy that draws bend is
  swizzled, where 1 is the whole picture and no bend comes near 8 (`bend_copy` in `nv2a.h`; a console showed it as it should be, GB22). `CaptureScreenDirector`
  says before each copy whether it is that one (`gxb_copy_bends()`).
- **512 columns for the screen's 640.** A swizzled texture has powers of two for its sides, and 1024x512 would be 1,048,576 bytes, which the pool doesn't have beside a
  picture's other copies. 512x512 is 524,288, less than the linear copy. What is seen through it is a little softer from left to right, a mirror on the floor
  and the full-screen blur too. Copies that are shown as they are (pause, wipes, camera cuts) and the underwater filter's (6.4 pixels at most) stay linear and sharp.
- **A swizzled surface has as many bits for depth as for color**, also when there is no depth. The console stopped at 0208 = 09090223, which is 565 with Z24S8
  (GB19). Direct3D's source (RXDK-Libs, `GetSurfaceFormat` and `SetRenderTarget`) says so and writes 565 with Z16, depth's place 0, depth's pitch the color's, and
  0208 after pitch, places and size. So does `targets.cpp` now. A linear surface may differ: ours do, on the console. The chip model refuses what the console refused.
- **Page 12 of the graphics test tries three ways**: 565 with Z16, 8888 with Z24S8 (1,048,576 bytes; known to work on a console from nxdk_pgraph_tests), no swizzled
  surface. What it tries is in `E:\UDATA\<title id>\bends.txt` before the first draw, and a start that finds it there begins with the next. **X** shows the next one.
- **The last way out**: any other copy that is bent by more than 8 pixels moves by 8 in that picture and is swizzled from its next copy on, one line in the log. For
  something that isn't a copy, the matrix is cut and the log says `ind_far`.

| The game's own effects that bend the screen | matrix | most a GX offset can move it | over 8 |
|---|---|---|---|
| `WaterCameraFilter` | 0.05 | 6.4 pixels | no |
| `OceanBowl`, `OceanRingDrawer` | 0.1 | 12.7 | from an offset of 80 of 127 |
| `WaterRoad`, `WhirlPool` | 0.2 | 25.4 | from 40 of 127 |
| 175 materials in the game's files: haze, glass, bubbles, particles | | 128 | 149 of them, with the offsets in their textures |

Where it isn't GX:

| what | by how much |
|---|---|
| Offsets have 8 bits and a filter's fractions, GX's matrix 11 | the picture is at most 25 off, next to edges, and 0.16 on average |
| A triangle that passes under and behind the camera | wrong where it is seen, 37 on average for one quad of 2,000 units, 0.16 when it is cut in 10 strips |
| Vertex colors, alpha and fog on such a surface | straight in the picture, not in space |
| A second bent texture in the same draw with a q of its own; a bent coordinate with perspective that isn't projected | the same |
| Coordinates wrapped before the offset, offsets below 8 bits, a coordinate as the matrix, the stage before added | not bent, logged as `ind_kind`. The game's code has none; its files may |
| The screen's copy has 512 columns | 0.3 to 0.8 on average in `tests/misc`, up to 69 next to hard edges, in at most 0.6 % of the pixels by more than 8. From a copy as soft, GX is 0.2 to 0.5 away |
| Compressed offsets | not bent, `ind_format`. The converter never compresses textures that a model's, layout's or effect's file uses as offsets, nor those that a `.btp` in the same archive puts there |
| Offsets that the converter didn't mark, in a picture that archives share | not bent, `ind_not_marked`, because changing the texels would change them for everybody. The converter's rule missed one, then: `tools/owner/measure.py` says so |

### Fur

The game draws a furry shape many times, each a little larger, from a copy of all positions for each shell. Those copies came from display lists that
converted models don't have, and took 6 or 12 bytes for each position and shell.

Now there is **one stream a shape, 8 bytes a vertex**, made when the model is: the way to the tip of the hair, from the normal and the `*Length.bti` map. The vertex
program goes along it by a length, in constant row 5. The converted mesh already has all it needs (`src_pos`), so the format didn't change. Clones share the stream.

**How many shells** (`gxb_fur_layers`): as many as the game wants, at most 16, but

- no more than a hair has pixels, plus one, since closer shells can't be told apart, and
- all fur of a picture together gets 1,000,000 pixels, and at least two shells each. Such a pixel moves about 16 bytes, so that is 5 ms at 3.2 GB/s, of the 28 ms for a picture.

With fewer shells each stands for several of the game's, with their colors and holes combined. All shells: at most 3 off with float positions; with 16-bit ones, a quarter of a unit in the
test, 542 of 48,942 pixels are more than 6 off, 0.06 on average. 3 of 6 at 1,600 units: 6.3 on average, 2.7 brighter.
2 of 6 at 3,000: 9.6 and 1.7. The two shells a far animal keeps can go over the budget only if very many fill the picture.

### Normal maps

`NormalMapBase` writes a ramp of light into a texture and reads it by the normal: three offsets, above. The CPU-written textures (`gxb_texels_tiled`) are put in the chip's order in place and
need 192 bytes more. The game's own tiling function writes only the first 2 KB of the ramp, so it has bands on a Wii too; they are kept.
Compared with GX, 77 to 91 pixels of 8,738 are more than 8 off, 0.05 on average.

### Mirrors

In a mirror area `GameScene::drawMirror` draws the scene from behind the mirror into the back buffer, copies the screen, clears depth and color, and the real picture follows. That works
as it is. The mirror reads the same copy that haze uses, which is taken again later in the picture, so there is **no second texture**. It costs the scene drawn once more; half
the size would save pixels, but needs another copy of 145,920 bytes and isn't what the Wii shows. A flat mirror is 0.4 off on average and
up to 106 next to hard edges, about 1 % of its pixels by more than 6, all from the copy's 512 columns.

### Screen copies and the pool

All of this reads one copy: 512x512 in 16 bits, 524,288 bytes, which the 1,438,080 bytes at the pool's peak already have in them. So fur, normal maps, haze and mirrors need nothing more
together with bloom or blur. Only `NormalMapBase` has a small one of its own, 128x128, 32,768 bytes. If the pool is ever full, the oldest copy that has been read goes first, as before.

### Cost

`python3 tests/misc/run.py --only cost`: passes, pixels and bytes from the chip model, times by the rule in `tests/fx/scene.h`: 4 pixels a clock, or 3.2 GB/s if that takes longer. **An estimate, not a measurement.**

| what | passes | pixels | time |
|---|---|---|---|
| Fur's manager, no fur in the level | 0 | 0 | 0 |
| Fur of a ball, 1,600 units away | 3 | 2,337 | 0.01 ms |
| at 700 | 6 | 23,759 | 0.12 ms |
| at 300 | 12 | 267,452 | 1.2 ms |
| at 150, most of the picture | 5 | 611,875 | 3.2 ms |
| Copy of the screen | 2 | 262,144 | 0.51 ms |
| The whole screen bent | 1 | 291,840 | 1.5 ms |
| A mirror, besides the scene itself | 2 | 583,680 | 0.73 ms |
| A normal map on a ball of 26,631 pixels, more than the plain ball | 0 | 0 | 0.05 ms |

Two steps in one picture draw nothing twice: steps only compute.

### Only a console or the real files can show

- The page BENT PICTURES, FUR of the test program: how the chip divides offsets, whether q in the place of w is exact, dot products, the shell stream.
- Times.
- Whether a material has a kind of indirect stage that isn't drawn: the log's `ind_` lines.
- Whether `*Density.bti` and `*Length.bti` are what the code expects, and how fur looks from far away next to a Wii.

## Effects that need their own version

| effect | files | approach |
|---|---|---|
| Bloom | `BloomEffect`, `BloomEffectSimple` | done: "Effects over the whole picture" |
| Water surfaces | `OceanBowl`, `OceanSphere`, `OceanRing*`, `WaterRoad`, `WhirlPool*` | done: "Water" |
| Heat haze, underwater filter | `HeatHazeEffect`, `WaterCameraFilter` | done: "Bending" |
| Glass and normal-mapped objects | `NormalMapBase` and users | done: "Normal maps" |
| Fur | `FurDrawer` | done: "Fur" |
| Depth of field, screen blur | `DepthOfFieldBlur`, `ScreenBlurEffect` | done: "Effects over the whole picture" |
| Shadows | `ShadowVolume*`, `ShadowSurface*` | done: "Shadows and constant alpha" |
| Pointer depth, sun flare, bright objects | `StarPointerDirector`, `LensFlare`, `BrightObj` | done: "What the game reads back" |
| Mirror surfaces | `MirrorCamera` | done as on the Wii: "Mirrors" |

## Never guess silently

Anything approximated is counted and logged once with its state. Test builds can draw approximated materials in bright
pink. A state with no translation is a logged error with a plain fallback, not a crash.

## Tests

- TEV to combiners: compare a software TEV with a software combiner model over random states and every state in the census.
- GX state layer: `python3 tests/gx/run.py`, see above.
- Driver and test pages: `python3 tests/nv2a/run.py`, see "The driver".
- The whole game with a made-up pack, through Direct3D's own library and the driver: `python3 tests/console/run.py`. To look at its
  pictures: `tools/play.py`. See [testing.md](testing.md#pictures-without-a-console).
- 2D: `python3 tests/layout2d/run.py` draws made-up layouts, animations, fonts and tags with the game's nw4r and J2D code on the chip model, in 4:3 and 16:9, and
  compares with a renderer of its own. Then it opens about 7,800 broken files under the address sanitizer. `--seed` picks others, `--pictures` keeps the images.
- 3D: `python3 tests/model/run.py` draws made-up converted models with the game's J3D and `DrawBuffer` on the chip model and compares with a plain renderer of its own: rigid,
  skinned with 2 to 15 matrices a batch, strips, billboards, lights, registers, environment maps, every kind of animation, models that share data. It loads every model and
  animation of the made-up packs, then 12,000 damaged files under the address sanitizer. `--seed`, `--pictures`, `--only`.
- Particles: `python3 tests/particle/run.py` runs the game's JParticle on made-up effect files twice: as Petari has it on a small GX renderer of the test's own, and with our drawing on the
  chip model. It compares the pictures: every kind of particle, blend, child, animation and 30 random effects. Then two steps a picture, broken files under the address sanitizer, and costs.
  `--seed`, `--random`, `--pictures`, `--only`.
- Effects and shadows: `python3 tests/fx/run.py` draws made-up scenes with the game's own effect classes on the chip model, in 4:3 and 16:9, one and two steps
  a picture, and compares with GX's rules in plain loops. For shadow volumes it works out for each pixel whether the point seen is in one: on a planet, on hills, with the camera
  inside, over the near plane, 160 at once. It prints passes, pixels, texture reads and bytes for each effect. `--pictures`, `--only`.
- Fur, glass, haze, mirrors: `python3 tests/misc/run.py` runs the game's own classes on made-up models and compares with a small GX renderer of the test's own, in 4:3 and
  16:9. `--only cost` prints what each effect takes. `--pictures`, `--only`.
- Vertex programs: `python3 tests/vp/test_vp.py` runs generated code in a small interpreter against reference math.
- Screens: frame dumps from test builds, compared by the owner with a Wii or Dolphin capture. Captures stay out of the repo.
