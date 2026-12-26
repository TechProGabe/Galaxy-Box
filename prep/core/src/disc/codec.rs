//! Compression inside RVZ and WIA files, written from the format description in Dolphin's `docs/WiaAndRvz.md`.

use std::io::{self, Read};

use super::source::{be16, be32, Section, Source};
use super::DiscError;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) enum Method {
    None,
    /// WIA only: leaves out runs of zeros.
    Purge,
    Bzip2,
    /// With the settings byte and dictionary size.
    Lzma(u8, u32),
    Lzma2(u32),
    Zstd,
}

impl Method {
    /// `settings` is the header's length byte and up to 7 bytes for the decompressor.
    pub fn from_header(number: u32, rvz: bool, settings: &[u8]) -> Result<Self, DiscError> {
        let damaged = || DiscError::damaged("compression settings");
        let len = settings.first().map_or(0, |n| *n as usize);
        let settings = settings.get(1..1 + len).ok_or_else(damaged)?;
        Ok(match number {
            0 => Self::None,
            1 if !rvz => Self::Purge,
            2 => Self::Bzip2,
            3 => match *settings {
                // The first byte packs three settings; this is the largest that means anything.
                [p, a, b, c, d] if p < 9 * 5 * 5 => Self::Lzma(p, u32::from_le_bytes([a, b, c, d])),
                _ => return Err(damaged()),
            },
            4 => match *settings {
                [40] => Self::Lzma2(u32::MAX),
                [p] if p < 40 => Self::Lzma2((2 | (p as u32 & 1)) << (p / 2 + 11)),
                _ => return Err(damaged()),
            },
            5 if rvz => Self::Zstd,
            n => return Err(DiscError::UnsupportedCompression(n)),
        })
    }
}

/// A compressed piece of the file.
pub(super) struct Piece {
    pub method: Method,
    pub offset: u64,
    pub len: u64,
    /// Lists of hash exceptions in front of the data. Game data has one per 2 MiB, at least one.
    pub exception_lists: usize,
    /// RVZ only: junk data is stored as the seed that makes it. Holds the offset the junk generator counts from.
    pub packed: Option<u64>,
}

/// More than there are hashes and padding in 2 MiB, so no real list is longer. Dolphin has the same limit.
const MAX_EXCEPTIONS: usize = 52 * 64;
const EXCEPTION: usize = 22;

/// Fills `out`. Returns whether the piece had hash exceptions; they only matter for rebuilding the encrypted image,
/// so they aren't kept.
pub(super) fn decode(
    source: &mut Source,
    piece: &Piece,
    out: &mut [u8],
    what: &str,
) -> Result<bool, DiscError> {
    let mut section = source.section(piece.offset, piece.len)?;
    let result = decode_section(&mut section, piece, out);
    match (section.failed, result) {
        (Some(e), _) => Err(e.into()),
        (None, Ok(exceptions)) => Ok(exceptions),
        (None, Err(_)) => Err(DiscError::damaged(what)),
    }
}

fn decode_section(section: &mut Section, piece: &Piece, out: &mut [u8]) -> io::Result<bool> {
    // Distances never reach back further than what was unpacked, so a bigger dictionary only costs memory.
    let most = out.len() + piece.exception_lists * (2 + MAX_EXCEPTIONS * EXCEPTION);
    // Packed data can be bigger than what it unpacks to, but not by more than a header and seed per few bytes.
    let most = if piece.packed.is_some() {
        most * 2
    } else {
        most
    };
    let dictionary = |size: u32| size.min(u32::try_from(most).unwrap_or(u32::MAX));
    let mut input: Box<dyn Read> = match piece.method {
        Method::None | Method::Purge => Box::new(section),
        Method::Bzip2 => Box::new(bzip2::read::BzDecoder::new(section)),
        Method::Lzma(settings, size) => Box::new(lzma_rust2::LzmaReader::new_with_props(
            section,
            u64::MAX,
            settings,
            dictionary(size),
            None,
        )?),
        Method::Lzma2(size) => Box::new(lzma_rust2::Lzma2Reader::new(
            section,
            dictionary(size),
            None,
        )),
        Method::Zstd => {
            Box::new(ruzstd::decoding::StreamingDecoder::new(section).map_err(|_| bad())?)
        }
    };

    let mut listed = 0;
    for _ in 0..piece.exception_lists {
        let mut count = [0; 2];
        input.read_exact(&mut count)?;
        let count = be16(&count, 0) as usize;
        if count > MAX_EXCEPTIONS {
            return Err(bad());
        }
        skip(&mut input, count * EXCEPTION)?;
        listed += count;
    }
    if matches!(piece.method, Method::None | Method::Purge) {
        let used = piece.exception_lists * 2 + listed * EXCEPTION;
        skip(&mut input, used.next_multiple_of(4) - used)?;
    }

    match piece.packed {
        _ if piece.method == Method::Purge => {
            let used = (piece.exception_lists * 2 + listed * EXCEPTION).next_multiple_of(4) as u64;
            unpurge(
                &mut input,
                piece.len.checked_sub(used).ok_or_else(bad)?,
                out,
            )?;
        }
        Some(offset) => unpack(&mut input, offset, out)?,
        None => input.read_exact(out)?,
    }
    Ok(listed > 0)
}

fn bad() -> io::Error {
    io::ErrorKind::InvalidData.into()
}

fn skip(input: &mut dyn Read, n: usize) -> io::Result<()> {
    let skipped = io::copy(&mut input.take(n as u64), &mut io::sink())?;
    (skipped == n as u64).then_some(()).ok_or_else(bad)
}

fn unpurge(input: &mut dyn Read, len: u64, out: &mut [u8]) -> io::Result<()> {
    // A hash of the piece follows the segments. Game data is checked against the disc's own hashes instead.
    let mut left = len.checked_sub(20).ok_or_else(bad)?;
    out.fill(0);
    while left > 0 {
        let mut head = [0; 8];
        input.read_exact(&mut head)?;
        let (at, size) = (be32(&head, 0) as usize, be32(&head, 4) as usize);
        let to = at.checked_add(size).and_then(|end| out.get_mut(at..end));
        input.read_exact(to.ok_or_else(bad)?)?;
        left = left.checked_sub(8 + size as u64).ok_or_else(bad)?;
    }
    Ok(())
}

const SEED: usize = 68;

fn unpack(input: &mut dyn Read, offset: u64, out: &mut [u8]) -> io::Result<()> {
    let mut at = 0;
    let mut empty = 0;
    while at < out.len() {
        let mut head = [0; 4];
        input.read_exact(&mut head)?;
        let head = be32(&head, 0);
        let size = (head & 0x7FFF_FFFF) as usize;
        // Records of nothing would let a tiny file keep this loop busy for hours.
        empty += (size == 0) as u32;
        if empty > 1024 {
            return Err(bad());
        }
        let end = at.checked_add(size).filter(|end| *end <= out.len());
        let to = &mut out[at..end.ok_or_else(bad)?];
        if head >> 31 == 0 {
            input.read_exact(to)?;
        } else {
            let mut seed = [0; SEED];
            input.read_exact(&mut seed)?;
            Junk::new(&seed, (offset + at as u64) % 0x8000).fill(to);
        }
        at += size;
    }
    Ok(())
}

/// The generator that made the padding on Wii discs: a lagged Fibonacci generator with lags 32 and 521.
pub(super) struct Junk {
    words: [u32; 521],
    /// Next byte in `words`.
    at: usize,
}

impl Junk {
    pub fn new(seed: &[u8; SEED], skip: u64) -> Self {
        let mut words = [0; 521];
        for (w, b) in words.iter_mut().zip(seed.chunks_exact(4)) {
            *w = be32(b, 0);
        }
        for i in 17..words.len() {
            words[i] = (words[i - 17] << 23) ^ (words[i - 16] >> 9) ^ words[i - 1];
        }
        let mut junk = Junk { words, at: 0 };
        for _ in 0..4 {
            junk.advance();
        }
        for _ in 0..skip / Self::BYTES as u64 {
            junk.advance();
        }
        junk.at = (skip % Self::BYTES as u64) as usize;
        junk
    }

    const BYTES: usize = 521 * 4;

    fn advance(&mut self) {
        for i in 0..32 {
            self.words[i] ^= self.words[i + 521 - 32];
        }
        for i in 32..521 {
            self.words[i] ^= self.words[i - 32];
        }
    }

    pub fn fill(&mut self, out: &mut [u8]) {
        for b in out {
            if self.at == Self::BYTES {
                self.advance();
                self.at = 0;
            }
            // 18 is how the original does it, not a slip for 16.
            *b = (self.words[self.at / 4] >> [24, 18, 8, 0][self.at % 4]) as u8;
            self.at += 1;
        }
    }
}
