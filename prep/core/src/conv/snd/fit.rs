//! Makes a sound end, and its loop start and end, on borders of whole blocks. `docs/audio-format.md` says how and why.

use std::sync::OnceLock;

use super::adpcm;

/// How a sound's samples become the converted ones. Follows from the numbers in its header alone, never from its
/// samples: the wave tables and the waves lie in different files, are converted apart, and have to agree.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Fit {
    /// Samples now, a multiple of the unit. With a loop, also where it ends.
    pub samples: usize,
    /// Where the loop starts now, a multiple of the unit.
    pub loop_start: Option<usize>,
    /// Silence at the end, without a loop.
    pub padding: usize,
    /// `to` samples now take as long as `from` did. Equal if nothing is resampled.
    pub from: usize,
    pub to: usize,
}

/// A loop that is resampled costs quality and time, so it has to save this many samples (1,152 bytes).
const RESAMPLING_COST: usize = 2048;
/// The most copies of a loop. With 64 every length becomes a multiple of 64.
const COPIES: usize = 64;

impl Fit {
    /// `count` samples, or a loop from `start` to before `end`. No more than `most` samples may come out.
    pub fn new(
        count: usize,
        looped: Option<(usize, usize)>,
        unit: usize,
        shortest_loop: usize,
        most: usize,
    ) -> Result<Self, String> {
        let long = |n: usize| format!("{n} samples, more than the {most} there may be");
        let Some((start, end)) = looped else {
            if count > most {
                return Err(long(count));
            }
            let samples = count.max(1).next_multiple_of(unit);
            return Ok(Fit {
                samples,
                loop_start: None,
                padding: samples - count,
                from: 1,
                to: 1,
            });
        };
        if start >= end {
            return Err(format!("a loop from sample {start} to {end}"));
        }
        if end > most {
            return Err(long(end));
        }
        let length = end - start;
        let mut best: Option<(usize, Fit)> = None;
        for copies in 1..=COPIES.max(shortest_loop.div_ceil(length)) {
            let from = length * copies;
            if best.is_some_and(|(cost, _)| from > cost) {
                break;
            }
            let to = from.max(shortest_loop).next_multiple_of(unit);
            // Never more than a third longer. A few more copies always get closer than that.
            if to * 3 > from * 4 {
                continue;
            }
            // Any point inside the loop will do as its start. After resampling it has to be so far in that the filter
            // doesn't see what comes before the loop: that isn't there the second time.
            let (start, extra) = if from == to {
                (start, 0)
            } else {
                let scaled = (start + TAPS / 2 + 1) as u128 * to as u128;
                (scaled.div_ceil(from as u128) as usize, RESAMPLING_COST)
            };
            let start = start.next_multiple_of(unit);
            let fit = Fit {
                samples: start + to,
                loop_start: Some(start),
                padding: 0,
                from,
                to,
            };
            if best.is_none_or(|(cost, _)| fit.samples + extra < cost) {
                best = Some((fit.samples + extra, fit));
            }
        }
        match best {
            Some((_, fit)) if fit.samples <= most => Ok(fit),
            Some((_, fit)) => Err(long(fit.samples)),
            None => Err(format!("no way to fit a loop of {length} samples")),
        }
    }

    pub fn resampled(&self) -> bool {
        self.from != self.to
    }

    /// The rate that keeps the pitch. Plain operations, which give the same bits on every machine.
    pub fn rate(&self, rate: f32) -> f32 {
        (f64::from(rate) * self.to as f64 / self.from as f64) as f32
    }

    /// How much longer the sound got, in 32768ths.
    pub fn stretch(&self) -> u16 {
        // Below a third, so it fits.
        ((self.to - self.from) as u64 * 32768 + self.from as u64 / 2).div_euclid(self.from as u64)
            as u16
    }
}

/// A decoded sound that goes on as long as one likes.
pub struct Sound<'a> {
    /// Up to the loop's end, or all of it.
    pub samples: &'a [i16],
    pub loop_start: Option<usize>,
    pub fit: Fit,
}

/// Bytes from which on it's worth starting threads.
const SHARED: usize = 256 << 10;
/// Source samples that one resampled sample is made of.
const TAPS: usize = 32;
const PHASES: usize = 256;
/// Ones in the filter table are this.
const ONE: i32 = 1 << 14;

impl Sound<'_> {
    /// The source sample at `i`, over the end of the loop and of the sound.
    fn at(&self, i: isize) -> i16 {
        let Ok(i) = usize::try_from(i) else { return 0 };
        if let Some(s) = self.samples.get(i) {
            return *s;
        }
        match (self.loop_start, self.samples.last()) {
            (Some(start), _) => self.samples[start + (i - start) % (self.samples.len() - start)],
            // Fades out over the padding, or a block of it: cut off, it would click.
            (None, Some(last)) => {
                let fade = self.fit.padding.min(adpcm::SAMPLES);
                let left = fade.saturating_sub(i - self.samples.len());
                (i64::from(*last) * left as i64 / (fade as i64 + 1)) as i16
            }
            _ => 0,
        }
    }

    /// The converted sound's samples from `n` on.
    pub fn render(&self, n: usize, out: &mut [i16; adpcm::SAMPLES]) {
        if !self.fit.resampled() {
            match self.samples.get(n..n + out.len()) {
                Some(s) => out.copy_from_slice(s),
                None => {
                    for (i, o) in out.iter_mut().enumerate() {
                        *o = self.at((n + i) as isize);
                    }
                }
            }
            return;
        }
        let table = filter();
        for (i, o) in out.iter_mut().enumerate() {
            let place = (n + i) as u64 * self.fit.from as u64;
            let (whole, rest) = (place / self.fit.to as u64, place % self.fit.to as u64);
            let fine = rest * (PHASES as u64 * 256) / self.fit.to as u64;
            let (phase, between) = (fine as usize / 256, fine as i64 % 256);
            let first = whole as isize - (TAPS as isize / 2 - 1);
            let mut copy = [0; TAPS];
            let inside = usize::try_from(first)
                .ok()
                .and_then(|f| self.samples.get(f..f + TAPS));
            let source: &[i16; TAPS] = match inside {
                Some(s) => s.try_into().expect("as many as asked for"),
                None => {
                    for (j, c) in copy.iter_mut().enumerate() {
                        *c = self.at(first + j as isize);
                    }
                    &copy
                }
            };
            let sum = |row: &[i32; TAPS]| {
                let products = row
                    .iter()
                    .zip(source)
                    .map(|(a, b)| a.wrapping_mul(i32::from(*b)));
                i64::from(products.fold(0i32, i32::wrapping_add))
            };
            let mixed = sum(&table[phase]) * (256 - between) + sum(&table[phase + 1]) * between;
            // 14 bits from the table, 8 from the mix.
            *o = ((mixed + (1 << 21)) >> 22).clamp(-0x8000, 0x7FFF) as i16;
        }
    }

    /// The whole sound as Xbox ADPCM.
    pub fn encode(&self) -> Vec<u8> {
        let mut out = vec![0; self.fit.samples / adpcm::SAMPLES * adpcm::BYTES];
        // No block depends on another, so sharing them out changes nothing but the time. The page has no threads, but
        // several workers with a file each.
        let threads = match cfg!(target_arch = "wasm32") || out.len() < SHARED {
            true => 1,
            false => std::thread::available_parallelism().map_or(1, |n| n.get().min(16)),
        };
        if threads == 1 {
            self.encode_from(0, &mut out);
            return out;
        }
        let share = out.len().div_ceil(threads).next_multiple_of(adpcm::BYTES);
        std::thread::scope(|s| {
            for (i, part) in out.chunks_mut(share).enumerate() {
                s.spawn(move || self.encode_from(i * share / adpcm::BYTES, part));
            }
        });
        out
    }

    fn encode_from(&self, block: usize, out: &mut [u8]) {
        let mut samples = [0; adpcm::SAMPLES];
        for (i, o) in out.chunks_exact_mut(adpcm::BYTES).enumerate() {
            self.render((block + i) * adpcm::SAMPLES, &mut samples);
            o.copy_from_slice(&adpcm::encode_block(&samples));
        }
    }
}

/// A windowed sinc for each of 256 places between two samples, and one more. Built from additions, multiplications and
/// divisions only: a library's sine may differ in its last bit from one system to the next.
fn filter() -> &'static [[i32; TAPS]] {
    static TABLE: OnceLock<Vec<[i32; TAPS]>> = OnceLock::new();
    TABLE.get_or_init(|| {
        const PI: f64 = std::f64::consts::PI;
        // For 0 to a half; the series is exact to the last digits there.
        let sine = |x: f64| {
            let (mut term, mut sum) = (x, x);
            for n in 1..12 {
                term *= -x * x / f64::from(2 * n * (2 * n + 1));
                sum += term;
            }
            sum
        };
        // Kaiser window, 80 dB down.
        let square = 7.86f64 * 7.86;
        let row = |phase: usize| {
            let part = phase as f64 / PHASES as f64;
            let top = sine(PI * part.min(1.0 - part));
            let mut row = [0; TAPS];
            for (j, r) in row.iter_mut().enumerate() {
                let away = part - (j as f64 - (TAPS / 2 - 1) as f64);
                let wave = match away {
                    0.0 => 1.0,
                    _ if j % 2 == 1 => top / (PI * away),
                    _ => -top / (PI * away),
                };
                let edge = away / (TAPS / 2) as f64;
                // The window is a function of 1 - x^2 under a root; its series only needs the square.
                let inside = (1.0 - edge * edge).max(0.0);
                let window = bessel(square * inside) / bessel(square);
                *r = (wave * window * f64::from(ONE)).round() as i32;
            }
            // Exactly one in all, so that a constant stays the same.
            let off = ONE - row.iter().sum::<i32>();
            row[if phase <= PHASES / 2 {
                TAPS / 2 - 1
            } else {
                TAPS / 2
            }] += off;
            row
        };
        (0..=PHASES).map(row).collect()
    })
}

/// The modified Bessel function of the root of `x`.
fn bessel(x: f64) -> f64 {
    let (mut term, mut sum) = (1.0, 1.0);
    for n in 1..40 {
        term *= (x / 4.0) / f64::from(n * n);
        sum += term;
    }
    sum
}
