//! Writers for the Wii's file types, one module each. All big-endian, all from the numbers and names they are given.
//!
//! The layouts are those the converters in `prep/core/src/conv/` read, which come from Petari's structs.

pub mod archive;
pub mod camera;
pub mod collision;
pub mod disc;
pub mod font;
pub mod ghost;
pub mod layout;
pub mod message;
pub mod model;
pub mod motion;
pub mod movie;
pub mod particle;
pub mod program;
pub mod sound;
pub mod table;
pub mod texture;

/// A big-endian file in the making.
#[derive(Clone, Default)]
pub struct Big(pub Vec<u8>);

impl Big {
    pub fn new() -> Self {
        Self::default()
    }
    pub fn len(&self) -> usize {
        self.0.len()
    }
    pub fn is_empty(&self) -> bool {
        self.0.is_empty()
    }
    pub fn bytes(&mut self, v: &[u8]) -> &mut Self {
        self.0.extend(v);
        self
    }
    pub fn u16(&mut self, v: u16) -> &mut Self {
        self.bytes(&v.to_be_bytes())
    }
    pub fn u16s(&mut self, v: &[u16]) -> &mut Self {
        v.iter().fold(self, |b, v| b.u16(*v))
    }
    pub fn u32(&mut self, v: u32) -> &mut Self {
        self.bytes(&v.to_be_bytes())
    }
    pub fn u32s(&mut self, v: &[u32]) -> &mut Self {
        v.iter().fold(self, |b, v| b.u32(*v))
    }
    pub fn f32s(&mut self, v: &[f32]) -> &mut Self {
        v.iter().fold(self, |b, v| b.u32(v.to_bits()))
    }
    pub fn zeros(&mut self, count: usize) -> &mut Self {
        self.0.resize(self.0.len() + count, 0);
        self
    }
    /// Text in a field of fixed size, which must leave room for a zero unless it fills the field.
    pub fn name(&mut self, v: &str, size: usize) -> &mut Self {
        assert!(v.len() <= size, "{v} is longer than {size}");
        self.bytes(v.as_bytes()).zeros(size - v.len())
    }
    /// Text and a zero.
    pub fn text(&mut self, v: &str) -> &mut Self {
        self.bytes(v.as_bytes()).zeros(1)
    }
    /// UTF-16 and a zero.
    pub fn wide(&mut self, v: &str) -> &mut Self {
        v.encode_utf16().fold(self, |b, c| b.u16(c)).u16(0)
    }
    pub fn align(&mut self, to: usize) -> &mut Self {
        self.zeros(self.0.len().next_multiple_of(to) - self.0.len())
    }
    pub fn set(&mut self, at: usize, v: u32) -> &mut Self {
        self.0[at..at + 4].copy_from_slice(&v.to_be_bytes());
        self
    }
    pub fn set16(&mut self, at: usize, v: u16) -> &mut Self {
        self.0[at..at + 2].copy_from_slice(&v.to_be_bytes());
        self
    }
    /// Puts `data` at the next multiple of 4 and its place in the header field at `field`.
    pub fn table(&mut self, field: usize, data: &Big) -> &mut Self {
        self.align(4);
        let at = self.0.len() as u32;
        self.set(field, at).bytes(&data.0)
    }
}

/// `count` of anything as a 16-bit field.
pub fn short(count: usize) -> u16 {
    u16::try_from(count).expect("too many for a 16-bit count")
}

/// A block with a four-letter name and its size, as in layouts, fonts, messages and particles.
pub fn block(kind: &str, body: &Big) -> Vec<u8> {
    let mut b = Big::new();
    b.name(kind, 4).u32(0).bytes(&body.0).align(4);
    let size = b.len() as u32;
    b.set(4, size);
    b.0
}

/// The file header that layouts and fonts share.
pub fn nw4r_file(kind: &str, version: u16, blocks: &[Vec<u8>]) -> Vec<u8> {
    let blocks_size: usize = blocks.iter().map(Vec::len).sum();
    let mut b = Big::new();
    b.name(kind, 4).u16s(&[0xFEFF, version]);
    b.u32(16 + blocks_size as u32);
    b.u16s(&[16, short(blocks.len())]).bytes(&blocks.concat());
    b.0
}

/// Numbers that look random and are the same everywhere.
pub struct Noise(pub u32);

impl Noise {
    /// A different row of numbers for each name.
    pub fn named(name: &str) -> Self {
        Noise(hash31(name) | 1)
    }

    pub fn next(&mut self, below: u32) -> u32 {
        self.0 = self.0.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
        ((u64::from(self.0) * u64::from(below)) >> 32) as u32
    }
}

/// The hash of column names in tables (`JGadget::getHashCode`).
pub fn hash31(name: &str) -> u32 {
    let step = |h: u32, b: u8| h.wrapping_mul(31).wrapping_add(b.into());
    name.bytes().fold(0, step)
}
