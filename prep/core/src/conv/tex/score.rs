//! How far a converted texture is from its source, as PSNR in hundredths of a dB, in integers.

use super::gx::Rgba;

/// The value for no error at all. Real errors stop one short of it.
pub const EXACT: u16 = 9999;

/// Higher is better. 4000 (40 dB) can't be told apart; below about 3000 it shows.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Score {
    /// Color, over all levels. Fully transparent texels don't count.
    pub color: u16,
    pub alpha: u16,
    /// The worst 4x4 block, by color or alpha.
    pub block: u16,
    /// Biggest difference in one channel of one texel.
    pub max_error: u8,
    /// For a resized texture, the loss from resizing alone: scaled back and compared. Else [`EXACT`].
    pub resize: u16,
}

impl Score {
    pub fn worst(&self) -> u16 {
        self.color.min(self.alpha)
    }
}

#[derive(Default)]
pub(super) struct Meter {
    color: u64,
    seen: u64,
    alpha: u64,
    all: u64,
    /// Squared error of the worst block, scaled to 16 texels of 3 channels.
    block: u64,
    max: u8,
}

impl Meter {
    /// Compares the top left `w` x `h` of two images with rows of `stride` and `got_stride`.
    pub fn add(
        &mut self,
        src: &[Rgba],
        stride: u32,
        got: &[Rgba],
        got_stride: u32,
        w: u32,
        h: u32,
    ) {
        for by in (0..h).step_by(4) {
            for bx in (0..w).step_by(4) {
                let (bw, bh) = (4.min(w - bx), 4.min(h - by));
                let (mut color, mut alpha, mut seen, mut max) = (0u32, 0u32, 0u32, 0u8);
                for y in by..by + bh {
                    let a = &src[(y * stride + bx) as usize..][..bw as usize];
                    let b = &got[(y * got_stride + bx) as usize..][..bw as usize];
                    for (p, q) in a.iter().zip(b) {
                        let d = [0, 1, 2, 3].map(|c: usize| p[c].abs_diff(q[c]));
                        let s = d.map(|v| u32::from(v) * u32::from(v));
                        alpha += s[3];
                        max = max.max(d[3]);
                        if p[3] != 0 {
                            color += s[0] + s[1] + s[2];
                            seen += 1;
                            max = max.max(d[0]).max(d[1]).max(d[2]);
                        }
                    }
                }
                let n = bw * bh;
                self.color += u64::from(color);
                self.alpha += u64::from(alpha);
                self.seen += u64::from(seen);
                self.all += u64::from(n);
                self.max = self.max.max(max);
                let worst = (color * 16).checked_div(seen).unwrap_or(0);
                self.block = self.block.max(worst.max(3 * alpha * 16 / n).into());
            }
        }
    }

    pub fn score(&self) -> Score {
        Score {
            color: psnr(self.color, self.seen * 3),
            alpha: psnr(self.alpha, self.all),
            block: psnr(self.block, 48),
            max_error: self.max,
            resize: EXACT,
        }
    }
}

/// 10 * log10(255^2 * count / squared_error), in hundredths.
pub(super) fn psnr(squared_error: u64, count: u64) -> u16 {
    if squared_error == 0 {
        return EXACT;
    }
    let steps = log2(255 * 255 * count.max(1)).saturating_sub(log2(squared_error));
    // log10(2) * 1000 = 301.030
    let value = (steps >> 16) * 301_030 / (1000 << 16);
    value.min(u64::from(EXACT) - 1) as u16
}

/// Base-2 logarithm with 32 bits after the point, by repeated squaring. `x` is not 0.
fn log2(x: u64) -> u64 {
    let zeros = x.leading_zeros();
    let mut m = u128::from(x << zeros);
    let mut result = u64::from(63 - zeros);
    for _ in 0..32 {
        m = (m * m) >> 63;
        result <<= 1;
        if m >> 64 != 0 {
            m >>= 1;
            result |= 1;
        }
    }
    result
}
