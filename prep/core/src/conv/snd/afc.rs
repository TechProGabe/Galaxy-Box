//! The Wii's sample formats, as its sound DSP decodes them.
//!
//! The DSP's program isn't part of Petari. Petari has the coefficients (`JASDsp::DSPADPCM_FILTER`) and the block sizes
//! (`COMP_BLOCKSAMPLES`, `COMP_BLOCKBYTES`); the steps between them are the ones emulators and players agree on.

/// `JASWaveInfo::mFormat`.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Format {
    /// 16 samples in 9 bytes: a header byte, then 4 bits a sample.
    Afc4 = 0,
    /// 16 samples in 5 bytes: the same header byte, then 2 bits a sample.
    Afc2 = 1,
    Pcm8 = 2,
    Pcm16 = 3,
}

/// Samples in a block of the two compressed formats.
const BLOCK: usize = 16;

/// Pairs of factors for the last sample and the one before it, in 2048ths.
const FILTER: [[i32; 2]; 16] = [
    [0, 0],
    [2048, 0],
    [0, 2048],
    [1024, 1024],
    [4096, -2048],
    [3584, -1536],
    [3072, -1024],
    [4608, -2560],
    [4200, -2248],
    [4800, -2300],
    [5120, -3072],
    [2048, -2048],
    [1024, -1024],
    [-1024, 1024],
    [-1024, 0],
    [-2048, 0],
];

/// What the decoder remembers: the last sample, then the one before it.
pub type History = [i16; 2];

impl Format {
    pub fn from_number(n: u32) -> Option<Self> {
        [Self::Afc4, Self::Afc2, Self::Pcm8, Self::Pcm16]
            .get(n as usize)
            .copied()
    }

    /// Bytes that hold the first `samples` samples.
    pub fn bytes(self, samples: usize) -> usize {
        match self {
            Self::Afc4 => samples.div_ceil(BLOCK) * 9,
            Self::Afc2 => samples.div_ceil(BLOCK) * 5,
            Self::Pcm8 => samples,
            Self::Pcm16 => samples * 2,
        }
    }

    /// Appends samples `from` to `to` to `out`. `history` is what the decoder holds before `from`, and after the call
    /// what it holds before `to`. What lies past the end of `data` is silence, but callers check the size first.
    pub fn decode(
        self,
        data: &[u8],
        from: usize,
        to: usize,
        history: &mut History,
        out: &mut Vec<i16>,
    ) {
        let byte = |at: usize| data.get(at).copied().unwrap_or(0);
        out.reserve(to.saturating_sub(from));
        match self {
            Self::Pcm8 => out.extend((from..to).map(|i| i16::from(byte(i) as i8) << 8)),
            Self::Pcm16 => {
                out.extend((from..to).map(|i| i16::from_be_bytes([byte(i * 2), byte(i * 2 + 1)])))
            }
            Self::Afc4 | Self::Afc2 => {
                let size = self.bytes(BLOCK);
                let [mut last, mut before] = history.map(i32::from);
                let mut i = from;
                while i < to {
                    let at = i / BLOCK * size;
                    let head = byte(at);
                    let [a, b] = FILTER[usize::from(head & 15)];
                    let shift = u32::from(head >> 4);
                    for n in i % BLOCK..(to - i / BLOCK * BLOCK).min(BLOCK) {
                        // The first sample of a byte is in its high bits. Shifting up as i8 and down again gives the sign.
                        let step = if self == Self::Afc4 {
                            let pair = byte(at + 1 + n / 2) << (n % 2 * 4);
                            i32::from(pair as i8 >> 4) << shift
                        } else {
                            let four = byte(at + 1 + n / 4) << (n % 4 * 2);
                            i32::from(four as i8 >> 6) << (shift + 2)
                        };
                        // At most 2^30 + 2^28: no overflow.
                        let sum = (step << 11) + a * last + b * before;
                        let sample = (sum >> 11).clamp(-0x8000, 0x7FFF);
                        (before, last) = (last, sample);
                        out.push(sample as i16);
                        i += 1;
                    }
                }
                *history = [last as i16, before as i16];
            }
        }
    }
}

#[cfg(test)]
pub(super) mod tests {
    use super::*;
    use crate::conv::bcsv::tests::Random;

    /// Written separately from the format's description, with floors and signs spelled out: one block at a time, in 64
    /// bits, no shifts of negative numbers.
    fn reference(two_bits: bool, block: &[u8], last: &mut i64, before: &mut i64) -> Vec<i16> {
        let pairs = "0 0 2048 0 0 2048 1024 1024 4096 -2048 3584 -1536 3072 -1024 4608 -2560 4200 -2248 4800 -2300 \
                     5120 -3072 2048 -2048 1024 -1024 -1024 1024 -1024 0 -2048 0";
        let pairs: Vec<i64> = pairs.split(' ').map(|n| n.parse().unwrap()).collect();
        let (scale, index) = (2i64.pow(u32::from(block[0]) / 16), block[0] as usize % 16);
        let bits: String = block[1..].iter().map(|b| format!("{b:08b}")).collect();
        let width = if two_bits { 2 } else { 4 };
        let mut out = Vec::new();
        for n in 0..16 {
            let code = i64::from_str_radix(&bits[n * width..][..width], 2).unwrap();
            let signed = if two_bits {
                [0, 1, -2, -1][code as usize] * 4
            } else {
                (code + 8) % 16 - 8
            };
            let sum =
                signed * scale * 2048 + pairs[index * 2] * *last + pairs[index * 2 + 1] * *before;
            let sample = sum.div_euclid(2048).clamp(-32768, 32767);
            *before = *last;
            *last = sample;
            out.push(sample as i16);
        }
        out
    }

    #[test]
    fn matches_the_reference_on_random_blocks() {
        let mut random = Random(0x5EED);
        for (format, size) in [(Format::Afc4, 9), (Format::Afc2, 5)] {
            // Every header byte many times over.
            let mut data: Vec<u8> = (0..size * 256 * 40)
                .map(|_| random.next(256) as u8)
                .collect();
            for (n, block) in data.chunks_mut(size).enumerate() {
                block[0] = n as u8;
            }
            let (mut last, mut before) = (0, 0);
            let expected: Vec<i16> = data
                .chunks(size)
                .flat_map(|b| reference(size == 5, b, &mut last, &mut before))
                .collect();
            let (mut out, mut history) = (Vec::new(), [0; 2]);
            format.decode(&data, 0, expected.len(), &mut history, &mut out);
            assert!(out == expected);
            assert_eq!(history.map(i64::from), [last, before]);

            // In pieces that start and end inside blocks, with the history carried over.
            let (mut pieces, mut history, mut at) = (Vec::new(), [0; 2], 0);
            while at < expected.len() {
                let to = (at + 1 + random.next(70) as usize).min(expected.len());
                format.decode(&data, at, to, &mut history, &mut pieces);
                at = to;
            }
            assert!(pieces == expected);
        }
    }

    #[test]
    fn known_blocks() {
        let one = |format: Format, data: &[u8], n| {
            let mut out = Vec::new();
            format.decode(data, 0, n, &mut [100, 50], &mut out);
            out
        };
        // Scale 4, no filter: 1, -1, 7, -8, then zeros.
        let mut block = [0x20, 0x1F, 0x78, 0, 0, 0, 0, 0, 0];
        assert_eq!(one(Format::Afc4, &block, 5), [4, -4, 28, -32, 0]);
        // Filter 1 repeats the last sample and adds.
        block[0] = 0x21;
        assert_eq!(one(Format::Afc4, &block, 5), [104, 100, 128, 96, 96]);
        assert_eq!(
            one(Format::Afc2, &[0x00, 0b00_01_10_11, 0, 0, 0], 5),
            [0, 4, -8, -4, 0]
        );
        assert_eq!(one(Format::Pcm8, &[0x7F, 0x80], 2), [0x7F00, -0x8000]);
        assert_eq!(
            one(Format::Pcm16, &[0x12, 0x34, 0xFF, 0xFE], 2),
            [0x1234, -2]
        );
        assert_eq!(Format::Afc4.bytes(17), 18);
        assert_eq!(Format::Afc2.bytes(17), 10);
    }
}
