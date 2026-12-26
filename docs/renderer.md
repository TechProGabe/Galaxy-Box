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
