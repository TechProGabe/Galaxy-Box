//! Animations of models: the twelve J3D types and `.bas`, which plays sounds along with one.
//!
//! Each moves one thing from its first to its last frame and holds the rest still.

use super::model::{block, file, names};
use super::{short, Big};

/// The types, by extension.
pub const KINDS: [&str; 12] = [
    "bck", "bca", "btk", "brk", "bpk", "bpa", "btp", "bva", "blk", "bla", "bxk", "bxa",
];

/// Values that tracks share, and the tracks.
struct Tracks {
    /// Value by key, or by frame.
    keys: bool,
    frames: u16,
    /// Bytes of a value.
    size: usize,
    count: usize,
    values: Big,
}

impl Tracks {
    fn new(keys: bool, frames: u16, size: usize) -> Self {
        Tracks {
            keys,
            frames,
            size,
            count: 0,
            values: Big::new(),
        }
    }

    fn put(&mut self, v: f32) {
        match self.size {
            4 => self.values.f32s(&[v]),
            2 => self.values.u16(v as i32 as u16),
            _ => self.values.bytes(&[v as i32 as u8]),
        };
        self.count += 1;
    }

    /// A track from one value to another, as it stands in the table.
    fn add(&mut self, from: f32, to: f32) -> Vec<u8> {
        let first = short(self.count);
        let mut track = Big::new();
        if from.to_bits() == to.to_bits() {
            self.put(from);
            track.u16s(&[1, first]);
        } else if self.keys {
            // Frame, value, slope.
            let last = f32::from(self.frames);
            for v in [0.0, from, 0.0, last, to, 0.0] {
                self.put(v);
            }
            track.u16s(&[2, first]);
        } else {
            for i in 0..=self.frames {
                self.put(from + (to - from) * f32::from(i) / f32::from(self.frames));
            }
            track.u16s(&[self.frames + 1, first]);
        }
        if self.keys {
            track.u16(0);
        }
        track.0
    }
}

/// `targets` are materials by name. For `bck`, `bca`, `bva`, `blk`, `bla`, `bxk` and `bxa` only their number counts:
/// these go by joint, shape or vertex number.
pub fn animation<S: AsRef<str>>(kind: &str, frames: u16, looped: bool, targets: &[S]) -> Vec<u8> {
    let count = targets.len();
    let n = short(count);
    let keys = kind.ends_with('k');
    let numbers = || {
        let mut b = Big::new();
        (0..n).for_each(|i| {
            b.u16(i);
        });
        b
    };
    let tracks = |size: usize| Tracks::new(keys, frames, size);
    let mut table = Big::new();
    let mut frames_at = 0x0A;
    let mut b = match kind {
        "bck" | "bca" => {
            let mut b = block(if keys { "ANK1" } else { "ANF1" }, 0x24);
            let (mut scales, mut turns, mut moves) = (tracks(4), tracks(2), tracks(4));
            for joint in 0..count {
                for axis in 0..3 {
                    // The root turns a quarter around the upright axis.
                    let turn = if (joint, axis) == (0, 1) {
                        16384.0
                    } else {
                        0.0
                    };
                    let up = if joint > 0 && axis == 1 { 125.0 } else { 0.0 };
                    table.bytes(&scales.add(1.0, 1.0));
                    table.bytes(&turns.add(0.0, turn));
                    table.bytes(&moves.add(up, up));
                }
            }
            b.set16(0x0C, n).set16(0x0E, short(scales.count));
            b.set16(0x10, short(turns.count));
            b.set16(0x12, short(moves.count)).table(0x14, &table);
            b.table(0x18, &scales.values).table(0x1C, &turns.values);
            b.table(0x20, &moves.values);
            b
        }
        "btk" => {
            let mut b = block("TTK1", 0x60);
            let (mut scales, mut turns, mut moves) = (tracks(4), tracks(2), tracks(4));
            for _ in 0..count {
                for axis in 0..3 {
                    // Slides by one whole picture.
                    let to = if axis == 0 { 1.0 } else { 0.0 };
                    table.bytes(&scales.add(1.0, 1.0));
                    table.bytes(&turns.add(0.0, 0.0));
                    table.bytes(&moves.add(0.0, to));
                }
            }
            b.set16(0x0C, n * 3).set16(0x0E, short(scales.count));
            b.set16(0x10, short(turns.count));
            b.set16(0x12, short(moves.count)).table(0x14, &table);
            b.table(0x18, &numbers()).table(0x1C, &names(targets));
            b.table(0x20, Big::new().zeros(count));
            b.table(0x24, Big::new().f32s(&vec![0.5; count * 3]));
            b.table(0x28, &scales.values).table(0x2C, &turns.values);
            b.table(0x30, &moves.values);
            b
        }
        "brk" => {
            let mut b = block("TRK1", 0x58);
            // The registers first, then the constants, each from dark to bright.
            for (at, field, ids, name, pools) in [
                (0x0C, 0x20, 0x28, 0x30, 0x38),
                (0x0E, 0x24, 0x2C, 0x34, 0x48),
            ] {
                let mut channels = [(); 4].map(|()| tracks(2));
                let mut table = Big::new();
                for _ in 0..count {
                    for (i, c) in channels.iter_mut().enumerate() {
                        table.bytes(&c.add(if i == 3 { 255.0 } else { 64.0 }, 255.0));
                    }
                    table.bytes(&[0, 0xFF, 0xFF, 0xFF]);
                }
                b.set16(at, n).table(field, &table);
                b.table(ids, &numbers()).table(name, &names(targets));
                for (i, c) in channels.iter().enumerate() {
                    b.set16(0x10 + (at - 0x0C) * 4 + i * 2, short(c.count));
                    b.table(pools + i * 4, &c.values);
                }
            }
            b
        }
        "bpk" | "bpa" => {
            let mut b = block(if keys { "PAK1" } else { "PAF1" }, 0x34);
            frames_at = 0x0C;
            b.set16(0x0A, 0xFFFF);
            let mut channels = [(); 4].map(|()| tracks(if keys { 2 } else { 1 }));
            for _ in 0..count {
                for (i, c) in channels.iter_mut().enumerate() {
                    table.bytes(&c.add(if i == 3 { 255.0 } else { 64.0 }, 255.0));
                }
            }
            b.set16(0x0E, n).table(0x18, &table);
            b.table(0x1C, &numbers()).table(0x20, &names(targets));
            for (i, c) in channels.iter().enumerate() {
                b.set16(0x10 + i * 2, short(c.count));
                b.table(0x24 + i * 4, &c.values);
            }
            b
        }
        "btp" => {
            let mut b = block("TPT1", 0x20);
            let mut pool = tracks(2);
            for _ in 0..count {
                table
                    .bytes(&pool.add(0.0, 0.0))
                    .bytes(&[0, 0xFF, 0xFF, 0xFF]);
            }
            b.set16(0x0C, n).set16(0x0E, short(pool.count));
            b.table(0x10, &table).table(0x14, &pool.values);
            b.table(0x18, &numbers()).table(0x1C, &names(targets));
            b
        }
        "bva" => {
            let mut b = block("VAF1", 0x18);
            let mut pool = tracks(1);
            for _ in 0..count {
                table.bytes(&pool.add(1.0, 1.0));
            }
            b.set16(0x0C, n).set16(0x0E, short(pool.count));
            b.table(0x10, &table).table(0x14, &pool.values);
            b
        }
        "blk" | "bla" => {
            let mut b = block(if keys { "CLK1" } else { "CLF1" }, 0x18);
            let mut pool = tracks(4);
            for _ in 0..count {
                table.bytes(&pool.add(0.0, 1.0));
            }
            b.set16(0x0C, n).set16(0x0E, short(pool.count));
            b.table(0x10, &table).table(0x14, &pool.values);
            b
        }
        "bxk" | "bxa" => {
            let mut b = block(if keys { "VCK1" } else { "VCF1" }, 0x40);
            let mut channels = [(); 4].map(|()| tracks(if keys { 2 } else { 1 }));
            for _ in 0..count {
                for c in &mut channels {
                    table.bytes(&c.add(64.0, 255.0));
                }
            }
            // Only the first color. Each track has one vertex.
            b.set16(0x0C, n).table(0x18, &table);
            let mut vertices = Big::new();
            (0..n).for_each(|i| {
                vertices.u16s(&[1, 0xFFFF]).u32(i.into());
            });
            b.table(0x20, &vertices).table(0x28, &numbers());
            for (i, c) in channels.iter().enumerate() {
                b.set16(0x10 + i * 2, short(c.count));
                b.table(0x30 + i * 4, &c.values);
            }
            b
        }
        _ => panic!("no animation type {kind}"),
    };
    b.0[8] = if looped { 2 } else { 0 };
    if frames_at != 0x0C {
        b.0[9] = if kind == "bck" || kind == "btk" {
            0
        } else {
            0xFF
        };
    }
    b.set16(frames_at, frames);
    file(&format!("J3D1{kind}1"), vec![b])
}

/// `.bas`: sounds by number and the frame they start at.
pub fn sounds(starts: &[(u32, f32)]) -> Vec<u8> {
    let mut b = Big::new();
    b.u16s(&[short(starts.len()), 0]).u32(0);
    for (sound, frame) in starts {
        // Pitch 1, no flags; full volume, no variation; every time.
        b.u32(*sound).f32s(&[*frame, 1.0]).u32s(&[0, 0]);
        b.bytes(&[127, 0, 0, 0, 0, 0, 0, 0]).u32(0);
    }
    b.0
}
