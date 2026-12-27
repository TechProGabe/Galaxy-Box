# Texture format (GXBT)

How textures are stored for the NV2A, and how the PC tool picks a format. Written by `prep/core/src/conv/tex/` (P04), used by P05 and P06 for
textures inside other files, read by G03, G05, G07 and G09. A change to the record raises its version.

A converted texture is a 64-byte **record** for the CPU and **pixels** for the GPU. Nothing is converted at load, and there is one copy.

## What was decided

| question | choice | why |
|---|---|---|
| Register values | Stored ready to send | No tables or branches at load. The renderer still builds its own when the game changes a wrap mode or filter |
| Palettes | Applied on the PC; the stored texture has none | One format path, and DXT is smaller. See open questions |
| CMPR | Blocks copied | Same ends, same indices: nothing is lost. The NV2A mixes the two middle colors 2:1 where GX mixes 5:3 |
| I4 and I8 | `AY8`, or gray DXT1 with alpha taken from blue | GX returns intensity in alpha too, and so do both of these. `Y8` returns 1 |
| Lossy or not | Smallest format that passes a quality limit, else the smallest exact one | Below |
| Odd sizes | Scaled to powers of two in 3D; every texel kept in 2D | The NV2A can't repeat, mipmap or compress other sizes |
| Quality numbers | Reported by the tool, not stored | The console has no use for them |

## Record

64 bytes, little-endian, 4-byte aligned. `prep/core/src/conv/tex/record.rs` is the same thing as code, with checks.

```c
typedef struct GxbTexture {
    uint8_t  magic[4];        /* 00 "GXBT" */
    uint8_t  version;         /* 04 1 */
    uint8_t  levels;          /* 05 1 to 11 */
    uint8_t  dropped;         /* 06 top levels left out */
    uint8_t  palette;         /* 07 for P8: 1 IA4, 2 the low half of I4, 3 the high half; else 0 */
    uint32_t flags;           /* 08 GXB_TEX_* */
    uint32_t nv_format;       /* 0C NV097_SET_TEXTURE_FORMAT, DMA channel A */
    uint32_t nv_address;      /* 10 NV097_SET_TEXTURE_ADDRESS */
    uint32_t nv_filter;       /* 14 NV097_SET_TEXTURE_FILTER, with the LOD bias */
    uint32_t nv_control0;     /* 18 NV097_SET_TEXTURE_CONTROL0: on, LOD limits, no anisotropy */
    uint32_t nv_control1;     /* 1C NV097_SET_TEXTURE_CONTROL1: pitch << 16, linear only, else 0 */
    uint32_t nv_image_rect;   /* 20 NV097_SET_TEXTURE_IMAGE_RECT: width << 16 | height, linear only, else 0 */
    uint32_t pixel_offset;    /* 24 from the start of the pixel section; multiple of 128 */
    uint32_t pixel_size;      /* 28 multiple of 128 */
    uint32_t rt_gpu_address;  /* 2C 0 in the file; for NV097_SET_TEXTURE_OFFSET */
    uint16_t src_width;       /* 30 size on the disc, before resizing, padding or dropping levels */
    uint16_t src_height;      /* 32 */
    uint16_t width;           /* 34 size of level 0 as stored */
    uint16_t height;          /* 36 */
    uint8_t  gx_format;       /* 38 GXTexFmt or GXCITexFmt */
    uint8_t  gx_palette;      /* 39 GXTlutFmt, or 0xFF */
    uint8_t  wrap_s, wrap_t;  /* 3A GXTexWrapMode */
    uint8_t  min_filter;      /* 3C GXTexFilter */
    uint8_t  mag_filter;      /* 3D GXTexFilter */
    uint8_t  min_lod;         /* 3E eighths of a level, before dropping */
    uint8_t  max_lod;         /* 3F */
} GxbTexture;                 /* 64 bytes */
```

| flag | bit | meaning for the renderer |
|---|---|---|
| `LINEAR` | 0 | Texture coordinates count texels: scale by `src_width`, `src_height`. Clamp only, one level |
| `PADDED` | 1 | The picture is the top left `src` part: scale coordinates by `src_width / width`, `src_height / height`. Clamp only, one level. The rest repeats the last column and row, so clamping looks right |
| `RESIZED` | 2 | For information. Coordinates need no scaling |
| `ALPHA_FROM_BLUE` | 3 | **The texture unit's alpha is wrong here.** Read this texture's alpha from its blue channel in the combiners' alpha half, which can do that for free |
| `BLACK_HOLES` | 4 | Fully transparent texels are black where GX had a color. Only matters if a material ignores alpha |
| `MIPS_MADE` | 5 | The levels were made by the tool. `nv_filter` and `nv_control0` already use them; the GX fields still say "no mipmaps" |
| `HAS_ALPHA` | 6 | Some alpha is below 255 |
| `BINARY_ALPHA` | 7 | Alpha is only ever 0 or 255. Also set for opaque textures |
| `OFFSETS` | 8 | Offsets, not a picture: the console may write to the texels |
| `BOTH` | 9 | A picture that indirect stages read too. **The record right behind this one has its offsets**, made with `OFFSETS`. The file's own structs lead to the picture; the state layer takes the next record for an indirect stage |
| `ONE_WAY` | 10 | `OFFSETS` of a model that only the state layer rewrites, once and in the same way whatever the material. Archives share these ([Archives](prep-tool.md#archives)), and no other `OFFSETS`: normal maps are rewritten by the game's code too, and in A8R8G8B8 it depends on the material which of three numbers goes |

- **LOD.** The bias is GX's own: 1/32 steps, cut toward zero, -4 to 3.97. Limits are in 1/256 in the register and count from the stored top level, so `dropped` × 8 is
  already taken off. When the game sets limits itself, do the same. Edge LOD, bias clamp and anisotropy have no place here; they stay in the game's struct.
- **Filter.** The NV2A's modes are GX's plus 1. With one level, the mip part is dropped.
- **Reading it on the CPU** from write-combined memory is slow. Copy what you need into the `GXTexObj` once.

## Pixels

| format | code swizzled / linear | bytes a texel | in memory | the texture unit returns |
|---|---|---|---|---|
| DXT1 | 0C / - | 1/2 | 4x4 blocks, row by row | color, alpha 1 |
| DXT5 | 0F / - | 1 | same | color and alpha |
| Y8 | 00 / 13 | 1 | I | I, I, I, 1 |
| AY8 | 01 / 1B | 1 | I | I, I, I, I |
| A8 | 19 / 1F | 1 | A | 1, 1, 1, A |
| A8Y8 | 1A / 20 | 2 | I, A | I, I, I, A |
| P8 | 0B / - | 1 | a number from 0 to 255 | that color of the palette, see [Fonts](#fonts) |
| G8B8 | 28 / 17 | 2 | B, G | B, G, B, G. Only for offsets, if alpha is 1 everywhere. GX doesn't read red there, so nothing is lost |
| R5G6B5 | 05 / 11 | 2 | 16-bit word | color, 1 |
| A1R5G5B5 | 02 / 10 | 2 | 16-bit word | color and alpha |
| A4R4G4B4 | 04 / 1D | 2 | 16-bit word | color and alpha |
| A8R8G8B8 | 06 / 12 | 4 | B, G, R, A | color and alpha |

- **Swizzled**: sides are powers of two. Bits of x and y take turns in the offset, x first, until the shorter side runs out; the longer side's other bits follow.
- **Levels** follow each other with no gaps, largest first, each side halved down to 1. A DXT level is at least one block.
- **Linear**: rows are padded to a multiple of 64 bytes. One level.
- Each texture's pixels start on 128 bytes and are padded with zeros to a multiple of 128.

## Files

A converted file is two: the main one for the CPU, with the records, and a [part](prep-tool.md#archives) at `<path>/pixels` for the GPU block, flagged `FLAG_GPU`.
The part is the **pixel section**: the pixels of all the file's textures, each on 128 bytes. Textures with the same pixels share them. It is
read into the contiguous block in one go. Then, for each record:

```
rt_gpu_address = physical address of the pixel section + pixel_offset
```

That is all there is to do at load, once per record, before the game sees the file (S06).

| file | becomes |
|---|---|
| `.bti` | `ResTIMG` in little-endian, `mImageDataOffset` = 32, then the record: 96 bytes |
| `.tpl` | The SDK's structs in little-endian, one header per entry, then the records from the next 32 bytes to the end of the file. Each header's `data` is the offset of its record, which two may share. `TPLBind` works unchanged. No part if every entry is empty |
| `TEX1` in models, textures in particle files | P05 and P06: the same `ResTIMG`, with `mImageDataOffset` from the struct to its record, and one pixel section for the file |

- In a `ResTIMG` the palette fields are 0, so the game never loads one. `mFormat`, sizes, wrap modes and filters stay as they were, as game code reads them.
  `J3DTexture::setResTIMG` copies the struct and corrects its offsets; that still works.
- So **the image pointer the game hands to `GXInitTexObj` leads to a record, not to pixels**. G05 tells them apart by the magic. Buffers the game makes itself
  (screen copies, the fur maps it builds) hold plain GX texels.
- With the `gx` rule, a `.bti` is only its struct in little-endian and the untouched texels, without a record or a part.

## From GX

Bits are widened by repeating them, as GX does: 3, 4, 5 and 6 bits to 8. Palette indices past the palette read as transparent black and are counted in the result.

| GX | bytes a texel | exact form | usual form | bytes a texel after |
|---|---|---|---|---|
| I4 | 1/2 | AY8, in fonts P8 | DXT1 + `ALPHA_FROM_BLUE` | 1/2, or 1 |
| I8 | 1 | AY8 | DXT1 + `ALPHA_FROM_BLUE` | 1/2, or 1 |
| IA4 | 1 | A8Y8, in fonts P8 | DXT5 | 1, or 2 |
| IA8 | 2 | A8Y8 | DXT5 | 1, or 2 |
| RGB565 | 2 | R5G6B5 | DXT1 | 1/2, or 2 |
| RGB5A3, opaque | 2 | A1R5G5B5 | DXT1 | 1/2, or 2 |
| RGB5A3 with alpha | 2 | A8R8G8B8 | DXT5 | 1, or 2, at worst 4 |
| RGBA8 | 4 | A8R8G8B8 | DXT1 or DXT5 | 1/2 or 1, else 2 or 4 |
| C4, C8, C14X2 | 1/2, 1, 2, plus palette | by the palette's colors | DXT1 or DXT5 | 1/2 or 1, else 2 or 4 |
| CMPR | 1/2 | - | DXT1; DXT5 for colored holes | 1/2, or 1 |

The exact form is by content, not by source: IA8 that is white everywhere goes to A8, one that is solid everywhere to Y8.

### Choosing

1. **A format from the exception list** is used whatever it costs.
2. **CMPR** is copied to DXT1. It goes to DXT5 only for *colored holes*. GX's transparent texel keeps the average of the block's two colors; DXT1's is
   black, which shows as a dark rim once filtered. A hole counts if its color is above 8 in some channel and one of its 8 neighbors is solid. If the
   `ResTIMG` says the texture has no transparency, every hole counts. In DXT5, blocks without a middle color are still copied exactly; the rest are fitted again.
   CMPR never goes above 8 bits a texel, unless the rule is `exact` or `offsets`.
3. **Everything else**: the candidates are all formats that hold every texel exactly, plus these lossy ones:

   | texels | lossy candidates |
   |---|---|
   | opaque | DXT1, R5G6B5 |
   | all four channels equal | DXT1 with `ALPHA_FROM_BLUE` |
   | alpha 0 or 255 | DXT5, A1R5G5B5 |
   | other | DXT5, A4R4G4B4 |

   They are tried by stored size, counted in whole 128 bytes. On a tie the exact one goes first, then the order of the table above. The first that is exact, or passes the limit, is taken. So
   tiny textures are always exact.

**Limit**: PSNR of at least 33 dB for color and for alpha, and at least 22 dB in every 4x4 block. These are starting values, set without having seen the game. The census
and the owner's screenshots should move them.

**Score**: what the texture unit would return, against the decoded source, over all levels, in hundredths of a dB. The color of fully transparent texels doesn't
count, and DXT5 fits a block's ends without them. 9999 means exact. Resizing is scored apart, by scaling back. `Tally` adds scores up per format pair for the census, without names.

### Exceptions

`prep/core/src/conv/tex/exceptions.txt`: `pattern = rule`, first match wins. A rule is a format name, `exact`, `offsets`, `both` or `gx`. `offsets` is
`exact` without the compressed formats: the console changes such a texture's bytes for its bump unit, which a DXT block doesn't allow. Built in now:

| pattern | rule | why |
|---|---|---|
| `*length.bti` | `gx` | Fur reads it texel by texel on the CPU (`CShader::CLengthMap`) |
| `*indirect.bti` | `offsets` | Offsets, not a picture |
| `*watercamerafilter.bti`, `*waterpipeinside.bti` | `offsets` | The same, for the camera under water and for a pipe that bends itself |
| `*/water.bti`, `*oceansphere.bti` | `exact` | The water's outline is where the sum of two of them is one exact number |

The converters pass a rule for what a pattern can't know: `offsets` for the textures that an indirect stage of a model or a layout reads, or that a `.btp`
in the model's archive puts on a map that one reads (`conv/j3d/pattern.rs`; the census counts them, and those in other archives), for the one that
moves another in a particle effect (`ETX1`), and for normal maps, which the console writes to as well (`NormalMapBase`). It is `both` if the same model, layout or file of effects
also draws the texture. Then it is stored twice: as a picture like any other, and as offsets. The census lists them by format. Normal maps stay
one texture, because the game writes to them. As nobody draws the second one, its red can go: without alpha it is `G8B8` at most, half of `A8R8G8B8`. A CMPR texture with the rule `offsets` takes 4 bytes a texel instead of half a byte: 64x64 are
16,384 bytes, not 2,048.

### Odd sizes

| where | size | stored |
|---|---|---|
| Models, particles, `.bti` (`OddSize::Resize`) | not a power of two | Scaled. A side goes down to the next power of two if that shrinks it by a fifth at most (640 to 512), else up (700 to 1024) |
| Layouts, `.tpl`, fonts (`OddSize::Keep`) | same | Every texel kept: padded to powers of two, or linear for the uncompressed formats, whichever is smaller |

"Drawn 1:1" is known by the kind of file: only nw4r layouts use `.tpl`. An odd size with mipmaps is always scaled.
Scaling up is linear between texel centers; down is the average of the covered area. Channels are scaled apart, and color isn't weighted by alpha, as the GPU's filter doesn't do it either.

### Fonts

A sheet of letters is exact: no DXT, no scaling. GX has 8 bits a texel in IA4 and 4 in I4, but the NV2A's own formats for them take 16 and 8, so exact sheets were twice as big as on the disc. `halve_sheets()` stores them as `P8`:

| sheets | a byte is | palette in the record | bytes a texel |
|---|---|---|---|
| IA4 | GX's texel: alpha above, intensity below | 1 | 1 instead of 2 |
| I4, two of one size | the first sheet's texel below, the second's above. Both records point at the same pixels | 2 and 3 | 1/2 each instead of 1 |
| I4, one left over | as before: AY8 | 0 | 1 |

- Every texel stays what it was, between texels too: the palette is looked up before the filter mixes.
- The three palettes are always the same, so they aren't in the file. The renderer writes them once into the last 3 KB of the vertex ring (`draw_palettes()`, `src/sdk/gx/draw.cpp`): no memory is added. It names the palette again with every new texture in a unit.
- Only sheets with sides that are powers of two and that were kept exactly. RGB5A3 fonts and a font with a rule in the exception list stay as they are.
- The version stays 1: a program from before this refuses a file with such a record, because the byte had to be 0, and this one reads all older files.
- Not for textures that bend others (indirect ones): those read the bytes themselves.

### Mip levels

- Source levels are kept, and scaled one by one when the size changes.
- Levels the sampler can't reach are left out: all but the first without a mip filter, else those past `max_lod`.
- `drop_top` (memory lever 8) leaves out top levels, but never takes a side under 8. If there is no smaller level, one is averaged.
- `make_mips` builds a chain for textures without one. Off: it changes the look. It may help the texture cache (O10).

## Using it from a converter

```rust
let mut set = TextureSet::new();
for i in 0..count {
    let timg = Bti::parse(tex1, first + i * 32)?;             // offsets inside count from the struct
    let opt = Options::default().named(&format!("{path}:{name}"));
    let n = set.convert(&timg.source, &opt)?;                 // same image again: same number
    // later: timg.to_bytes(offset from this struct to record n)
}
let (records, pixels) = set.finish();                         // pixels: emit as "<path>/pixels" with FLAG_GPU
```

Layouts and fonts start from `Options::flat()`. For a container without `ResTIMG`, fill in a `Source`.

All math is in integers and in a fixed order. A test holds a hash over 198 made-up conversions; if it changes, every pack changes.

## Open questions

| question | for now |
|---|---|
| Does the NV2A mix DXT1's middle colors at 16 bits? GeForce chips of that time did, which shows as bands in smooth skies | Assumed not. If a console shows it, `dxt5` in the exception list avoids it at twice the size |
| Exact rounding of widened and mixed colors on the NV2A | Repeated bits, and mixes cut down. xemu differs by 1 of 255 at most |
| How many cutout textures have colored holes? They double in size | Count with the census. A rule `dxt1` accepts the dark rim |
| Would 8-bit palettes (`P8`, exact, 1 byte a texel plus 1 KB) beat the 16- and 32-bit fallbacks? | Answered by the real disc (P12): no. It has no texture with a palette. For fonts yes, with palettes that they share: [Fonts](#fonts) |
| Are 33 and 22 dB right? | Set from real textures by P09 |
