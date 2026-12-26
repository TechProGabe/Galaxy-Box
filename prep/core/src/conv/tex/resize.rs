//! Resizing, padding and halving, in integers.

use super::gx::Rgba;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Image {
    pub w: u32,
    pub h: u32,
    pub texels: Vec<Rgba>,
}

/// Source texels and weights for each output texel along one side, and what the weights add up to.
struct Axis {
    taps: Vec<Vec<(usize, u32)>>,
    total: u32,
}

fn axis(from: u32, to: u32) -> Axis {
    if to >= from {
        // Linear between texel centers, as the GPU's own filter would do it. Weights in 1/256.
        let taps = (0..to)
            .map(|i| {
                let at = ((2 * i + 1) * from * 128 / to).saturating_sub(128);
                let (a, f) = (at >> 8, at & 255);
                let b = (a + 1).min(from - 1);
                vec![(a as usize, 256 - f), (b as usize, f)]
            })
            .collect();
        Axis { taps, total: 256 }
    } else {
        // Average of the area an output texel covers. One source texel is `to` units wide, one output texel `from`.
        let taps = (0..to)
            .map(|i| {
                let (start, end) = (i * from, (i + 1) * from);
                (start / to..end.div_ceil(to))
                    .map(|s| {
                        let covered = end.min((s + 1) * to) - start.max(s * to);
                        (s as usize, covered)
                    })
                    .collect()
            })
            .collect();
        Axis { taps, total: from }
    }
}

/// Every channel on its own, without weighting color by alpha: the GPU's filter doesn't either, and alpha isn't always
/// transparency in this game's materials.
pub fn resize(src: &Image, w: u32, h: u32) -> Image {
    if (src.w, src.h) == (w, h) {
        return src.clone();
    }
    let (across, down) = (axis(src.w, w), axis(src.h, h));
    // Rows first, in 8.8 fixed point.
    let mut rows = Vec::with_capacity(w as usize * src.h as usize);
    for row in src.texels.chunks_exact(src.w as usize) {
        for taps in &across.taps {
            rows.push([0, 1, 2, 3].map(|c: usize| {
                let sum: u32 = taps.iter().map(|(i, k)| u32::from(row[*i][c]) * k).sum();
                (sum * 256 + across.total / 2) / across.total
            }));
        }
    }
    let mut texels = Vec::with_capacity(w as usize * h as usize);
    for taps in &down.taps {
        for x in 0..w as usize {
            texels.push([0, 1, 2, 3].map(|c: usize| {
                let sum: u32 = taps
                    .iter()
                    .map(|(y, k)| rows[y * w as usize + x][c] * k)
                    .sum();
                ((sum + down.total * 128) / (down.total * 256)) as u8
            }));
        }
    }
    Image { w, h, texels }
}

/// The next smaller mip level.
pub fn halve(src: &Image) -> Image {
    resize(src, (src.w / 2).max(1), (src.h / 2).max(1))
}

/// A bigger image with the source at the top left and its last column and row repeated.
pub fn pad(src: &Image, w: u32, h: u32) -> Image {
    let mut texels = Vec::with_capacity(w as usize * h as usize);
    for y in 0..h.min(src.h) {
        let row = &src.texels[(y * src.w) as usize..][..src.w as usize];
        texels.extend_from_slice(row);
        texels.resize(((y + 1) * w) as usize, row[row.len() - 1]);
    }
    for _ in src.h..h {
        texels.extend_from_within(texels.len() - w as usize..);
    }
    Image { w, h, texels }
}

/// Power of two for a side: the one below if that shrinks it by a fifth at most, else the one above.
pub fn power_of_two(side: u32) -> u32 {
    let up = side.next_power_of_two();
    let down = up / 2;
    if up != side && 4 * side <= 5 * down {
        down
    } else {
        up
    }
}
