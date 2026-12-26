//! Xbox ADPCM, mono: 64 samples in 36 bytes. `docs/audio-format.md` has the block's layout.

/// Bytes and samples of a block.
pub const BYTES: usize = 36;
pub const SAMPLES: usize = 64;

const STEPS: [i32; 89] = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
    73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449,
    494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272,
    2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493,
    10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
];

/// How far a code of this size moves the sample, for every step index.
const MOVES: [[i32; 8]; 89] = {
    let mut table = [[0; 8]; 89];
    let mut i = 0;
    while i < 89 * 8 {
        let (step, code) = (STEPS[i / 8], i as i32 % 8);
        let mut by = step >> 3;
        if code & 4 != 0 {
            by += step;
        }
        if code & 2 != 0 {
            by += step >> 1;
        }
        if code & 1 != 0 {
            by += step >> 2;
        }
        table[i / 8][i % 8] = by;
        i += 1;
    }
    table
};

/// The step index after a code of this size.
const NEXT: [[u8; 8]; 89] = {
    let mut table = [[0; 8]; 89];
    let mut i = 0;
    while i < 89 * 8 {
        let to = (i / 8) as i32 + [-1, -1, -1, -1, 2, 4, 6, 8][i % 8];
        table[i / 8][i % 8] = if to < 0 {
            0
        } else if to > 88 {
            88
        } else {
            to as u8
        };
        i += 1;
    }
    table
};

/// How many ways through a block are followed at once. Twice as many gain 0.2 dB at most and take twice the time.
const WAYS: usize = 4;
/// More at the start, where the first step index is still open.
const STARTS: usize = 12;
/// How many samples it takes until the bad starts are out of the race.
const OPEN: usize = 4;

/// One way through the samples so far.
#[derive(Clone, Copy, Default)]
struct Way {
    /// Sum of the squared errors.
    cost: u64,
    sample: i32,
    index: u8,
    /// Which way of the sample before it goes on, and with which code.
    from: u8,
    code: u8,
}

/// The best few ways, best first, at most one for each step index.
#[derive(Default)]
struct Best {
    ways: [Way; STARTS],
    used: usize,
    most: usize,
}

impl Best {
    #[inline(always)]
    fn offer(&mut self, way: Way) {
        let used = self.used;
        if used == self.most && way.cost >= self.ways[used - 1].cost {
            return;
        }
        // Two ways with the same step index can only differ in the sample: the nearer one is better almost always.
        let same = self.ways[..used].iter().position(|w| w.index == way.index);
        let mut at = match same {
            Some(i) if self.ways[i].cost <= way.cost => return,
            Some(i) => i,
            None if used < self.most => {
                self.used += 1;
                used
            }
            None => used - 1,
        };
        while at > 0 && self.ways[at - 1].cost > way.cost {
            self.ways[at] = self.ways[at - 1];
            at -= 1;
        }
        self.ways[at] = way;
    }
}

/// Encodes one block: the codes with the smallest error, out of the ways that are followed. Integers only.
pub fn encode_block(samples: &[i16; SAMPLES]) -> [u8; BYTES] {
    // The first step index is free. Which one is good depends on how much the sample changes at first; from there the
    // search takes every third, more of them below, because a code can raise the index by 8 but lower it only by 1.
    let near = samples[..OPEN + 1].windows(2);
    let near = near
        .map(|w| (i32::from(w[1]) - i32::from(w[0])).abs())
        .max();
    let near = STEPS.partition_point(|s| *s < near.unwrap_or(0)).min(88);
    let lowest = near.saturating_sub(21).min(88 - 3 * (STARTS - 1));
    let (mut best, mut next) = (Best::default(), Best::default());
    for (i, way) in best.ways.iter_mut().enumerate() {
        way.sample = i32::from(samples[0]);
        way.index = (lowest + i * 3) as u8;
    }
    best.used = STARTS;
    let mut trace = [[(0u8, 0u8); STARTS]; SAMPLES];
    for (n, target) in samples.iter().enumerate().skip(1) {
        let target = i32::from(*target);
        next.used = 0;
        next.most = if n < OPEN { STARTS } else { WAYS };
        for (from, way) in best.ways[..best.used].iter().enumerate() {
            let index = usize::from(way.index).min(88);
            let (step, moves) = (STEPS[index], &MOVES[index]);
            let off = target.wrapping_sub(way.sample);
            let (sign, mut size) = if off < 0 { (8, -off) } else { (0, off) };
            let mut near = 0usize;
            for bit in [4usize, 2, 1] {
                let part = step * bit as i32 / 4;
                if size >= part {
                    size = size.wrapping_sub(part);
                    near |= bit;
                }
            }
            // The nearest code, and its neighbors: they end at another step index, which may suit what follows.
            for code in near.saturating_sub(1)..=(near + 1).min(7) {
                let by = if sign != 0 { -moves[code] } else { moves[code] };
                let sample = way.sample.wrapping_add(by).clamp(-0x8000, 0x7FFF);
                let error = i64::from(target.wrapping_sub(sample));
                next.offer(Way {
                    cost: way.cost.wrapping_add(error.wrapping_mul(error) as u64),
                    sample,
                    index: NEXT[index][code],
                    from: from as u8,
                    code: code as u8 | sign,
                });
            }
        }
        for (t, w) in trace[n].iter_mut().zip(&next.ways[..next.used]) {
            *t = (w.from, w.code);
        }
        std::mem::swap(&mut best, &mut next);
    }
    let mut out = [0; BYTES];
    let mut way = 0;
    for n in (1..SAMPLES).rev() {
        let (from, code) = trace[n][way];
        out[4 + (n - 1) / 2] |= code << ((n - 1) % 2 * 4);
        way = usize::from(from);
    }
    out[..2].copy_from_slice(&samples[0].to_le_bytes());
    out[2] = (lowest + way * 3) as u8;
    out
}

/// Decodes one block the way the sound chip does. The encoder doesn't need it; the tests and the census do.
pub fn decode_block(block: &[u8; BYTES]) -> [i16; SAMPLES] {
    let mut out = [i16::from_le_bytes([block[0], block[1]]); SAMPLES];
    let mut sample = i32::from(out[0]);
    let mut index = usize::from(block[2].min(88));
    for n in 1..SAMPLES {
        let code = usize::from(block[4 + (n - 1) / 2] >> ((n - 1) % 2 * 4) & 15);
        let by = MOVES[index][code & 7];
        sample = (if code & 8 != 0 {
            sample - by
        } else {
            sample + by
        })
        .clamp(-0x8000, 0x7FFF);
        index = usize::from(NEXT[index][code & 7]);
        out[n] = sample as i16;
    }
    out
}

/// Decodes whole blocks.
pub fn decode(data: &[u8]) -> Vec<i16> {
    let blocks = data.chunks_exact(BYTES);
    blocks
        .flat_map(|b| decode_block(b.try_into().expect("a whole block")))
        .collect()
}
