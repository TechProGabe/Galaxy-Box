//! `GxbTexture`: the 64 bytes in front of every converted texture. The layout is in `docs/texture-format.md`.

use super::gx::{level_side, GxFormat, PaletteFormat, Rgba, MAX_LEVELS, MAX_SIDE};
use super::nv::{self, NvFormat, Palette, ALIGN};
use super::TexError;

pub const MAGIC: [u8; 4] = *b"GXBT";
pub const VERSION: u8 = 1;
pub const RECORD_SIZE: usize = 64;

/// Linear layout: texture coordinates count texels, clamping only.
pub const LINEAR: u32 = 1 << 0;
/// The picture fills only the top left `src_width` x `src_height`.
pub const PADDED: u32 = 1 << 1;
pub const RESIZED: u32 = 1 << 2;
/// Take alpha from the blue channel. All four channels are the intensity.
pub const ALPHA_FROM_BLUE: u32 = 1 << 3;
/// Transparent texels are black where the source had a color.
pub const BLACK_HOLES: u32 = 1 << 4;
pub const MIPS_MADE: u32 = 1 << 5;
/// Some texel's alpha is below 255.
pub const HAS_ALPHA: u32 = 1 << 6;
/// Alpha is only ever 0 or 255.
pub const BINARY_ALPHA: u32 = 1 << 7;
/// The console may write to these texels, to move another picture by them. Archives share them only with [`ONE_WAY`].
pub const OFFSETS: u32 = 1 << 8;
/// Its offsets are the next record, for the indirect stages that read it.
pub const BOTH: u32 = 1 << 9;
/// [`OFFSETS`] that only `resolve_offsets` rewrites, once and in the same way for every material. So archives may share them.
pub const ONE_WAY: u32 = 1 << 10;
const FLAGS_KNOWN: u32 = 0x7FF;

/// Sampler settings, as GX has them.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Sampler {
    /// 0 clamp, 1 repeat, 2 mirror.
    pub wrap_s: u8,
    pub wrap_t: u8,
    /// `GXTexFilter`, 0 to 5.
    pub min_filter: u8,
    /// 0 nearest, 1 linear.
    pub mag_filter: u8,
    /// In eighths of a level.
    pub min_lod: u8,
    pub max_lod: u8,
    /// In 1/32 of a level, as GX rounds it.
    pub lod_bias: i8,
}

impl Default for Sampler {
    /// Clamped and linear, without mipmaps.
    fn default() -> Self {
        Sampler {
            wrap_s: 0,
            wrap_t: 0,
            min_filter: 1,
            mag_filter: 1,
            min_lod: 0,
            max_lod: 0,
            lod_bias: 0,
        }
    }
}

impl Sampler {
    pub(super) fn check(&self) -> Result<(), TexError> {
        if self.wrap_s > 2 || self.wrap_t > 2 {
            return Err(TexError("unknown wrap mode"));
        }
        if self.min_filter > 5 || self.mag_filter > 1 {
            return Err(TexError("unknown filter"));
        }
        Ok(())
    }

    pub fn uses_mips(&self) -> bool {
        self.min_filter >= 2
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Record {
    pub format: NvFormat,
    pub flags: u32,
    pub levels: u8,
    /// Top levels left out.
    pub dropped: u8,
    /// Size of the source, for code that asks and for texture coordinates.
    pub src_width: u16,
    pub src_height: u16,
    /// Size of level 0 as stored.
    pub width: u16,
    pub height: u16,
    pub gx_format: GxFormat,
    pub palette_format: Option<PaletteFormat>,
    /// The renderer's palette for [`NvFormat::P8`]. Nothing to do with a palette of the source.
    pub palette: Option<Palette>,
    pub sampler: Sampler,
    /// From the start of the pixel section.
    pub pixel_offset: u32,
    /// Multiple of 128.
    pub pixel_size: u32,
}

impl Record {
    pub fn linear(&self) -> bool {
        self.flags & LINEAR != 0
    }

    pub(super) fn expected_size(&self) -> usize {
        let (w, h) = (u32::from(self.width), u32::from(self.height));
        let size = if self.linear() {
            self.format.pitch(w) as usize * h as usize
        } else {
            self.format.chain_size(w, h, self.levels.into())
        };
        size.next_multiple_of(ALIGN)
    }

    fn registers(&self) -> [u32; 6] {
        let s = &self.sampler;
        let code = u32::from(self.format.code(self.linear()).unwrap_or(0));
        // DMA channel A, border from the color register, two dimensions.
        let mut format = 1 | 1 << 3 | 2 << 4 | code << 8 | u32::from(self.levels) << 16;
        let (mut control1, mut rect) = (0, 0);
        let (w, h) = (u32::from(self.width), u32::from(self.height));
        if self.linear() {
            control1 = self.format.pitch(w) << 16;
            rect = w << 16 | h;
        } else {
            format |= w.trailing_zeros() << 20 | h.trailing_zeros() << 24;
        }
        let wrap = |mode: u8| match mode {
            _ if self.flags & (LINEAR | PADDED) != 0 => 3,
            0 => 3,
            1 => 1u32,
            _ => 2,
        };
        // GX: nearest or linear, then the four mixes with mipmaps. The NV2A has the same order, from 1.
        let min = match (self.levels, s.min_filter) {
            (1, 2 | 4) => 1,
            (1, 3 | 5) => 2,
            _ if self.flags & MIPS_MADE != 0 => 4,
            (_, f) => u32::from(f) + 1,
        };
        let filter = (i32::from(s.lod_bias) * 8) as u32 & 0x1FFF
            | 0x2000
            | min << 16
            | (u32::from(s.mag_filter) + 1) << 24;
        let lod = |v: u8| u32::from(v.saturating_sub(self.dropped.saturating_mul(8))) * 32;
        let max = if self.flags & MIPS_MADE != 0 {
            0xFFF
        } else {
            lod(s.max_lod)
        };
        [
            format,
            wrap(s.wrap_s) | wrap(s.wrap_t) << 8 | 3 << 16,
            filter,
            1 << 30 | lod(s.min_lod) << 18 | max << 6,
            control1,
            rect,
        ]
    }

    pub fn to_bytes(&self) -> [u8; RECORD_SIZE] {
        let mut out = [0u8; RECORD_SIZE];
        let mut at = 0;
        let mut put = |b: &[u8]| {
            out[at..at + b.len()].copy_from_slice(b);
            at += b.len();
        };
        put(&MAGIC);
        put(&[
            VERSION,
            self.levels,
            self.dropped,
            self.palette.map_or(0, |p| p as u8),
        ]);
        put(&self.flags.to_le_bytes());
        for r in self.registers() {
            put(&r.to_le_bytes());
        }
        put(&self.pixel_offset.to_le_bytes());
        put(&self.pixel_size.to_le_bytes());
        put(&[0; 4]); // rt_gpu_address
        for v in [self.src_width, self.src_height, self.width, self.height] {
            put(&v.to_le_bytes());
        }
        let s = &self.sampler;
        put(&[
            self.gx_format as u8,
            self.palette_format.map_or(0xFF, |p| p as u8),
            s.wrap_s,
            s.wrap_t,
            s.min_filter,
            s.mag_filter,
            s.min_lod,
            s.max_lod,
        ]);
        out
    }

    /// Reads a record and checks it, down to the size of its pixels.
    pub fn parse(data: &[u8]) -> Result<Record, TexError> {
        let b = data
            .get(..RECORD_SIZE)
            .ok_or(TexError("texture record is cut short"))?;
        let u32_at = |at: usize| u32::from_le_bytes([b[at], b[at + 1], b[at + 2], b[at + 3]]);
        let u16_at = |at: usize| u16::from_le_bytes([b[at], b[at + 1]]);
        if b[..4] != MAGIC {
            return Err(TexError("not a texture record"));
        }
        if b[4] != VERSION {
            return Err(TexError("texture record of another version"));
        }
        let bad = TexError("texture record makes no sense");
        let flags = u32_at(8);
        let (format, linear) = NvFormat::from_code((u32_at(12) >> 8) as u8).ok_or(bad)?;
        let bias = (u32_at(20) & 0x1FFF) as i32;
        let bias = if bias >= 0x1000 { bias - 0x2000 } else { bias };
        let record = Record {
            format,
            flags,
            levels: b[5],
            dropped: b[6],
            src_width: u16_at(48),
            src_height: u16_at(50),
            width: u16_at(52),
            height: u16_at(54),
            gx_format: GxFormat::from_code(b[56].into()).ok_or(bad)?,
            palette_format: match b[57] {
                0xFF => None,
                p => Some(PaletteFormat::from_code(p.into()).ok_or(bad)?),
            },
            palette: Palette::from_code(b[7]),
            sampler: Sampler {
                wrap_s: b[58],
                wrap_t: b[59],
                min_filter: b[60],
                mag_filter: b[61],
                min_lod: b[62],
                max_lod: b[63],
                lod_bias: (bias / 8) as i8,
            },
            pixel_offset: u32_at(36),
            pixel_size: u32_at(40),
        };
        record.sampler.check()?;
        let side_ok = |s: u16| s != 0 && u32::from(s) <= MAX_SIDE;
        let sides = [
            record.src_width,
            record.src_height,
            record.width,
            record.height,
        ];
        let longest = record.width.max(record.height);
        if flags & !FLAGS_KNOWN != 0
            || flags & (OFFSETS | BOTH) == OFFSETS | BOTH
            || flags & (OFFSETS | ONE_WAY) == ONE_WAY
            || (flags & ONE_WAY != 0 && !format.bends_one_way())
            || record.linear() != linear
            || record.palette.is_some() != (format == NvFormat::P8)
            || !sides.into_iter().all(side_ok)
            || record.levels == 0
            || u32::from(record.levels) > MAX_LEVELS
            || (linear && record.levels != 1)
            || (!linear && !record.width.is_power_of_two())
            || (!linear && !record.height.is_power_of_two())
            || (!linear && u32::from(record.levels) > longest.ilog2() + 1)
            || record.pixel_offset as usize % ALIGN != 0
            || record.pixel_size as usize != record.expected_size()
            // Everything derived has to agree, and unused bytes have to be 0.
            || record.to_bytes() != b
        {
            return Err(bad);
        }
        Ok(record)
    }

    /// Level `l` as the console's texture unit returns it, with [`ALPHA_FROM_BLUE`] applied. `pixels` starts at the
    /// texture's own pixels.
    pub fn decode(&self, pixels: &[u8], l: u32) -> Result<Vec<Rgba>, TexError> {
        if l >= self.levels.into() {
            return Err(TexError("no such mip level"));
        }
        let pixels = pixels
            .get(..self.pixel_size as usize)
            .ok_or(TexError("pixel data is cut short"))?;
        let (w, h) = (u32::from(self.width), u32::from(self.height));
        let (lw, lh) = (level_side(w, l), level_side(h, l));
        let (start, size) = if self.linear() {
            (0, self.format.pitch(w) as usize * h as usize)
        } else {
            (
                self.format.chain_size(w, h, l),
                self.format.level_size(lw, lh),
            )
        };
        let level = pixels
            .get(start..start + size)
            .ok_or(TexError("pixel data is cut short"))?;
        if let Some(palette) = self.palette {
            let bytes = nv::decode_level(NvFormat::Ay8, level, lw, lh, false);
            return Ok(bytes.into_iter().map(|b| palette.color(b[0])).collect());
        }
        let mut out = nv::decode_level(self.format, level, lw, lh, self.linear());
        if self.flags & ALPHA_FROM_BLUE != 0 {
            for p in &mut out {
                p[3] = p[2];
            }
        }
        Ok(out)
    }
}
