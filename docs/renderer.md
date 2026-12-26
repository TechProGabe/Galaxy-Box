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
| Indirect textures | 4 stages, general | dependent reads, bump offset only | a hand-made version per effect |
| Vertex data | separate index per attribute | one index per vertex | rebuilt on the PC |
| Screen copies | EFB to texture | render to texture, or draw from the back buffer | shared pool of targets |
| Reading depth or color back | `GXPeekZ`, `GXPeekARGB` | stalls the GPU | visibility tests, one frame late |

## Pipeline

**Static models** are converted on the PC. J3D's material packets set GX state as usual; shape draws become "bind buffer,
set matrices, draw indices".

**State** goes through one cache. Only changed registers reach the push buffer, shader constants above all: they were the largest
part of drawing in Majoras-X. Color and depth must be tiled; log it at boot. Opaque packets are already sorted by material in
J3D; keep that order.

**Shaders** are generated once per distinct state and cached. The list of states seen during play is saved
in the title's save folder and prebuilt on the next loading screen, so there is no first-use hitch.

**Lighting and skinning** run on the GPU. The CPU still builds bone matrices.

**Frame**: 640x480, 32-bit color, 24-bit depth. The game's 640x456 image fits inside; the extra lines are
overscan. Widescreen works as on the Wii: the same 640 pixels stretched, with a wider camera and layout. The game
has this built in, so set its own 16:9 switch from the Xbox's setting.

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
| leaves -1..1 | combiner registers stop there, TEV's reach -4..4 |
| 8-bit wrap | GX cuts signed inputs to 8 bits, combiners clamp them |
| compare on computed | one step of rounding can flip it. Compares on textures, colors and constants are exact |
| alpha test pair | the NV2A has one alpha test. Pairs that amount to one test are exact |
| clamp, fog across passes | the frame buffer clamps later than GX would; fog can't follow a multiplying pass exactly |
| indirect | ignored here; those materials need their own version (below) |

The rounding reason is a worst-case bound, not a visible fault: don't paint those pink.

**Constants have no sign**, so the state says for each TEV register whether its value is positive, negative or mixed
(`State::reg`). Mixed costs one step of precision. The tracker must set this from the real values.

**Fog** has its own final combiner words, from `fog_words()`, and expects FOG.a = 1 for no fog.

**Measured with software models on made-up states** (`tests/tev/run.py`, seed 1, 5,000 states a group). The mix is a guess until the census:

| | exact | approximate | of those, rounding only | fallback | more than one pass |
|---|---|---|---|---|---|
| realistic, 1 to 5 stages | 65.4% | 34.5% | 32.8% | 0.1% | 0.3% |
| heavy, 6 to 10 stages, up to 8 textures | 9.4% | 75.8% | 66.1% | 14.7% | 25.1% |

Of the realistic states flagged for rounding only, 96% stayed within 2/255 on every pixel tried; the worst was 5. Heavy states fall back mostly
because they read more than 4 textures and end in a stage that can't be split.

**Not checked on a console.** The combiner model follows the OpenGL extension for this unit and xemu's source. Unknown on hardware:
exact step size and rounding, whether 0.5 is exact in the mux test that compares depend on, and writing to T0-T3, V0 and V1 as spare registers.
`run.py --float` runs the model without rounding, as xemu does.

**Census:** one state per line, the hex of `gxb::tev::State` (`tev.h`), then how often it was seen and a name:
`python3 tests/tev/run.py --states FILE --list`. `tests/tev/materials.txt` is an example. Multiplicities weight the counts.

## Effects that need their own version

| effect | files | approach |
|---|---|---|
| Bloom | `BloomEffect`, `BloomEffectSimple` | quarter-size bright pass and two blur steps using all 4 texture units. The game ships a simple version; consider using it everywhere |
| Water surfaces | `OceanBowl`, `OceanSphere`, `OceanRing*`, `WaterRoad`, `WhirlPool*` | bump-offset stage over a copy of the screen, or scrolling layers if too slow |
| Heat haze, underwater filter | `HeatHazeEffect`, `WaterCameraFilter` | full-screen grid with moved texture coordinates |
| Glass and normal-mapped objects | `NormalMapBase` and users | combiner dot product |
| Fur | `FurDrawer` | fewer shells, chosen by distance |
| Depth of field | `DepthOfFieldBlur` | half-size blur, blended by depth |
| Shadows | `ShadowVolume*`, `ShadowSurface*` | stencil volumes; the game uses alpha tricks because GX has no stencil |
| Pointer depth, sun flare, bright objects | `StarPointerDirector`, `LensFlare`, `BrightObj` | visibility test or a CPU ray, one frame late |
| Mirror surfaces | `MirrorCamera` | half-size target |

## Never guess silently

Anything approximated is counted and logged once with its state. Test builds can draw approximated materials in bright
pink. A state with no translation is a logged error with a plain fallback, not a crash.

## Tests

- TEV to combiners: compare a software TEV with a software combiner model over random states and every state in the census.
- Vertex programs: run generated code in a small interpreter against reference math.
- Screens: frame dumps from test builds, compared by the owner with a Wii or Dolphin capture. Captures stay out of the repo.
