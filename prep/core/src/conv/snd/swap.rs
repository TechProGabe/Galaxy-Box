//! Turns the numbers of a big-endian file around, each one once.

use crate::conv::be;

/// Copies a file, turning around the numbers it is told about. Two tables that disagree about a byte (a damaged offset
/// or count) are an error, never a number turned twice. What nothing has claimed at the end becomes zero, so that
/// nothing goes into the pack as if it had been converted.
pub struct Swap<'a> {
    src: &'a [u8],
    out: Vec<u8>,
    /// Per byte: 0 while not claimed, else size and place in the number.
    claimed: Vec<u8>,
    /// The end of the last thing that was claimed. Whoever wants to know sets it back first.
    pub end: usize,
}

impl<'a> Swap<'a> {
    pub fn new(src: &'a [u8]) -> Self {
        Swap {
            src,
            out: vec![0; src.len()],
            claimed: vec![0; src.len()],
            end: 0,
        }
    }

    fn numbers(&mut self, at: usize, size: usize, count: usize) -> Result<(), String> {
        let end = count.checked_mul(size).and_then(|n| n.checked_add(at));
        let Some(end) = end.filter(|e| *e <= self.src.len()) else {
            return Err(format!("{count} values at {at:#x} don't fit in the file"));
        };
        self.end = self.end.max(end);
        for i in at..end {
            let byte = (i - at) % size;
            let mark = (size + byte) as u8;
            if self.claimed[i] != 0 && self.claimed[i] != mark {
                return Err(format!("two tables overlap at {i:#x}"));
            }
            self.claimed[i] = mark;
            self.out[i - byte + size - 1 - byte] = self.src[i];
        }
        Ok(())
    }

    /// Bytes and text: copied.
    pub fn bytes(&mut self, at: usize, count: usize) -> Result<(), String> {
        self.numbers(at, 1, count)
    }

    pub fn halves(&mut self, at: usize, count: usize) -> Result<(), String> {
        self.numbers(at, 2, count)
    }

    pub fn words(&mut self, at: usize, count: usize) -> Result<(), String> {
        self.numbers(at, 4, count)
    }

    /// Copies what no table has claimed between two places.
    pub fn rest(&mut self, from: usize, to: usize) -> Result<(), String> {
        if from > to || to > self.src.len() {
            return Err(format!("{from:#x} to {to:#x} isn't in the file"));
        }
        for i in from..to {
            if self.claimed[i] == 0 {
                self.claimed[i] = 1;
                self.out[i] = self.src[i];
            }
        }
        Ok(())
    }

    /// Text up to and with its zero.
    pub fn text(&mut self, at: usize) -> Result<(), String> {
        let text = self.src.get(at..).unwrap_or_default();
        let length = text.iter().position(|b| *b == 0);
        let length = length.ok_or_else(|| format!("the text at {at:#x} doesn't end"))?;
        self.bytes(at, length + 1)
    }

    /// A number as it is on the disc. For counts and offsets.
    pub fn word(&self, at: usize) -> Result<usize, String> {
        be::u32(self.src, at)
            .map(|n| n as usize)
            .ok_or_else(|| cut(at))
    }

    /// Another number than the disc has.
    pub fn put(&mut self, at: usize, value: usize) -> Result<(), String> {
        self.words(at, 1)?;
        self.out[at..at + 4].copy_from_slice(&(value as u32).to_le_bytes());
        Ok(())
    }

    /// Claims a number and gives it.
    pub fn take(&mut self, at: usize) -> Result<usize, String> {
        self.words(at, 1)?;
        self.word(at)
    }

    /// Claims a count and as many words after it, and gives those.
    pub fn list(&mut self, at: usize) -> Result<Vec<usize>, String> {
        let count = self.take(at)?;
        self.array(at + 4, count)
    }

    pub fn array(&mut self, at: usize, count: usize) -> Result<Vec<usize>, String> {
        self.words(at, count)?;
        (0..count).map(|i| self.word(at + i * 4)).collect()
    }

    pub fn tag(&self, at: usize) -> Result<&'a [u8], String> {
        at.checked_add(4)
            .and_then(|end| self.src.get(at..end))
            .ok_or_else(|| cut(at))
    }

    pub fn finish(self) -> Vec<u8> {
        self.out
    }
}

fn cut(at: usize) -> String {
    format!("ends before {at:#x}")
}

/// An offset from `base`.
pub fn plus(base: usize, offset: usize) -> Result<usize, String> {
    let sum = base.checked_add(offset).filter(|n| *n < 1 << 31);
    sum.ok_or_else(|| format!("the offset {offset:#x} is outside the file"))
}
