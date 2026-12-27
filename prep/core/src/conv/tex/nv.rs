//! NV2A texture formats: sizes, swizzling, and writing and reading texels.

use super::dxt;
use super::gx::{level_side, rgb565, x5, Rgba};

/// Texture memory starts on this (`D3DTEXTURE_ALIGNMENT`).
pub const ALIGN: usize = 128;
/// Rows of linear textures are a multiple of this (`D3DTEXTURE_PITCH_ALIGNMENT`).
pub const PITCH_ALIGN: u32 = 64;

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum NvFormat {
    /// 4 bits a texel.
    Dxt1,
    /// 8 bits a texel, with 8 bits of alpha in blocks.
    Dxt5,
    /// Intensity; alpha reads 1.
    Y8,
    /// Intensity, returned in alpha as well, like GX's I4 and I8.
    Ay8,
    /// Alpha; color reads 1.
    A8,
    /// Intensity and alpha.
    A8y8,
    R5g6b5,
    A1r5g5b5,
    A4r4g4b4,
    /// Green and blue, for offsets; red returns blue and alpha green. Never drawn as a picture.
    G8b8,
    A8r8g8b8,
    /// A number into a [`Palette`]. Not in [`Self::ALL`]: it says nothing without one, and only fonts have it.
    P8,
}

/// The renderer has these three, always the same, for `NvFormat::P8` (`src/sdk/gx/hw.cpp`). The number is in the record.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Palette {
    /// The byte is GX's IA4: alpha above, intensity below.
    Ia4 = 1,
    /// Two I4 pictures share the bytes. This one has the low half,
    I4Low = 2,
    /// and this one the high.
    I4High = 3,
}

impl Palette {
    pub fn from_code(code: u8) -> Option<Self> {
        [Self::Ia4, Self::I4Low, Self::I4High]
            .into_iter()
            .find(|p| *p as u8 == code)
    }

    pub fn color(self, byte: u8) -> Rgba {
        let (low, high) = ((byte & 15) * 17, (byte >> 4) * 17);
        match self {
            Self::Ia4 => [low, low, low, high],
            Self::I4Low => [low; 4],
            Self::I4High => [high; 4],
        }
    }
}

impl NvFormat {
    pub const ALL: [NvFormat; 11] = [
        Self::Dxt1,
        Self::Dxt5,
        Self::Y8,
        Self::Ay8,
        Self::A8,
        Self::A8y8,
        Self::R5g6b5,
        Self::A1r5g5b5,
        Self::A4r4g4b4,
        Self::G8b8,
        Self::A8r8g8b8,
    ];

    pub fn name(self) -> &'static str {
        match self {
            Self::Dxt1 => "dxt1",
            Self::Dxt5 => "dxt5",
            Self::Y8 => "y8",
            Self::Ay8 => "ay8",
            Self::A8 => "a8",
            Self::A8y8 => "a8y8",
            Self::R5g6b5 => "r5g6b5",
            Self::A1r5g5b5 => "a1r5g5b5",
            Self::A4r4g4b4 => "a4r4g4b4",
            Self::G8b8 => "g8b8",
            Self::A8r8g8b8 => "a8r8g8b8",
            Self::P8 => "p8",
        }
    }

    pub fn from_name(name: &str) -> Option<Self> {
        Self::ALL.into_iter().find(|f| f.name() == name)
    }

    /// Number for the texture format register: `SZ_` or `L_DXT`, or `LU_IMAGE_` when linear.
    pub fn code(self, linear: bool) -> Option<u8> {
        Some(match (self, linear) {
            (Self::Y8, false) => 0x00,
            (Self::Ay8, false) => 0x01,
            (Self::A1r5g5b5, false) => 0x02,
            (Self::A4r4g4b4, false) => 0x04,
            (Self::R5g6b5, false) => 0x05,
            (Self::A8r8g8b8, false) => 0x06,
            (Self::P8, false) => 0x0B,
            (Self::Dxt1, false) => 0x0C,
            (Self::Dxt5, false) => 0x0F,
            (Self::A8, false) => 0x19,
            (Self::A8y8, false) => 0x1A,
            (Self::G8b8, false) => 0x28,
            (Self::A1r5g5b5, true) => 0x10,
            (Self::R5g6b5, true) => 0x11,
            (Self::A8r8g8b8, true) => 0x12,
            (Self::G8b8, true) => 0x17,
            (Self::Y8, true) => 0x13,
            (Self::Ay8, true) => 0x1B,
            (Self::A4r4g4b4, true) => 0x1D,
            (Self::A8, true) => 0x1F,
            (Self::A8y8, true) => 0x20,
            (Self::Dxt1 | Self::Dxt5 | Self::P8, true) => return None,
        })
    }

    /// The format and whether it is linear.
    pub fn from_code(code: u8) -> Option<(Self, bool)> {
        Self::ALL
            .into_iter()
            .chain([Self::P8])
            .flat_map(|f| [(f, false), (f, true)])
            .find(|(f, linear)| f.code(*linear) == Some(code))
    }

    pub fn is_dxt(self) -> bool {
        matches!(self, Self::Dxt1 | Self::Dxt5)
    }

    /// The formats that `resolve_offsets` in `src/sdk/gx/draw.cpp` turns into offsets.
    pub fn holds_offsets(self) -> bool {
        !matches!(
            self,
            Self::Dxt1 | Self::Dxt5 | Self::A1r5g5b5 | Self::A4r4g4b4
        )
    }

    /// Of those, the ones that become the same offsets whatever the material reads of them. In 32 bits one of three has to go.
    pub fn bends_one_way(self) -> bool {
        self.holds_offsets() && self != Self::A8r8g8b8
    }

    /// Bytes a texel, or for DXT bytes a block.
    pub fn unit(self) -> usize {
        match self {
            Self::Dxt1 => 8,
            Self::Dxt5 => 16,
            Self::Y8 | Self::Ay8 | Self::A8 | Self::P8 => 1,
            Self::A8y8 | Self::R5g6b5 | Self::A1r5g5b5 | Self::A4r4g4b4 | Self::G8b8 => 2,
            Self::A8r8g8b8 => 4,
        }
    }

    /// Bytes of one swizzled or compressed level.
    pub fn level_size(self, w: u32, h: u32) -> usize {
        if self.is_dxt() {
            w.div_ceil(4) as usize * h.div_ceil(4) as usize * self.unit()
        } else {
            w as usize * h as usize * self.unit()
        }
    }

    /// Bytes of `levels` swizzled or compressed levels, which follow each other without gaps.
    pub fn chain_size(self, w: u32, h: u32, levels: u32) -> usize {
        (0..levels)
            .map(|l| self.level_size(level_side(w, l), level_side(h, l)))
            .sum()
    }

    pub fn pitch(self, w: u32) -> u32 {
        (w * self.unit() as u32).next_multiple_of(PITCH_ALIGN)
    }
}

/// Offsets of each column and each row in a swizzled level; a texel is at their sum. Bits of x and y take turns, x
/// first, until the shorter side has none left; the longer side's other bits follow.
pub fn swizzle_tables(w: u32, h: u32) -> (Vec<u32>, Vec<u32>) {
    debug_assert!(w.is_power_of_two() && h.is_power_of_two());
    let both = w.min(h).trailing_zeros();
    let spread = |v: u32, first: u32| {
        let low = (0..both).fold(0, |a, bit| a | (v >> bit & 1) << (2 * bit + first));
        low | v >> both << (2 * both)
    };
    (
        (0..w).map(|x| spread(x, 0)).collect(),
        (0..h).map(|y| spread(y, 1)).collect(),
    )
}

fn scale(v: u8, max: u32) -> u16 {
    ((u32::from(v) * max + 127) / 255) as u16
}

/// Nearest 565 color.
pub(super) fn to565(p: Rgba) -> u16 {
    scale(p[0], 31) << 11 | scale(p[1], 63) << 5 | scale(p[2], 31)
}

/// One texel, little-endian, in the low bytes. Formats without a channel drop it.
fn pack(format: NvFormat, p: Rgba) -> u32 {
    let s = |i: usize, max: u32| u32::from(scale(p[i], max));
    match format {
        NvFormat::Y8 | NvFormat::Ay8 => u32::from(p[0]),
        NvFormat::A8 => u32::from(p[3]),
        NvFormat::A8y8 => u32::from(p[3]) << 8 | u32::from(p[0]),
        NvFormat::R5g6b5 => u32::from(to565(p)),
        NvFormat::A1r5g5b5 => s(3, 1) << 15 | s(0, 31) << 10 | s(1, 31) << 5 | s(2, 31),
        NvFormat::A4r4g4b4 => s(3, 15) << 12 | s(0, 15) << 8 | s(1, 15) << 4 | s(2, 15),
        NvFormat::G8b8 => u32::from(p[1]) << 8 | u32::from(p[2]),
        NvFormat::A8r8g8b8 => u32::from_be_bytes([p[3], p[0], p[1], p[2]]),
        NvFormat::Dxt1 | NvFormat::Dxt5 => unreachable!("blocks, not texels"),
        NvFormat::P8 => unreachable!("needs its palette"),
    }
}

/// What the texture unit returns for a texel.
pub(super) fn unpack(format: NvFormat, b: &[u8]) -> Rgba {
    let v = || u16::from_le_bytes([b[0], b[1]]);
    let n = |v: u16| (v & 15) as u8 * 17;
    match format {
        NvFormat::Y8 => [b[0], b[0], b[0], 255],
        NvFormat::Ay8 => [b[0]; 4],
        NvFormat::A8 => [255, 255, 255, b[0]],
        NvFormat::A8y8 => [b[0], b[0], b[0], b[1]],
        NvFormat::R5g6b5 => rgb565(v()),
        NvFormat::A1r5g5b5 => {
            let v = v();
            [x5(v >> 10), x5(v >> 5), x5(v), (v >> 15) as u8 * 255]
        }
        NvFormat::A4r4g4b4 => {
            let v = v();
            [n(v >> 8), n(v >> 4), n(v), n(v >> 12)]
        }
        NvFormat::G8b8 => [b[0], b[1], b[0], b[1]],
        NvFormat::A8r8g8b8 => [b[2], b[1], b[0], b[3]],
        NvFormat::Dxt1 | NvFormat::Dxt5 => unreachable!("blocks, not texels"),
        NvFormat::P8 => unreachable!("needs its palette"),
    }
}

/// Whether the format holds this texel without any change.
#[cfg(test)]
pub(super) fn holds(format: NvFormat, p: Rgba) -> bool {
    unpack(format, &pack(format, p).to_le_bytes()) == p
}

/// Appends one level. `linear` pads rows to the pitch, else sides must be powers of two.
pub fn encode_level(
    format: NvFormat,
    texels: &[Rgba],
    w: u32,
    h: u32,
    linear: bool,
    out: &mut Vec<u8>,
) {
    if format.is_dxt() {
        return dxt::encode_level(format, texels, w, h, out);
    }
    let start = out.len();
    let unit = format.unit();
    if linear {
        let pitch = format.pitch(w) as usize;
        out.resize(start + pitch * h as usize, 0);
        for (y, row) in texels.chunks_exact(w as usize).enumerate() {
            let line = &mut out[start + y * pitch..];
            for (d, p) in line.chunks_exact_mut(unit).zip(row) {
                d.copy_from_slice(&pack(format, *p).to_le_bytes()[..unit]);
            }
        }
    } else {
        out.resize(start + format.level_size(w, h), 0);
        let (xs, ys) = swizzle_tables(w, h);
        let level = &mut out[start..];
        for (row, oy) in texels.chunks_exact(w as usize).zip(&ys) {
            for (p, ox) in row.iter().zip(&xs) {
                let at = (ox + oy) as usize * unit;
                level[at..at + unit].copy_from_slice(&pack(format, *p).to_le_bytes()[..unit]);
            }
        }
    }
}

/// Reads a level back as the texture unit would. `data` must be exactly the level.
pub fn decode_level(format: NvFormat, data: &[u8], w: u32, h: u32, linear: bool) -> Vec<Rgba> {
    if format.is_dxt() {
        return dxt::decode_level(format, data, w, h);
    }
    let mut out = Vec::with_capacity(w as usize * h as usize);
    let unit = format.unit();
    if linear {
        for row in data.chunks_exact(format.pitch(w) as usize) {
            out.extend(
                row.chunks_exact(unit)
                    .take(w as usize)
                    .map(|b| unpack(format, b)),
            );
        }
    } else {
        let (xs, ys) = swizzle_tables(w, h);
        for oy in &ys {
            out.extend(
                xs.iter()
                    .map(|ox| unpack(format, &data[(ox + oy) as usize * unit..][..unit])),
            );
        }
    }
    out
}
