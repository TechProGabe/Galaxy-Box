//! Packing without loss. [`yaz0`] is for packs, the console has an unpacker for it. The other two only count, for the census.
//!
//! LZ4 is real: [`lz4`] writes a block, and a test unpacks it again. Deflate is only counted: the same bytes in better tokens, with a
//! Huffman code of its own for each block, as zlib does at a high level. Within 1% of zlib's level 9 on sources, a
//! program and made-up curves, 5% above it on a very repetitive list.

const NONE: u32 = u32::MAX;
const HASH: u32 = 15;

struct Finder<'a> {
    data: &'a [u8],
    heads: Vec<u32>,
    before: Vec<u32>,
    least: usize,
    most: usize,
    window: usize,
    added: usize,
}

impl<'a> Finder<'a> {
    fn new(data: &'a [u8], least: usize, most: usize, window: usize) -> Self {
        Finder {
            data,
            heads: vec![NONE; 1 << HASH],
            before: vec![NONE; data.len()],
            least,
            most,
            window,
            added: 0,
        }
    }

    fn slot(&self, at: usize) -> Option<usize> {
        let key = self.data.get(at..at + self.least)?;
        let word = key.iter().fold(0u32, |w, b| w << 8 | u32::from(*b));
        Some((word.wrapping_mul(0x9E37_79B1) >> (32 - HASH)) as usize)
    }

    /// The longest earlier match for `at`, of at most `end - at` bytes: length and distance.
    fn find(&mut self, at: usize, end: usize) -> (usize, usize) {
        while self.added < at {
            if let Some(slot) = self.slot(self.added) {
                self.before[self.added] = self.heads[slot];
                self.heads[slot] = self.added as u32;
            }
            self.added += 1;
        }
        let limit = self.most.min(end.saturating_sub(at));
        let mut best = (0, 0);
        let Some(slot) = self.slot(at).filter(|_| limit >= self.least) else {
            return best;
        };
        let mut from = self.heads[slot];
        for _ in 0..64 {
            if from == NONE || at - from as usize > self.window {
                break;
            }
            let old = from as usize;
            // Only one that goes on longer than the best is worth comparing.
            if best.0 == 0 || self.data[old + best.0] == self.data[at + best.0] {
                let both = self.data[old..].iter().zip(&self.data[at..at + limit]);
                let length = both.take_while(|(a, b)| a == b).count();
                if length >= self.least && length > best.0 {
                    best = (length, at - old);
                    if length == limit || length >= 256 {
                        break;
                    }
                }
            }
            from = self.before[old];
        }
        best
    }
}

/// Calls `token` with the literals before a match, its length and its distance. The last one has length 0.
/// Matches begin before `last` and end before `end`.
fn tokens(mut f: Finder, last: usize, end: usize, mut token: impl FnMut(&[u8], usize, usize)) {
    let data = f.data;
    let (mut at, mut literals) = (0, 0);
    while at < last {
        let mut found = f.find(at, end);
        // One step later there may be a longer one.
        while found.0 > 0 && found.0 < 64 && at + 1 < last {
            let next = f.find(at + 1, end);
            if next.0 <= found.0 {
                break;
            }
            at += 1;
            found = next;
        }
        if found.0 == 0 {
            at += 1;
            continue;
        }
        token(&data[literals..at], found.0, found.1);
        at += found.0;
        literals = at;
    }
    token(&data[literals..], 0, 0);
}

/// One LZ4 block.
pub(crate) fn lz4(data: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(data.len() / 2);
    let more = |out: &mut Vec<u8>, count: usize| {
        if count >= 15 {
            out.resize(out.len() + (count - 15) / 255, 255);
            out.push(((count - 15) % 255) as u8);
        }
    };
    // The format's rule for the end: no match in the last 5 bytes, none that begins in the last 12.
    let (last, end) = (data.len().saturating_sub(12), data.len().saturating_sub(5));
    let finder = Finder::new(data, 4, usize::MAX, 0xFFFF);
    tokens(finder, last, end, |literals, length, distance| {
        let count = length.saturating_sub(4);
        out.push((literals.len().min(15) << 4 | count.min(15)) as u8);
        more(&mut out, literals.len());
        out.extend(literals);
        if length > 0 {
            out.extend((distance as u16).to_le_bytes());
            more(&mut out, count);
        }
    });
    out
}

/// A Yaz0 file: a byte of flags for each eight literals or matches, which have 3 to 273 bytes and are at most 4096 back.
pub(crate) fn yaz0(data: &[u8]) -> Vec<u8> {
    let mut out = b"Yaz0".to_vec();
    out.extend((data.len() as u32).to_be_bytes());
    out.extend([0; 8]);
    let (mut flags, mut bit) = (0, 0u8);
    let mut put = |out: &mut Vec<u8>, literal: bool, bytes: &[u8]| {
        if bit == 0 {
            (flags, bit) = (out.len(), 0x80);
            out.push(0);
        }
        if literal {
            out[flags] |= bit;
        }
        bit >>= 1;
        out.extend(bytes);
    };
    let finder = Finder::new(data, 3, 273, 4096);
    tokens(
        finder,
        data.len(),
        data.len(),
        |literals, length, distance| {
            for b in literals {
                put(&mut out, true, &[*b]);
            }
            if length > 0 {
                let [high, low] = (distance as u16 - 1).to_be_bytes();
                match length {
                    ..18 => put(&mut out, false, &[(length as u8 - 2) << 4 | high, low]),
                    _ => put(&mut out, false, &[high, low, (length - 18) as u8]),
                }
            }
        },
    );
    out
}

/// The bytes of a zlib file, counted.
pub(crate) fn deflate(data: &[u8]) -> usize {
    let mut bits = 0;
    let mut block = Block::default();
    tokens(
        Finder::new(data, 3, 258, 32768),
        data.len(),
        data.len(),
        |literals, length, distance| {
            for b in literals {
                block.letters[usize::from(*b)] += 1;
            }
            block.count += literals.len();
            if length > 0 {
                // 3..=10 without more bits, then four codes for each number of them.
                let (code, more) = steps(length - 3, 4);
                let (code, more) = if length == 258 { (28, 0) } else { (code, more) };
                block.letters[257 + code] += 1;
                let (code, far) = steps(distance - 1, 2);
                block.distances[code] += 1;
                block.more += more + far;
                block.count += 1;
            }
            if block.count >= 16384 {
                bits += std::mem::take(&mut block).bits();
            }
        },
    );
    let stored = data.len() + data.len() / 65535 * 5 + 5;
    ((bits + block.bits()).div_ceil(8)).min(stored) + 6
}

/// Deflate's codes for a length or distance: `per` of them (4 or 2) for each number of extra bits.
fn steps(value: usize, per: usize) -> (usize, usize) {
    if value < 2 * per {
        return (value, 0);
    }
    let more = (value.ilog2() - per.ilog2()) as usize;
    (more * per + (value >> more), more)
}

struct Block {
    letters: [u32; 286],
    distances: [u32; 30],
    more: usize,
    count: usize,
}

impl Default for Block {
    fn default() -> Self {
        Block {
            letters: [0; 286],
            distances: [0; 30],
            more: 0,
            count: 0,
        }
    }
}

impl Block {
    fn bits(mut self) -> usize {
        self.letters[256] = 1;
        let mut all = self.more;
        let mut lengths = Vec::new();
        for counts in [&self.letters[..], &self.distances[..]] {
            let l = huffman(counts);
            all += l
                .iter()
                .zip(counts)
                .map(|(l, c)| l * *c as usize)
                .sum::<usize>();
            let used = l.iter().rposition(|l| *l > 0).map_or(1, |i| i + 1);
            lengths.extend(&l[..used]);
        }
        // The lengths themselves: a code of its own, with runs of zeros and of the same length.
        let mut counts = [0; 19];
        let mut at = 0;
        while at < lengths.len() {
            let run = lengths[at..]
                .iter()
                .take_while(|l| **l == lengths[at])
                .count();
            let (code, more, run) = match (lengths[at], run) {
                (0, 11..) => (18, 7, run.min(138)),
                (0, 3..) => (17, 3, run),
                (l, 4..) if at == 0 || lengths[at - 1] != l => (l, 0, 1),
                (l, 3..) if at > 0 && lengths[at - 1] == l => (16, 2, run.min(6)),
                (l, _) => (l, 0, 1),
            };
            counts[code.min(18)] += 1;
            all += more;
            at += run;
        }
        let l = huffman(&counts);
        all + l
            .iter()
            .zip(counts)
            .map(|(l, c)| l * c as usize)
            .sum::<usize>()
            + 3
            + 14
            + 19 * 3
    }
}

/// The length of each letter's code. Not held to deflate's 15 bits, which hardly ever matters.
fn huffman(counts: &[u32]) -> Vec<usize> {
    let mut lengths = vec![0; counts.len()];
    let mut parts: Vec<(u32, Vec<usize>)> = Vec::new();
    for (i, c) in counts.iter().enumerate().filter(|(_, c)| **c > 0) {
        parts.push((*c, vec![i]));
    }
    if let [(_, only)] = &parts[..] {
        lengths[only[0]] = 1;
        return lengths;
    }
    parts.sort_by_key(|p| std::cmp::Reverse(p.0));
    while parts.len() > 1 {
        let (Some(a), Some(mut b)) = (parts.pop(), parts.pop()) else {
            break;
        };
        b.1.extend(a.1);
        for i in &b.1 {
            lengths[*i] += 1;
        }
        let sum = a.0 + b.0;
        let at = parts.partition_point(|p| p.0 > sum);
        parts.insert(at, (sum, b.1));
    }
    lengths
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::conv::yaz0::decompress;

    fn unpack(mut from: &[u8]) -> Vec<u8> {
        fn take(from: &mut &[u8]) -> usize {
            let b = from[0];
            *from = &from[1..];
            b.into()
        }
        fn count(from: &mut &[u8], first: usize) -> usize {
            let mut all = first;
            if first < 15 {
                return all;
            }
            loop {
                let b = take(from);
                all += b;
                if b < 255 {
                    break;
                }
            }
            all
        }
        let mut out: Vec<u8> = Vec::new();
        while !from.is_empty() {
            let token = take(&mut from);
            let literals = count(&mut from, token >> 4);
            out.extend(&from[..literals]);
            from = &from[literals..];
            if from.is_empty() {
                assert_eq!(token & 15, 0);
                assert!(out.len() < 5 || literals >= 5);
                break;
            }
            let distance = take(&mut from) | take(&mut from) << 8;
            for _ in 0..count(&mut from, token & 15) + 4 {
                out.push(out[out.len() - distance]);
            }
        }
        out
    }

    /// Slow curves in 16 bits, as an animation has them.
    fn curves(size: usize) -> Vec<u8> {
        let value = |i: usize| (i as f64 / 40.0).sin() * 900.0 + (i % 7) as f64;
        (0..size / 2)
            .flat_map(|i| (value(i) as i16).to_le_bytes())
            .collect()
    }

    #[test]
    fn lz4_comes_back() {
        let mut noise = 1u32;
        let mut random = |_| {
            noise = noise.wrapping_mul(1_103_515_245).wrapping_add(12345);
            (noise >> 16) as u8
        };
        let random: Vec<u8> = (0..5000).map(&mut random).collect();
        let twice = [&random[..], &random[..], &[0; 70000], &random[..300]].concat();
        for size in [0, 1, 4, 5, 12, 13, 14, 17, 32, 271, 4096] {
            for data in [
                &random[..size],
                &twice[..size],
                &vec![7; size],
                &curves(size),
            ] {
                assert_eq!(unpack(&lz4(data)), data);
            }
        }
        assert_eq!(unpack(&lz4(&twice)), twice);
        assert!(lz4(&twice).len() < 5000 + 400 + 700);
    }

    #[test]
    fn yaz0_comes_back() {
        assert_eq!(yaz0(&[]).len(), 16);
        assert_eq!(yaz0(&[1, 2, 3, 4]).len(), 16 + 4 + 1);
        assert_eq!(yaz0(&[7; 1 + 273 + 10]).len(), 16 + 1 + 3 + 2 + 1);
        let far = [&curves(64)[..], &[0; 5000], &curves(64)].concat();
        assert!(yaz0(&far).len() > lz4(&far).len());
        let near = [&curves(900)[..], &[3; 4096 - 900], &curves(900)].concat();
        for size in 0..40 {
            let runs = [&vec![5; size][..], &[1, 2, 3], &vec![5; 300]].concat();
            assert_eq!(decompress(&yaz0(&runs)).unwrap(), runs);
        }
        for data in [&far, &near, &curves(9999), &vec![0; 70000]] {
            assert_eq!(&decompress(&yaz0(data)).unwrap(), data);
        }
    }

    #[test]
    fn deflate_counts() {
        assert_eq!(steps(7, 4), (7, 0));
        assert_eq!(steps(8, 4), (8, 1));
        assert_eq!(steps(224, 4), (27, 5));
        assert_eq!(steps(4, 2), (4, 1));
        assert_eq!(steps(24576, 2), (29, 13));
        assert!(deflate(&[0; 100_000]) < 200);
        // Python's zlib.compress(data, 9) makes 10,628 bytes of these.
        let size = deflate(&curves(20000));
        assert!((10_500..10_700).contains(&size), "{size}");
        assert!(deflate(&[]) < 20);
        assert!(size < lz4(&curves(20000)).len());
    }
}
