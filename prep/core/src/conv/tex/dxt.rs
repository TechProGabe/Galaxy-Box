//! DXT1 and DXT5 blocks, and copying CMPR blocks over. Integer math only, so every machine writes the same bytes.
//!
//! Hot loops use wrapping operations: release builds check for overflow, and the checks keep the compiler from
//! vectorizing. The values are far too small to wrap.

use std::sync::OnceLock;

use super::gx::{cmpr_block_at, cmpr_colors, rgb565, x5, x6, Rgba};
use super::nv::{to565, NvFormat};

type Block = [Rgba; 16];

/// Colors of a DXT block. DXT5 color blocks always have four.
fn colors(c0: u16, c1: u16, four: bool) -> [Rgba; 4] {
    let (a, b) = (rgb565(c0), rgb565(c1));
    let mix = |wa: u16, wb: u16| {
        let ch = |i: usize| ((u16::from(a[i]) * wa + u16::from(b[i]) * wb) / (wa + wb)) as u8;
        [ch(0), ch(1), ch(2), 255]
    };
    if four || c0 > c1 {
        [a, b, mix(2, 1), mix(1, 2)]
    } else {
        [a, b, mix(1, 1), [0; 4]]
    }
}

fn alphas(a0: u8, a1: u8) -> [u8; 8] {
    let (x, y) = (u32::from(a0), u32::from(a1));
    let mut t = [a0, a1, 0, 0, 0, 0, 0, 255];
    if a0 > a1 {
        for i in 1..7 {
            t[i as usize + 1] = (((7 - i) * x + i * y) / 7) as u8;
        }
    } else {
        for i in 1..5 {
            t[i as usize + 1] = (((5 - i) * x + i * y) / 5) as u8;
        }
    }
    t
}

pub fn decode_level(format: NvFormat, data: &[u8], w: u32, h: u32) -> Vec<Rgba> {
    let mut out = vec![[0u8; 4]; w as usize * h as usize];
    let dxt5 = format == NvFormat::Dxt5;
    let mut blocks = data.chunks_exact(format.unit());
    for by in 0..h.div_ceil(4) {
        for bx in 0..w.div_ceil(4) {
            let Some(b) = blocks.next() else { return out };
            let (alpha, color) = if dxt5 { b.split_at(8) } else { (b, b) };
            let table = colors(
                u16::from_le_bytes([color[0], color[1]]),
                u16::from_le_bytes([color[2], color[3]]),
                dxt5,
            );
            let mut a_bits = [0u8; 8];
            a_bits[..6].copy_from_slice(&alpha[2..8]);
            let a_bits = u64::from_le_bytes(a_bits);
            let a_table = alphas(alpha[0], alpha[1]);
            for y in 0..4.min(h - by * 4) {
                let at = ((by * 4 + y) * w + bx * 4) as usize;
                let bits = color[4 + y as usize];
                for x in 0..4.min(w - bx * 4) {
                    let mut p = table[usize::from(bits >> (2 * x) & 3)];
                    if dxt5 {
                        p[3] = a_table[(a_bits >> (3 * (y * 4 + x)) & 7) as usize];
                    }
                    out[at + x as usize] = p;
                }
            }
        }
    }
    out
}

/// Texels of a block. Past the edge of a tiny level the last column and row repeat.
fn fetch(texels: &[Rgba], w: u32, h: u32, bx: u32, by: u32) -> Block {
    let mut block = [[0; 4]; 16];
    for (y, row) in block.chunks_exact_mut(4).enumerate() {
        let at = ((by * 4 + y as u32).min(h - 1) * w + bx * 4) as usize;
        if bx * 4 + 4 <= w {
            row.copy_from_slice(&texels[at..at + 4]);
        } else {
            for (x, p) in row.iter_mut().enumerate() {
                *p = texels[at + x.min((w - bx * 4 - 1) as usize)];
            }
        }
    }
    block
}

pub fn encode_level(format: NvFormat, texels: &[Rgba], w: u32, h: u32, out: &mut Vec<u8>) {
    for by in 0..h.div_ceil(4) {
        for bx in 0..w.div_ceil(4) {
            let block = fetch(texels, w, h, bx, by);
            if format == NvFormat::Dxt5 {
                out.extend(alpha_block(&block));
            }
            out.extend(color_block(&block, format == NvFormat::Dxt5));
        }
    }
}

// CMPR

/// The same block for the NV2A: both ends little-endian, first texel in the low bits.
fn swap_block(b: &[u8]) -> [u8; 8] {
    // Reverses the order of the four 2-bit indices in a row.
    let row = |v: u8| v << 6 | (v & 0x0C) << 2 | (v & 0x30) >> 2 | v >> 6;
    [
        b[1],
        b[0],
        b[3],
        b[2],
        row(b[4]),
        row(b[5]),
        row(b[6]),
        row(b[7]),
    ]
}

/// What to do with the blocks of a CMPR level, stored in a level of `pw` x `ph` (the same size, or padded).
/// Blocks that lie wholly inside the source are copied; `texels` (`pw` x `ph`) fills the others.
pub struct CmprLevel<'a> {
    pub data: &'a [u8],
    pub w: u32,
    pub h: u32,
    pub texels: &'a [Rgba],
    pub pw: u32,
    pub ph: u32,
}

pub fn encode_cmpr(level: &CmprLevel, format: NvFormat, out: &mut Vec<u8>) {
    let dxt5 = format == NvFormat::Dxt5;
    // A level smaller than a block is still one whole block in both formats.
    let inside = |side: u32, stored: u32, b: u32| b * 4 + 4 <= side || side == stored;
    for by in 0..level.ph.div_ceil(4) {
        for bx in 0..level.pw.div_ceil(4) {
            let copy = inside(level.w, level.pw, bx) && inside(level.h, level.ph, by);
            let block = (dxt5 || !copy).then(|| fetch(level.texels, level.pw, level.ph, bx, by));
            if let (true, Some(block)) = (dxt5, &block) {
                out.extend(alpha_block(block));
            }
            let mut done = None;
            if copy {
                let src = &level.data[cmpr_block_at(level.w, bx, by)..][..8];
                let mut b = swap_block(src);
                if !dxt5 || src[..2] > src[2..4] {
                    done = Some(b);
                } else if src[4..].iter().all(|r| r & 0xAA == 0) {
                    // Three-color block that only uses its two ends: swap them, so it reads as four-color.
                    b = [b[2], b[3], b[0], b[1], !b[4], !b[5], !b[6], !b[7]];
                    for r in &mut b[4..] {
                        *r &= 0x55;
                    }
                    done = Some(b);
                }
            }
            out.extend(match (done, block) {
                (Some(b), _) => b,
                (None, Some(block)) => color_block(&block, dxt5),
                (None, None) => unreachable!("fetched when not copied"),
            });
        }
    }
}

/// Whether any texel is transparent with a color other than (nearly) black. DXT1 loses that color.
pub fn has_colored_holes(data: &[u8]) -> bool {
    data.chunks_exact(8).any(|b| {
        let (c0, c1) = (
            u16::from_be_bytes([b[0], b[1]]),
            u16::from_be_bytes([b[2], b[3]]),
        );
        c0 <= c1
            && b[4..].iter().any(|r| r & r >> 1 & 0x55 != 0)
            && !is_dark(cmpr_colors(c0, c1)[3])
    })
}

/// Too dark to tell from black.
pub fn is_dark(p: Rgba) -> bool {
    p[..3].iter().all(|c| *c <= 8)
}

// Color blocks

/// A block by channel.
type Channels = [[i32; 16]; 3];

/// Color ends and indices.
#[derive(Clone, Copy)]
struct Fit {
    c0: u16,
    c1: u16,
    index: [u8; 16],
    error: i32,
}

/// Four-color block for these texels. With `skip_hidden`, the ends are chosen for the texels that can be seen; fully
/// transparent ones take whatever of the four colors is nearest.
fn color_block(block: &Block, skip_hidden: bool) -> [u8; 8] {
    let mut ch: Channels = [[0; 16]; 3];
    for (i, p) in block.iter().enumerate() {
        for c in 0..3 {
            ch[c][i] = i32::from(p[c]);
        }
    }
    let seen = block.iter().filter(|p| p[3] != 0).count() as i32;
    let fit = if skip_hidden && seen != 0 && seen != 16 {
        let mut filled = ch;
        for row in &mut filled {
            let sum: i32 = (0..16).filter(|i| block[*i][3] != 0).map(|i| row[i]).sum();
            let mean = (sum + seen / 2) / seen;
            for i in 0..16 {
                if block[i][3] == 0 {
                    row[i] = mean;
                }
            }
        }
        let f = fit_colors(&filled);
        assign(&ch, f.c0, f.c1)
    } else {
        fit_colors(&ch)
    };
    write_colors(fit)
}

fn write_colors(f: Fit) -> [u8; 8] {
    let mut bits = f
        .index
        .iter()
        .rev()
        .fold(0u32, |a, i| a << 2 | u32::from(*i));
    let (mut c0, mut c1) = (f.c0, f.c1);
    match c0.cmp(&c1) {
        // The larger one first means four colors; indices 0 and 1, and 2 and 3, trade places.
        std::cmp::Ordering::Less => {
            (c0, c1) = (c1, c0);
            bits ^= 0x5555_5555;
        }
        // Three-color mode, where index 3 would be transparent.
        std::cmp::Ordering::Equal => bits = 0,
        std::cmp::Ordering::Greater => {}
    }
    let (a, b, i) = (c0.to_le_bytes(), c1.to_le_bytes(), bits.to_le_bytes());
    [a[0], a[1], b[0], b[1], i[0], i[1], i[2], i[3]]
}

fn fit_colors(ch: &Channels) -> Fit {
    if ch.iter().all(|r| r.iter().all(|v| *v == r[0])) {
        return flat(ch);
    }
    let (first, last) = ends(ch);
    let at = |i: usize| to565([ch[0][i] as u8, ch[1][i] as u8, ch[2][i] as u8, 255]);
    let mut best = assign(ch, at(first), at(last));
    for _ in 0..3 {
        if best.error == 0 {
            break;
        }
        let Some((c0, c1)) = refine(ch, &best.index) else {
            break;
        };
        if (c0, c1) == (best.c0, best.c1) {
            break;
        }
        let next = assign(ch, c0, c1);
        if next.error >= best.error {
            break;
        }
        best = next;
    }
    best
}

/// Nearest of the four colors for every texel, and the total squared error.
fn assign(ch: &Channels, c0: u16, c1: u16) -> Fit {
    let table = colors(c0, c1, true);
    let mut best = [i32::MAX; 16];
    let mut index = [0i32; 16];
    for (k, color) in table.iter().enumerate() {
        let mut d = [0i32; 16];
        for c in 0..3 {
            let v = i32::from(color[c]);
            for i in 0..16 {
                let e = ch[c][i].wrapping_sub(v);
                d[i] = d[i].wrapping_add(e.wrapping_mul(e));
            }
        }
        for i in 0..16 {
            let closer = d[i] < best[i];
            index[i] = if closer { k as i32 } else { index[i] };
            best[i] = if closer { d[i] } else { best[i] };
        }
    }
    Fit {
        c0,
        c1,
        index: index.map(|i| i as u8),
        error: best.iter().fold(0i32, |a, e| a.wrapping_add(*e)),
    }
}

/// The two texels furthest apart along the block's main direction in color space.
fn ends(ch: &Channels) -> (usize, usize) {
    let mut dev = [[0i32; 16]; 3];
    for c in 0..3 {
        let sum = ch[c].iter().fold(0i32, |a, v| a.wrapping_add(*v));
        for i in 0..16 {
            dev[c][i] = ch[c][i].wrapping_mul(16).wrapping_sub(sum);
        }
    }
    let dot = |a: usize, b: usize| {
        (0..16).fold(0i32, |s, i| {
            s.wrapping_add(dev[a][i].wrapping_mul(dev[b][i]))
        })
    };
    let (rr, gg, bb) = (dot(0, 0), dot(1, 1), dot(2, 2));
    let (rg, rb, gb) = (dot(0, 1), dot(0, 2), dot(1, 2));
    let m = [[rr, rg, rb], [rg, gg, gb], [rb, gb, bb]].map(|r| r.map(i64::from));
    // Power iteration, from the row of the channel that varies most.
    let mut v = if rr >= gg && rr >= bb {
        m[0]
    } else if gg >= bb {
        m[1]
    } else {
        m[2]
    };
    let shrink = |v: [i64; 3]| {
        let top = v[0].abs() | v[1].abs() | v[2].abs();
        let shift = (64 - top.leading_zeros()).saturating_sub(12);
        v.map(|x| x >> shift)
    };
    v = shrink(v);
    for _ in 0..4 {
        v =
            shrink([0, 1, 2].map(|r: usize| {
                (0..3).fold(0i64, |s, c| s.wrapping_add(m[r][c].wrapping_mul(v[c])))
            }));
    }
    let v = v.map(|x| x as i32);
    let mut along = [0i32; 16];
    for (row, k) in ch.iter().zip(v) {
        for (t, c) in along.iter_mut().zip(row) {
            *t = t.wrapping_add(k.wrapping_mul(*c));
        }
    }
    let (mut low, mut high) = ((i32::MAX, 0), (i32::MIN, 0));
    for (i, t) in along.into_iter().enumerate() {
        if t < low.0 {
            low = (t, i);
        }
        if t > high.0 {
            high = (t, i);
        }
    }
    (high.1, low.1)
}

/// Least-squares ends for given indices, or `None` if all texels sit on one spot.
fn refine(ch: &Channels, index: &[u8; 16]) -> Option<(u16, u16)> {
    // Share of the first end, in thirds.
    let share = index.map(|i| [3i32, 0, 2, 1][usize::from(i & 3)]);
    let (mut aa, mut bb, mut ab) = (0i32, 0i32, 0i32);
    for s in share {
        aa = aa.wrapping_add(s.wrapping_mul(s));
        bb = bb.wrapping_add((3 - s).wrapping_mul(3 - s));
        ab = ab.wrapping_add(s.wrapping_mul(3 - s));
    }
    let det = aa.wrapping_mul(bb).wrapping_sub(ab.wrapping_mul(ab));
    if det == 0 {
        return None;
    }
    let mut end = [[0u8; 4]; 2];
    for c in 0..3 {
        let (mut a, mut b) = (0i32, 0i32);
        for i in 0..16 {
            a = a.wrapping_add(share[i].wrapping_mul(ch[c][i]));
            b = b.wrapping_add((3 - share[i]).wrapping_mul(ch[c][i]));
        }
        let solve = |n: i32| (((3 * n).max(0) + det / 2) / det).min(255) as u8;
        end[0][c] = solve(a.wrapping_mul(bb).wrapping_sub(b.wrapping_mul(ab)));
        end[1][c] = solve(b.wrapping_mul(aa).wrapping_sub(a.wrapping_mul(ab)));
    }
    Some((to565(end[0]), to565(end[1])))
}

/// For each 8-bit value, the pair of 5- or 6-bit ends whose 2:1 mix comes closest; the closer pair on a tie.
fn flat_table(top: u16, expand: fn(u16) -> u8) -> Vec<(u16, u16)> {
    let mut best = vec![(u32::MAX, 0, 0); 256];
    for a in 0..=top {
        for b in 0..=top {
            let mix = (2 * u32::from(expand(a)) + u32::from(expand(b))) / 3;
            for (v, slot) in best.iter_mut().enumerate() {
                let cost = mix.abs_diff(v as u32) * 256 + u32::from(a.abs_diff(b));
                if cost < slot.0 {
                    *slot = (cost, a, b);
                }
            }
        }
    }
    best.into_iter().map(|(_, a, b)| (a, b)).collect()
}

/// One color for the whole block.
fn flat(ch: &Channels) -> Fit {
    static TABLES: OnceLock<[Vec<(u16, u16)>; 2]> = OnceLock::new();
    let [five, six] = TABLES.get_or_init(|| [flat_table(31, x5), flat_table(63, x6)]);
    let (r, g, b) = (
        five[ch[0][0] as usize],
        six[ch[1][0] as usize],
        five[ch[2][0] as usize],
    );
    Fit {
        c0: r.0 << 11 | g.0 << 5 | b.0,
        c1: r.1 << 11 | g.1 << 5 | b.1,
        index: [2; 16],
        error: 0,
    }
}

// Alpha blocks

fn alpha_block(block: &Block) -> [u8; 8] {
    let a = block.map(|p| p[3]);
    let (low, high) = a
        .iter()
        .fold((255u8, 0u8), |(l, h), v| (l.min(*v), h.max(*v)));
    if low == high {
        return [low, low, 0, 0, 0, 0, 0, 0];
    }
    let (mut best, error) = alpha_try(&a, high, low);
    // With exact 0 and 255 on the side, six levels cover the values in between.
    if error != 0 && (low == 0 || high == 255) {
        let inner = |v: &&u8| **v != 0 && **v != 255;
        if let (Some(l), Some(h)) = (a.iter().filter(inner).min(), a.iter().filter(inner).max()) {
            let (other, other_error) = alpha_try(&a, *l, *h);
            if other_error < error {
                best = other;
            }
        }
    }
    best
}

fn alpha_try(a: &[u8; 16], a0: u8, a1: u8) -> ([u8; 8], u32) {
    let table = alphas(a0, a1);
    let (mut bits, mut error) = (0u64, 0u32);
    for (i, v) in a.iter().enumerate() {
        let (mut near, mut k) = (u32::MAX, 0u64);
        for (j, t) in table.iter().enumerate() {
            let d = u32::from(v.abs_diff(*t));
            if d < near {
                (near, k) = (d, j as u64);
            }
        }
        error += near * near;
        bits |= k << (3 * i);
    }
    let b = bits.to_le_bytes();
    ([a0, a1, b[0], b[1], b[2], b[3], b[4], b[5]], error)
}
