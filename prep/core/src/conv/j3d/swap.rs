//! Turning big-endian blocks into little-endian ones, field by field.

use std::fmt::Write;

/// Copies one block of a file, reversing each number.
///
/// Only bytes that were *claimed* reach the output; the rest stays zero. So padding text and fields the game never
/// reads don't end up in the pack as if they had been converted, and a field that two tables disagree on (a wrong
/// offset, a wrong count) is an error, not a number swapped twice.
pub struct Swapper<'a> {
    src: &'a [u8],
    out: Vec<u8>,
    /// Per byte: 0 = not claimed, else [`tag`].
    claimed: Vec<u8>,
}

/// Field sizes of a record, in order: (bytes per field, how many). [`SKIP`] leaves bytes out.
pub type Layout = [(u8, u16)];
/// Bytes the game never reads.
pub const SKIP: u8 = 0;

pub fn layout_size(layout: &Layout) -> usize {
    layout
        .iter()
        .map(|(size, n)| usize::from((*size).max(1)) * usize::from(*n))
        .sum()
}

/// Says which byte of which size of number a byte is: 1; 2, 3; 4 to 7.
fn tag(size: usize, byte: usize) -> u8 {
    (size + byte) as u8
}

impl<'a> Swapper<'a> {
    pub fn new(src: &'a [u8]) -> Self {
        Swapper {
            src,
            out: vec![0; src.len()],
            claimed: vec![0; src.len()],
        }
    }

    pub fn src(&self) -> &'a [u8] {
        self.src
    }

    /// `count` numbers of 1, 2 or 4 bytes. Claiming the same ones again changes nothing.
    pub fn numbers(&mut self, at: usize, size: usize, count: usize) -> Result<(), String> {
        let end = count.checked_mul(size).and_then(|n| n.checked_add(at));
        let Some(end) = end.filter(|e| *e <= self.src.len()) else {
            return Err(format!("{count} values at {at:#x} are outside the block"));
        };
        for i in at..end {
            let byte = (i - at) % size;
            let tag = tag(size, byte);
            if self.claimed[i] != 0 && self.claimed[i] != tag {
                return Err(format!("two tables overlap at {i:#x}"));
            }
            self.claimed[i] = tag;
            self.out[i - byte + size - 1 - byte] = self.src[i];
        }
        Ok(())
    }

    /// `count` records, one after another.
    pub fn records(&mut self, at: usize, layout: &Layout, count: usize) -> Result<(), String> {
        let record = layout_size(layout);
        let fits = count
            .checked_mul(record)
            .and_then(|n| n.checked_add(at))
            .is_some_and(|end| end <= self.src.len());
        if !fits {
            return Err(format!("{count} records at {at:#x} are outside the block"));
        }
        for i in 0..count {
            let mut field = at + i * record;
            for (size, n) in layout {
                let n = usize::from(*n);
                if *size != SKIP {
                    self.numbers(field, usize::from(*size), n)?;
                }
                field += n * usize::from((*size).max(1));
            }
        }
        Ok(())
    }

    /// A `ResNTAB`: names with hashes. Returns the names. An offset of 0 means there is none.
    pub fn names(&mut self, at: usize) -> Result<Vec<&'a [u8]>, String> {
        if at == 0 {
            return Ok(Vec::new());
        }
        let count = usize::from(self.u16(at)?);
        self.numbers(at, 2, 2 + count * 2)?;
        let mut names = Vec::with_capacity(count);
        let mut places = Vec::with_capacity(count);
        for i in 0..count {
            let start = at + usize::from(self.u16(at + 6 + i * 4)?);
            places.push((start, i));
            names.push(&[][..]);
        }
        // By place, so that names ending in the same text are only walked once.
        places.sort_unstable();
        let mut end = 0;
        for (start, i) in places {
            if start >= end {
                let text = self.src.get(start..).unwrap_or_default();
                let Some(length) = text.iter().position(|b| *b == 0) else {
                    return Err(format!("name {i} doesn't end inside the block"));
                };
                end = start + length + 1;
                self.numbers(start, 1, length + 1)?;
            }
            names[i] = &self.src[start..end - 1];
        }
        Ok(names)
    }

    pub fn u8(&self, at: usize) -> Result<u8, String> {
        self.src.get(at).copied().ok_or_else(|| cut(at))
    }

    pub fn u16(&self, at: usize) -> Result<u16, String> {
        u16_at(self.src, at)
    }

    pub fn u32(&self, at: usize) -> Result<u32, String> {
        u32_at(self.src, at)
    }

    /// A 32-bit offset or count.
    pub fn place(&self, at: usize) -> Result<usize, String> {
        self.u32(at).map(|v| v as usize)
    }

    pub fn finish(self) -> Vec<u8> {
        self.out
    }
}

fn cut(at: usize) -> String {
    format!("cut short at {at:#x}")
}

pub fn u16_at(data: &[u8], at: usize) -> Result<u16, String> {
    let b = at.checked_add(2).and_then(|end| data.get(at..end));
    b.map(|b| u16::from_be_bytes([b[0], b[1]]))
        .ok_or_else(|| cut(at))
}

pub fn u32_at(data: &[u8], at: usize) -> Result<u32, String> {
    crate::conv::be::u32(data, at).ok_or_else(|| cut(at))
}

/// One block of a J3D file.
#[derive(Clone, Copy)]
pub struct Block<'a> {
    pub tag: [u8; 4],
    /// Where it starts in the file.
    pub at: usize,
    /// With its 8-byte header.
    pub data: &'a [u8],
}

pub const FILE_HEADER: usize = 32;

/// The blocks of a model or animation file, in order.
pub fn blocks(file: &[u8]) -> Result<Vec<Block<'_>>, String> {
    let count = u32_at(file, 0x0C)? as usize;
    let mut at = FILE_HEADER;
    let mut found = Vec::new();
    for i in 0..count {
        let size = u32_at(file, at.saturating_add(4))? as usize;
        if size < 8 || size % 4 != 0 {
            return Err(format!("block {i} has a size of {size}"));
        }
        let rest = &file[at..];
        // The last block's size may count padding that the file doesn't have.
        if size > rest.len() && i + 1 < count {
            return Err(format!("block {i} is cut short"));
        }
        let data = &rest[..size.min(rest.len())];
        let tag = [data[0], data[1], data[2], data[3]];
        found.push(Block { tag, at, data });
        at += data.len();
    }
    Ok(found)
}

/// Puts a converted file together: header, then blocks, each on 32 bytes and with its new size.
pub fn assemble(magic: &[u8], kind: &[u8], blocks: Vec<([u8; 4], Vec<u8>)>) -> Vec<u8> {
    let mut out = vec![0; FILE_HEADER];
    let reversed = |t: &[u8]| t.iter().rev().copied().collect::<Vec<u8>>();
    out[0..4].copy_from_slice(&reversed(magic));
    out[4..8].copy_from_slice(&reversed(kind));
    out[12..16].copy_from_slice(&(blocks.len() as u32).to_le_bytes());
    for (tag, mut data) in blocks {
        data.resize(data.len().next_multiple_of(32), 0);
        data[0..4].copy_from_slice(&reversed(&tag));
        let size = data.len() as u32;
        data[4..8].copy_from_slice(&size.to_le_bytes());
        out.extend(data);
    }
    let size = out.len() as u32;
    out[8..12].copy_from_slice(&size.to_le_bytes());
    out
}

/// A name for messages: names on the disc can be Shift-JIS.
pub fn printable(name: &[u8]) -> String {
    let mut text = String::new();
    for b in name {
        if b.is_ascii_graphic() || *b == b' ' {
            text.push(char::from(*b));
        } else {
            let _ = write!(text, "%{b:02x}");
        }
    }
    text
}
