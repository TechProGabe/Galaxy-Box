//! Slow decoders written on their own from the format descriptions, one texel at a time, to check the real ones.
//! Nothing here may use code from the modules under test, apart from their names for things.

use super::gx::{GxFormat, PaletteFormat, Rgba};
use super::nv::NvFormat;

/// Widens an n-bit value to 8 bits by repeating its bits, one bit at a time.
fn widen(v: u32, bits: u32) -> u8 {
    (0..8).fold(0, |a, i| {
        let from = bits - 1 - i % bits;
        a << 1 | (v >> from & 1) as u8
    })
}

fn bits(data: &[u8], at_bit: usize, n: u32) -> u32 {
    (0..n as usize).fold(0, |a, i| {
        let b = at_bit + i;
        a << 1 | u32::from(data[b / 8] >> (7 - b % 8) & 1)
    })
}

fn color16(kind: PaletteFormat, v: u32) -> Rgba {
    match kind {
        PaletteFormat::Ia8 => {
            let i = (v % 256) as u8;
            [i, i, i, (v / 256) as u8]
        }
        PaletteFormat::Rgb565 => [
            widen(v / 2048, 5),
            widen(v / 32 % 64, 6),
            widen(v % 32, 5),
            255,
        ],
        PaletteFormat::Rgb5a3 if v >= 32768 => [
            widen(v / 1024 % 32, 5),
            widen(v / 32 % 32, 5),
            widen(v % 32, 5),
            255,
        ],
        PaletteFormat::Rgb5a3 => [
            widen(v / 256 % 16, 4),
            widen(v / 16 % 16, 4),
            widen(v % 16, 4),
            widen(v / 4096, 3),
        ],
    }
}

/// Texel (x, y) of a GX level `w` wide.
pub fn gx_texel(
    f: GxFormat,
    data: &[u8],
    pal: Option<(PaletteFormat, &[u8])>,
    w: usize,
    x: usize,
    y: usize,
) -> Rgba {
    use GxFormat::*;
    let (tw, th, bpp) = match f {
        I4 | C4 | Cmpr => (8, 8, 4),
        I8 | Ia4 | C8 => (8, 4, 8),
        Ia8 | Rgb565 | Rgb5a3 | C14x2 => (4, 4, 16),
        Rgba8 => (4, 4, 32),
    };
    let per_row = w / tw + usize::from(w % tw != 0);
    let tile = (y / th) * per_row + x / tw;
    let tile_bits = tile * tw * th * bpp;
    let (ix, iy) = (x % tw, y % th);
    if f == Cmpr {
        let sub = (iy / 4) * 2 + ix / 4;
        let b = tile_bits + sub * 64;
        let (c0, c1) = (bits(data, b, 16), bits(data, b + 16, 16));
        let k = bits(data, b + 32 + ((iy % 4) * 4 + ix % 4) * 2, 2);
        let (p, q) = (
            color16(PaletteFormat::Rgb565, c0),
            color16(PaletteFormat::Rgb565, c1),
        );
        let blend = |a: u32, b: u32, a_out: u8| {
            let m = |i: usize| ((u32::from(p[i]) * a + u32::from(q[i]) * b) / (a + b)) as u8;
            [m(0), m(1), m(2), a_out]
        };
        return match (k, c0 > c1) {
            (0, _) => p,
            (1, _) => q,
            (2, true) => blend(5, 3, 255),
            (3, true) => blend(3, 5, 255),
            (2, false) => blend(1, 1, 255),
            _ => blend(1, 1, 0),
        };
    }
    if f == Rgba8 {
        let half = |part: usize| tile_bits + part * 256 + (iy * 4 + ix) * 16;
        let (ar, gb) = (bits(data, half(0), 16), bits(data, half(1), 16));
        return [
            (ar % 256) as u8,
            (gb / 256) as u8,
            (gb % 256) as u8,
            (ar / 256) as u8,
        ];
    }
    let v = bits(data, tile_bits + (iy * tw + ix) * bpp, bpp as u32);
    let look = |i: u32| {
        let (kind, colors) = pal.expect("palette");
        color16(kind, bits(colors, i as usize * 16, 16))
    };
    match f {
        I4 => [widen(v, 4); 4],
        I8 => [v as u8; 4],
        Ia4 => {
            let i = widen(v % 16, 4);
            [i, i, i, widen(v / 16, 4)]
        }
        Ia8 => color16(PaletteFormat::Ia8, v),
        Rgb565 => color16(PaletteFormat::Rgb565, v),
        Rgb5a3 => color16(PaletteFormat::Rgb5a3, v),
        C4 | C8 => look(v),
        C14x2 => look(v % 16384),
        Rgba8 | Cmpr => unreachable!(),
    }
}

/// Position of a texel in a swizzled level: walk up the bits, giving x and y a turn while they have any left.
pub fn swizzle(x: u32, y: u32, w: u32, h: u32) -> u32 {
    let (mut out, mut at, mut bit) = (0, 1, 1);
    while bit < w || bit < h {
        if bit < w {
            if x & bit != 0 {
                out += at;
            }
            at *= 2;
        }
        if bit < h {
            if y & bit != 0 {
                out += at;
            }
            at *= 2;
        }
        bit *= 2;
    }
    out
}

/// Texel (x, y) of an NV2A level, `pitch` 0 when swizzled.
pub fn nv_texel(f: NvFormat, d: &[u8], w: u32, h: u32, pitch: u32, x: u32, y: u32) -> Rgba {
    let le = |at: usize, n: usize| {
        (0..n)
            .rev()
            .fold(0u32, |a, i| a << 8 | u32::from(d[at + i]))
    };
    if matches!(f, NvFormat::Dxt1 | NvFormat::Dxt5) {
        let size = if f == NvFormat::Dxt1 { 8 } else { 16 };
        let b = ((y / 4) * w.div_ceil(4) + x / 4) as usize * size;
        let (cx, n) = (b + size - 8, (y % 4) * 4 + x % 4);
        let (c0, c1) = (le(cx, 2), le(cx + 2, 2));
        let p = color16(PaletteFormat::Rgb565, c0).map(u32::from);
        let q = color16(PaletteFormat::Rgb565, c1).map(u32::from);
        let four = f == NvFormat::Dxt5 || c0 > c1;
        let mut out = match (le(cx + 4, 4) >> (2 * n) & 3, four) {
            (0, _) => p,
            (1, _) => q,
            (2, true) => [0, 1, 2, 3].map(|i: usize| (p[i] * 2 + q[i]) / 3),
            (3, true) => [0, 1, 2, 3].map(|i: usize| (p[i] + q[i] * 2) / 3),
            (2, false) => [0, 1, 2, 3].map(|i: usize| (p[i] + q[i]) / 2),
            _ => [0; 4],
        };
        if f == NvFormat::Dxt5 {
            let (a0, a1) = (le(b, 1), le(b + 1, 1));
            let all = u64::from(le(b + 2, 4)) | u64::from(le(b + 6, 2)) << 32;
            let k = (all >> (3 * n) & 7) as u32;
            out[3] = match (k, a0 > a1) {
                (0, _) => a0,
                (1, _) => a1,
                (k, true) => ((8 - k) * a0 + (k - 1) * a1) / 7,
                (6, false) => 0,
                (7, false) => 255,
                (k, false) => ((6 - k) * a0 + (k - 1) * a1) / 5,
            };
        }
        return out.map(|v| v as u8);
    }
    let bytes = match f {
        NvFormat::A8r8g8b8 => 4,
        NvFormat::Y8 | NvFormat::Ay8 | NvFormat::A8 | NvFormat::P8 => 1,
        _ => 2,
    };
    let at = if pitch != 0 {
        (y * pitch) as usize + x as usize * bytes
    } else {
        swizzle(x, y, w, h) as usize * bytes
    };
    let v = le(at, bytes);
    let b = |shift: u32| (v >> shift & 255) as u8;
    match f {
        NvFormat::Y8 => [b(0), b(0), b(0), 255],
        NvFormat::Ay8 => [b(0); 4],
        NvFormat::A8 => [255, 255, 255, b(0)],
        NvFormat::A8y8 => [b(0), b(0), b(0), b(8)],
        NvFormat::A8r8g8b8 => [b(16), b(8), b(0), b(24)],
        NvFormat::G8b8 => [b(0), b(8), b(0), b(8)],
        NvFormat::R5g6b5 => color16(PaletteFormat::Rgb565, v),
        NvFormat::A1r5g5b5 => [
            widen(v >> 10 & 31, 5),
            widen(v >> 5 & 31, 5),
            widen(v & 31, 5),
            widen(v >> 15, 1),
        ],
        NvFormat::A4r4g4b4 => [8, 4, 0, 12].map(|s| widen(v >> s & 15, 4)),
        NvFormat::Dxt1 | NvFormat::Dxt5 | NvFormat::P8 => unreachable!(),
    }
}
