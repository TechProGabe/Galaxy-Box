//! GX texture formats: sizes and decoding to RGBA, with the hardware's own expansion rules.

use super::TexError;

/// Red, green, blue, alpha.
pub type Rgba = [u8; 4];

/// GX can't address a bigger texture.
pub const MAX_SIDE: u32 = 1024;
/// 1024 down to 1.
pub const MAX_LEVELS: u32 = 11;

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
#[repr(u8)]
pub enum GxFormat {
    I4 = 0,
    I8 = 1,
    Ia4 = 2,
    Ia8 = 3,
    Rgb565 = 4,
    Rgb5a3 = 5,
    Rgba8 = 6,
    C4 = 8,
    C8 = 9,
    C14x2 = 10,
    Cmpr = 14,
}

impl GxFormat {
    pub const ALL: [GxFormat; 11] = [
        Self::I4,
        Self::I8,
        Self::Ia4,
        Self::Ia8,
        Self::Rgb565,
        Self::Rgb5a3,
        Self::Rgba8,
        Self::C4,
        Self::C8,
        Self::C14x2,
        Self::Cmpr,
    ];

    pub fn from_code(code: u32) -> Option<Self> {
        Self::ALL.into_iter().find(|f| *f as u32 == code)
    }

    pub fn name(self) -> &'static str {
        match self {
            Self::I4 => "I4",
            Self::I8 => "I8",
            Self::Ia4 => "IA4",
            Self::Ia8 => "IA8",
            Self::Rgb565 => "RGB565",
            Self::Rgb5a3 => "RGB5A3",
            Self::Rgba8 => "RGBA8",
            Self::C4 => "C4",
            Self::C8 => "C8",
            Self::C14x2 => "C14X2",
            Self::Cmpr => "CMPR",
        }
    }

    pub fn has_palette(self) -> bool {
        matches!(self, Self::C4 | Self::C8 | Self::C14x2)
    }

    /// Tile width, height and bytes.
    pub fn tile(self) -> (u32, u32, u32) {
        match self {
            Self::I4 | Self::C4 | Self::Cmpr => (8, 8, 32),
            Self::I8 | Self::Ia4 | Self::C8 => (8, 4, 32),
            Self::Ia8 | Self::Rgb565 | Self::Rgb5a3 | Self::C14x2 => (4, 4, 32),
            Self::Rgba8 => (4, 4, 64),
        }
    }

    /// Bytes of one level: whole tiles.
    pub fn level_size(self, w: u32, h: u32) -> usize {
        let (tw, th, bytes) = self.tile();
        w.div_ceil(tw) as usize * h.div_ceil(th) as usize * bytes as usize
    }

    /// Bytes of `levels` levels, one after another.
    pub fn chain_size(self, w: u32, h: u32, levels: u32) -> usize {
        (0..levels)
            .map(|l| self.level_size(level_side(w, l), level_side(h, l)))
            .sum()
    }
}

/// A side of level `l`.
pub fn level_side(side: u32, l: u32) -> u32 {
    (side >> l).max(1)
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum PaletteFormat {
    Ia8 = 0,
    Rgb565 = 1,
    Rgb5a3 = 2,
}

impl PaletteFormat {
    pub fn from_code(code: u32) -> Option<Self> {
        match code {
            0 => Some(Self::Ia8),
            1 => Some(Self::Rgb565),
            2 => Some(Self::Rgb5a3),
            _ => None,
        }
    }
}

// Bit replication, as the hardware does it.
fn x3(v: u16) -> u8 {
    let v = (v & 7) as u8;
    v << 5 | v << 2 | v >> 1
}
fn x4(v: u16) -> u8 {
    (v & 15) as u8 * 17
}
pub(super) fn x5(v: u16) -> u8 {
    let v = (v & 31) as u8;
    v << 3 | v >> 2
}
pub(super) fn x6(v: u16) -> u8 {
    let v = (v & 63) as u8;
    v << 2 | v >> 4
}

pub(super) fn rgb565(v: u16) -> Rgba {
    [x5(v >> 11), x6(v >> 5), x5(v), 255]
}

fn rgb5a3(v: u16) -> Rgba {
    if v & 0x8000 != 0 {
        [x5(v >> 10), x5(v >> 5), x5(v), 255]
    } else {
        [x4(v >> 8), x4(v >> 4), x4(v), x3(v >> 12)]
    }
}

/// Alpha in the high byte, intensity in the low one.
fn ia8(v: u16) -> Rgba {
    let i = v as u8;
    [i, i, i, (v >> 8) as u8]
}

fn be16(b: &[u8], at: usize) -> u16 {
    u16::from_be_bytes([b[at], b[at + 1]])
}

pub fn decode_palette(format: PaletteFormat, data: &[u8]) -> Vec<Rgba> {
    data.chunks_exact(2)
        .map(|b| {
            let v = be16(b, 0);
            match format {
                PaletteFormat::Ia8 => ia8(v),
                PaletteFormat::Rgb565 => rgb565(v),
                PaletteFormat::Rgb5a3 => rgb5a3(v),
            }
        })
        .collect()
}

/// The four colors of a CMPR block. GX mixes 5:3 where desktop DXT1 mixes 2:1, and its transparent color keeps the
/// average of both ends where DXT1 has black.
pub(super) fn cmpr_colors(c0: u16, c1: u16) -> [Rgba; 4] {
    let (a, b) = (rgb565(c0), rgb565(c1));
    let mix = |wa: u16, wb: u16, shift: u32, alpha: u8| {
        let ch = |i: usize| ((u16::from(a[i]) * wa + u16::from(b[i]) * wb) >> shift) as u8;
        [ch(0), ch(1), ch(2), alpha]
    };
    if c0 > c1 {
        [a, b, mix(5, 3, 3, 255), mix(3, 5, 3, 255)]
    } else {
        [a, b, mix(1, 1, 1, 255), mix(1, 1, 1, 0)]
    }
}

/// Offset of the 8-byte CMPR block that holds texels (4 * bx, 4 * by) of a level `w` texels wide.
pub(super) fn cmpr_block_at(w: u32, bx: u32, by: u32) -> usize {
    let tiles = w.div_ceil(8);
    ((by / 2 * tiles + bx / 2) * 32 + ((by & 1) * 2 + (bx & 1)) * 8) as usize
}

/// Decodes one level, row by row. Returns the texels and how many of them pointed past the palette (those are
/// transparent black). `palette` is only read for the palette formats.
pub fn decode_level(
    format: GxFormat,
    data: &[u8],
    palette: &[Rgba],
    w: u32,
    h: u32,
) -> Result<(Vec<Rgba>, u32), TexError> {
    if w == 0 || h == 0 || w > MAX_SIDE || h > MAX_SIDE {
        return Err(TexError("size is not 1 to 1024"));
    }
    let data = data
        .get(..format.level_size(w, h))
        .ok_or(TexError("pixel data is cut short"))?;
    let mut out = vec![[0u8; 4]; w as usize * h as usize];
    let mut bad = 0u32;
    let mut look_up = |i: usize| {
        palette.get(i).copied().unwrap_or_else(|| {
            bad += 1;
            [0; 4]
        })
    };
    let grey = |i: u8, a: u8| [i, i, i, a];
    match format {
        GxFormat::I4 => tiles(format, data, w, &mut out, |t, i| {
            let v = nibble(t, i) * 17;
            grey(v, v)
        }),
        GxFormat::I8 => tiles(format, data, w, &mut out, |t, i| grey(t[i], t[i])),
        GxFormat::Ia4 => tiles(format, data, w, &mut out, |t, i| {
            grey((t[i] & 15) * 17, (t[i] >> 4) * 17)
        }),
        GxFormat::Ia8 => tiles(format, data, w, &mut out, |t, i| ia8(be16(t, i * 2))),
        GxFormat::Rgb565 => tiles(format, data, w, &mut out, |t, i| rgb565(be16(t, i * 2))),
        GxFormat::Rgb5a3 => tiles(format, data, w, &mut out, |t, i| rgb5a3(be16(t, i * 2))),
        // Alpha and red for 16 texels, then green and blue.
        GxFormat::Rgba8 => tiles(format, data, w, &mut out, |t, i| {
            [t[i * 2 + 1], t[i * 2 + 32], t[i * 2 + 33], t[i * 2]]
        }),
        GxFormat::C4 => tiles(format, data, w, &mut out, |t, i| {
            look_up(usize::from(nibble(t, i)))
        }),
        GxFormat::C8 => tiles(format, data, w, &mut out, |t, i| look_up(usize::from(t[i]))),
        GxFormat::C14x2 => tiles(format, data, w, &mut out, |t, i| {
            look_up(usize::from(be16(t, i * 2) & 0x3FFF))
        }),
        GxFormat::Cmpr => decode_cmpr(data, w, h, &mut out),
    }
    Ok((out, bad))
}

/// The first texel is in the high nibble.
fn nibble(t: &[u8], i: usize) -> u8 {
    if i & 1 == 0 {
        t[i / 2] >> 4
    } else {
        t[i / 2] & 15
    }
}

fn tiles(
    format: GxFormat,
    data: &[u8],
    w: u32,
    out: &mut [Rgba],
    mut texel: impl FnMut(&[u8], usize) -> Rgba,
) {
    let (tw, th, bytes) = format.tile();
    let (w, tw, th, bytes) = (w as usize, tw as usize, th as usize, bytes as usize);
    let across = w.div_ceil(tw);
    for (ty, band) in out.chunks_mut(w * th).enumerate() {
        for (y, row) in band.chunks_mut(w).enumerate() {
            for (tx, run) in row.chunks_mut(tw).enumerate() {
                let tile = &data[(ty * across + tx) * bytes..][..bytes];
                for (x, p) in run.iter_mut().enumerate() {
                    *p = texel(tile, y * tw + x);
                }
            }
        }
    }
}

fn decode_cmpr(data: &[u8], w: u32, h: u32, out: &mut [Rgba]) {
    for by in 0..h.div_ceil(4) {
        for bx in 0..w.div_ceil(4) {
            let b = &data[cmpr_block_at(w, bx, by)..][..8];
            let colors = cmpr_colors(be16(b, 0), be16(b, 2));
            for y in 0..4.min(h - by * 4) {
                let at = ((by * 4 + y) * w + bx * 4) as usize;
                let row = &mut out[at..at + 4.min(w - bx * 4) as usize];
                for (x, p) in row.iter_mut().enumerate() {
                    *p = colors[usize::from(b[4 + y as usize] >> (6 - 2 * x) & 3)];
                }
            }
        }
    }
}
