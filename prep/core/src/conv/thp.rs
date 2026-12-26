//! Movies: THP. **Copied as they are**, big-endian: the console's player (G15) reads the frames byte by byte and swaps
//! the few sizes around them. This checks everything the player relies on, down to each frame's place.

use super::{be, ConvertError, Converter, Emit, Input, Output};
use crate::pack::format::Kind;

/// The "copy as is" rule for movies.
pub struct Movie;

impl Converter for Movie {
    fn name(&self) -> &'static str {
        "thp"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["thp"])
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        check(input.data).map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::MOVIE,
            flags: 0,
            data: input.data.to_vec(),
        })
    }
}

const VERSION: u32 = 0x11000;
const VIDEO: u8 = 0;
const AUDIO: u8 = 1;

fn check(data: &[u8]) -> Result<(), String> {
    let word = |at: usize| be::u32(data, at).ok_or(format!("ends before {at:#x}"));
    let head = |i: usize| word(i * 4);
    if data.get(..4) != Some(b"THP\0") {
        return Err("not a THP movie".into());
    }
    if head(1)? != VERSION {
        return Err(format!("unknown version {:#x}", head(1)?));
    }
    let (biggest, samples) = (head(2)?, head(3)?);
    let rate = f32::from_bits(head(4)?);
    let (frames, first_size) = (head(5)?, head(6)?);
    let (parts_at, movie_at) = (head(8)? as usize, head(10)? as usize);
    if !(1.0..=120.0).contains(&rate) {
        return Err(format!("{rate} frames per second"));
    }
    if frames == 0 {
        return Err("no frames".into());
    }

    // The player reads 32 bytes at a time from here, one component after another.
    let count = word(parts_at)? as usize;
    let kinds = parts_at.saturating_add(4);
    let kinds = data.get(kinds..kinds.saturating_add(16));
    let kinds = match kinds {
        Some(k) if (1..=2).contains(&count) => &k[..count],
        _ => return Err(format!("{count} components")),
    };
    let mut at = parts_at.saturating_add(20);
    let mut tracks = 1;
    match kinds {
        [VIDEO] | [VIDEO, AUDIO] => {}
        _ => return Err(format!("unknown components {kinds:?}")),
    }
    let (width, height) = (word(at)?, word(at.saturating_add(4))?);
    word(at.saturating_add(8))?;
    at = at.saturating_add(12);
    // Whole 16x16 blocks, and no bigger than the screen.
    let fits = |size: u32| size > 0 && size % 16 == 0 && size <= 1024;
    if !fits(width) || !fits(height) {
        return Err(format!("{width}x{height} pixels"));
    }
    if kinds.len() == 2 {
        let (channels, frequency) = (word(at)?, word(at.saturating_add(4))?);
        tracks = word(at.saturating_add(12))? as usize;
        if !(1..=2).contains(&channels) || !(8000..=48000).contains(&frequency) {
            return Err(format!("{channels} channels at {frequency} Hz"));
        }
        if tracks == 0 || samples == 0 {
            return Err("sound without tracks or samples".into());
        }
    }

    // Each frame starts with the size of the next one.
    let (mut at, mut size) = (movie_at, first_size);
    for i in 0..frames {
        let bad = |what: &str| Err(format!("frame {i} at {at:#x} {what}"));
        let length = size as usize;
        if size > biggest {
            return bad("is bigger than the header says");
        }
        if length < 8 + count * 4 || length > data.len().saturating_sub(at) {
            return bad("doesn't fit in the file");
        }
        let video = word(at + 8)? as usize;
        let sound = if count == 2 {
            (word(at + 12)? as usize).saturating_mul(tracks)
        } else {
            0
        };
        if video.saturating_add(sound) > length - 8 - count * 4 {
            return bad("is smaller than its parts");
        }
        size = word(at)?;
        at += length;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::super::convert;
    use super::super::lyt::tests::{error, Big, Reader};
    use super::*;

    fn sample(sound: bool) -> Vec<u8> {
        let frames = [100u32, 60, 80];
        let mut b = Big::default();
        b.name("THP", 4).u32s(&[VERSION, 100, 1200]).f32s(&[29.97]);
        b.u32s(&[3, frames[0], 240, 0x30, 0, 0, 0]);
        b.u32(1 + sound as u32);
        b.bytes(&[VIDEO, if sound { AUDIO } else { 0xFF }]);
        b.bytes(&[0xFF; 14]).u32s(&[640, 368, 0]);
        if sound {
            b.u32s(&[2, 32000, 3600, 1]);
        }
        let movie = b.len() as u32;
        b.set(0x28, movie);
        for (i, size) in frames.iter().enumerate() {
            let end = b.len() + *size as usize;
            b.u32s(&[frames[(i + 1) % 3], frames[(i + 2) % 3]]);
            b.u32(size - 40);
            if sound {
                b.u32(20);
            }
            b.floats(4);
            b.zeros(end - b.len());
        }
        b.0
    }

    /// `THPSimplePlayerWrapper`: which bytes it would hand to the decoders.
    fn frames(data: &[u8]) -> Vec<(usize, usize)> {
        let r = Reader::new(data, false);
        let mut out = Vec::new();
        let (mut at, mut size) = (r.u32(0x28), r.u32(0x18));
        let count = r.u32(r.u32(0x20));
        let tracks = if count == 2 {
            r.u32(r.u32(0x20) + 44)
        } else {
            1
        };
        for _ in 0..r.u32(0x14) {
            let _ = &data[at..at + size];
            let mut part = at + 8 + count * 4;
            for c in 0..count {
                let length = r.u32(at + 8 + c * 4) * if c == 1 { tracks } else { 1 };
                assert!(part + length <= at + size);
                out.push((part, length));
                part += length;
            }
            (at, size) = (at + size, r.u32(at));
        }
        out
    }

    #[test]
    fn movies_are_copied() {
        for sound in [false, true] {
            let old = sample(sound);
            let mut out = Vec::new();
            convert(&Input::new("MovieData/A.thp", &old), &mut |o| {
                out.push(o);
                Ok(())
            })
            .unwrap();
            assert_eq!((out[0].kind, &out[0].data), (Kind::MOVIE, &old));
            assert_eq!(frames(&old).len(), if sound { 6 } else { 3 });
        }
    }

    #[test]
    fn damage_never_panics() {
        let old = sample(true);
        for at in 0..old.len() {
            assert!(check(&old[..at]).is_err());
            for value in [0, 1, 4, 0x7F, 0x80, 0xFF] {
                let mut bad = old.clone();
                bad[at] = value;
                if check(&bad).is_ok() {
                    frames(&bad);
                }
            }
        }
    }

    #[test]
    fn mistakes_are_named() {
        let with = |at: usize, value: u32| {
            let mut bad = Big(sample(true));
            bad.set(at, value);
            check(&bad.0)
        };
        error(with(0, 0), "not a THP");
        error(with(4, 0x10000), "unknown version 0x10000");
        error(with(0x14, 4), "frame 3 at");
        error(with(0x18, 101), "bigger than the header says");
        error(with(0x30, 3), "3 components");
        error(with(0x34, 0x0201_0000), "unknown components");
        error(with(0x44, 641), "641x368");
    }
}
