//! Streamed music (`.ast`): `JASAramStream::Header`, then blocks that hold a piece of every channel.

use super::adpcm;
use super::afc::{Format, History};
use super::fit::{Fit, Sound};
use crate::conv::be;

/// The game's block for one channel, in bytes: 280 blocks of Xbox ADPCM.
const BLOCK: usize = 0x2760;
const BLOCK_SAMPLES: usize = BLOCK / adpcm::BYTES * adpcm::SAMPLES;
const SECTOR: usize = 2048;
const HEADER: usize = 0x40;
const BLOCK_HEADER: usize = 0x20;
/// The header's size field, and with it everything else, fits in 32 bits with room to spare.
const MOST_SAMPLES: usize = 1 << 28;
/// The chip's own output rate is the highest that makes sense for music.
const RATES: std::ops::RangeInclusive<u32> = 4000..=48000;
/// Blocks on the disc are filled up to 32 bytes for each channel, but the last one's filling can be missing.
const MISSING: usize = 32;

struct Source<'a> {
    format: Format,
    /// For each block, where its first channel's data starts, and its bytes for one channel.
    blocks: Vec<(usize, usize)>,
    data: &'a [u8],
    count: usize,
    loop_start: Option<usize>,
}

impl Source<'_> {
    fn channel(&self, channel: usize) -> Vec<i16> {
        let mut out = Vec::with_capacity(self.count);
        let mut history: History = [0; 2];
        for (at, size) in &self.blocks {
            let start = (at + channel * size).min(self.data.len());
            let data = &self.data[start..(start + size).min(self.data.len())];
            let there = samples_in(self.format, *size).min(self.count - out.len());
            self.format.decode(data, 0, there, &mut history, &mut out);
        }
        out
    }
}

fn samples_in(format: Format, bytes: usize) -> usize {
    match format {
        Format::Afc4 => bytes / 9 * 16,
        _ => bytes / 2,
    }
}

pub fn convert(data: &[u8]) -> Result<Vec<u8>, String> {
    let word = |at: usize| be::u32(data, at).ok_or(format!("ends before {at:#x}"));
    if data.get(..4) != Some(b"STRM") {
        return Err("not a stream".into());
    }
    let format = match word(8)? >> 16 {
        0 => Format::Afc4,
        1 => Format::Pcm16,
        n => return Err(format!("unknown sample format {n}")),
    };
    let (channels, looped) = (word(0xC)? >> 16, word(0xC)? & 0xFFFF != 0);
    // `JASAramStream::CHANNEL_MAX`.
    if !(1..=6).contains(&channels) {
        return Err(format!("{channels} channels"));
    }
    let channels = channels as usize;
    let rate = word(0x10)?;
    if !RATES.contains(&rate) {
        return Err(format!("{rate} samples a second"));
    }
    let [count, start, end] = [word(0x14)?, word(0x18)?, word(0x1C)?].map(|n| n as usize);
    let count = if looped { end } else { count };

    let (mut blocks, mut held, mut at) = (Vec::new(), 0usize, HEADER);
    while held < count {
        if data.get(at..at.saturating_add(4)) != Some(b"BLCK") {
            return Err(format!(
                "no block at {at:#x}, after {held} of {count} samples"
            ));
        }
        let size = word(at + 4)? as usize;
        let first = at + BLOCK_HEADER;
        let next = size.saturating_mul(channels).saturating_add(first);
        if samples_in(format, size) == 0 || next > data.len() + MISSING * channels {
            return Err(format!("the block at {at:#x} doesn't fit in the file"));
        }
        blocks.push((first, size));
        held += samples_in(format, size);
        at = next;
    }
    let looped = looped.then_some((start, end));
    let fit = Fit::new(count, looped, BLOCK_SAMPLES, BLOCK_SAMPLES, MOST_SAMPLES)?;
    let source = Source {
        format,
        blocks,
        data,
        count,
        loop_start: looped.map(|l| l.0),
    };

    let stride = (BLOCK_HEADER + BLOCK * channels).next_multiple_of(SECTOR);
    let blocks = fit.samples / BLOCK_SAMPLES;
    let mut out = vec![0; SECTOR + stride * blocks];
    let mut put = |at: usize, bytes: &[u8]| out[at..at + bytes.len()].copy_from_slice(bytes);
    let word = |n: usize| (n as u32).to_le_bytes();
    let half = |n: usize| (n as u16).to_le_bytes();
    let exact = fit.rate(rate as f32);
    let end = match fit.loop_start {
        Some(_) => fit.samples,
        None => count.next_multiple_of(adpcm::SAMPLES),
    };
    put(0, b"STRM");
    put(4, &word(stride * blocks));
    put(0xA, &half(4));
    put(0xC, &half(channels));
    put(
        0xE,
        &half(if fit.loop_start.is_some() { 0xFFFF } else { 0 }),
    );
    put(0x10, &word(exact.round() as usize));
    put(0x14, &word(fit.samples));
    put(0x18, &word(fit.loop_start.unwrap_or(0)));
    put(0x1C, &word(end));
    put(0x20, &word(BLOCK));
    put(0x24, &exact.to_le_bytes());
    put(0x28, &data[0x28..0x29]);
    for b in 0..blocks {
        put(SECTOR + b * stride, b"BLCK");
        put(SECTOR + b * stride + 4, &word(BLOCK));
    }
    // One channel after the other, so that only one is ever held decoded.
    for c in 0..channels {
        let samples = source.channel(c);
        let sound = Sound {
            samples: &samples,
            loop_start: source.loop_start,
            fit,
        };
        for (b, piece) in sound.encode().chunks(BLOCK).enumerate() {
            put(SECTOR + b * stride + BLOCK_HEADER + c * BLOCK, piece);
        }
    }
    Ok(out)
}
