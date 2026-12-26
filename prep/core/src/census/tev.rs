//! The TEV setup of each material, out of a converted model's `MAT3` (`MAT2`) block, as `gxb::tev::State`
//! (`src/gx/tev/tev.h`). Follows `J3DMaterialFactory`. Only setups are taken: no colors, constants or names.

use std::collections::BTreeMap;
use std::fmt::Write;

use super::{block, le16, le32};

/// A place in the block, in `MAT3` and in `MAT2`.
type At = [usize; 2];

/// Offsets of the table offsets in the block header.
const STAGE_COUNTS: At = [0x58, 0x4C];
const STAGES: At = [0x5C, 0x50];
const ORDERS: At = [0x4C, 0x40];
const COLORS: At = [0x50, 0x44];
const SWAP_MODES: At = [0x60, 0x54];
const SWAP_TABLES: At = [0x64, 0x58];
const FOGS: At = [0x68, 0x5C];
const ALPHA_TESTS: At = [0x6C, 0x60];
const BLENDS: At = [0x70, 0x64];
const DEPTHS: At = [0x74, 0x68];

/// Offsets of the indices in a material's init data.
const INIT_SIZE: At = [0x14C, 0x138];
const STAGE_COUNT: At = [0x04, 0x04];
const DEPTH: At = [0x06, 0x06];
const TEXTURE: At = [0x84, 0x70];
const KCOLOR_SEL: At = [0x9C, 0x88];
const KALPHA_SEL: At = [0xAC, 0x98];
const ORDER: At = [0xBC, 0xA8];
const COLOR: At = [0xDC, 0xC8];
const STAGE: At = [0xE4, 0xD0];
const SWAP_MODE: At = [0x104, 0xF0];
const SWAP_TABLE: At = [0x124, 0x110];
const FOG: At = [0x144, 0x130];
const ALPHA_TEST: At = [0x146, 0x132];
const BLEND: At = [0x148, 0x134];

/// `J3DIndInitData`, and where its sixteen TEV stages of 12 bytes start.
const INDIRECT_SIZE: usize = 0x138;
const INDIRECT_STAGES: usize = 0x78;

const NO_TEXTURE: u8 = 0xFF;
const IDENTITY_SWAP: u8 = 0xE4;

#[derive(Default)]
pub(super) struct Materials {
    pub count: u64,
    pub unreadable: u64,
    pub fog: u64,
    pub alpha_test: u64,
    pub stages: BTreeMap<u32, u64>,
    pub textures: BTreeMap<u32, u64>,
    pub indirect: BTreeMap<u32, u64>,
    pub blend: BTreeMap<u32, u64>,
    /// With a map that one stage draws and another, or the same, is bent by.
    pub drawn_and_bent_by: u64,
    states: BTreeMap<Vec<u8>, u64>,
}

/// One material's place in the block.
struct Material<'a> {
    block: &'a [u8],
    old: usize,
    init: usize,
}

impl<'a> Material<'a> {
    fn byte(&self, at: At, i: usize) -> Option<u8> {
        self.block.get(self.init + at[self.old] + i).copied()
    }

    /// Record `n` of a table, `size` bytes each.
    fn record(&self, table: At, n: usize, size: usize) -> Option<&'a [u8]> {
        let from = le32(self.block, table[self.old])? as usize;
        if from == 0 {
            return None;
        }
        let at = from.checked_add(n * size)?;
        self.block.get(at..at.checked_add(size)?)
    }

    /// The record that index `i` of a column leads to. `None`: no index, or one that leads outside.
    fn wide(&self, column: At, i: usize, table: At, size: usize) -> Option<&'a [u8]> {
        let n = le16(self.block, self.init + column[self.old] + i * 2)?;
        (n != 0xFFFF)
            .then(|| self.record(table, n.into(), size))
            .flatten()
    }

    fn narrow(&self, column: At, table: At, size: usize) -> Option<&'a [u8]> {
        let n = self.byte(column, 0)?;
        (n != 0xFF)
            .then(|| self.record(table, n.into(), size))
            .flatten()
    }
}

/// Which values a TEV register holds, as `State::reg` wants it: all 0..255, all -255..0, or anything.
fn class(values: &[i16]) -> u8 {
    if values.iter().all(|v| (0..=255).contains(v)) {
        0
    } else if values.iter().all(|v| (-255..=0).contains(v)) {
        1
    } else {
        2
    }
}

impl Materials {
    pub fn add(&mut self, model: &[u8]) {
        let (block, old) = match (block(model, b"MAT3"), block(model, b"MAT2")) {
            (Some(b), _) => (b, 0),
            (None, Some(b)) => (b, 1),
            (None, None) => return,
        };
        for m in 0..usize::from(le16(block, 0x08).unwrap_or(0)) {
            self.count += 1;
            if self.material(block, old, m).is_none() {
                self.unreadable += 1;
            }
        }
    }

    fn material(&mut self, block: &[u8], old: usize, m: usize) -> Option<()> {
        let entry = usize::from(le16(block, le32(block, 0x10)? as usize + m * 2)?);
        let init = le32(block, 0x0C)? as usize + entry * INIT_SIZE[old];
        let mat = Material { block, old, init };
        let stages = mat.narrow(STAGE_COUNT, STAGE_COUNTS, 1)?[0];
        if !(1..=16).contains(&stages) {
            return None;
        }

        // Indirect data is by material, and only there if its offset is more than 4 past the name table's.
        let names = le32(block, 0x14)?;
        let offset = if old == 0 { le32(block, 0x18)? } else { 0 };
        let indirect = (offset != 0 && offset.wrapping_sub(names) > 4)
            .then(|| {
                let at = offset as usize + m * INDIRECT_SIZE;
                block.get(at..at + INDIRECT_SIZE)
            })
            .flatten()
            .filter(|r| r[0] == 1 && r[1] != 0);

        let depth = mat.narrow(DEPTH, DEPTHS, 4).unwrap_or(&[1, 3, 1, 0]);
        let fog = mat.wide(FOG, 0, FOGS, 1).is_some_and(|r| r[0] != 0);
        // Always passes.
        let test = mat
            .wide(ALPHA_TEST, 0, ALPHA_TESTS, 8)
            .unwrap_or(&[7, 0, 0, 7, 0, 0, 0, 0]);
        let blend = mat.wide(BLEND, 0, BLENDS, 4).unwrap_or(&[0, 1, 0, 5]);
        // Fog, depth test, depth write, color write.
        let flags =
            u8::from(fog) | u8::from(depth[0] != 0) << 1 | u8::from(depth[2] != 0) << 2 | 1 << 3;
        let mut reg = [0u8; 4];
        // `J3DTevBlock` loads the material's colors into REG0 to REG2. Nothing sets PREV.
        for i in 0..3 {
            if let Some(c) = mat.wide(COLOR, i, COLORS, 8) {
                let v: [i16; 4] =
                    std::array::from_fn(|k| i16::from_le_bytes([c[k * 2], c[k * 2 + 1]]));
                reg[i + 1] = class(&v[..3]) | class(&v[3..]) << 2;
            }
        }
        let mut state = vec![
            stages,
            flags,
            test[0] & 7 | (test[3] & 7) << 4,
            test[2],
            test[1],
            test[4],
            blend[0],
            // Only blending has factors, and only logic an operator.
            if blend[0] == 1 {
                blend[1] & 15 | (blend[2] & 15) << 4
            } else {
                0
            },
            depth[1],
            if blend[0] == 2 { blend[3] } else { 0 },
        ];
        state.extend(reg);
        state.extend([0, 0]);

        let swap = |n: u8| {
            let t = mat.wide(SWAP_TABLE, usize::from(n & 3), SWAP_TABLES, 4);
            t.map_or(IDENTITY_SWAP, |t| {
                t[0] & 3 | (t[1] & 3) << 2 | (t[2] & 3) << 4 | (t[3] & 3) << 6
            })
        };
        let (mut drawn, mut bent_by) = (0u8, 0u8);
        for i in 0..usize::from(stages) {
            let s = mat.wide(STAGE, i, STAGES, 20)?;
            let order = mat.wide(ORDER, i, ORDERS, 4).unwrap_or(&[0xFF; 4]);
            let mode = mat.wide(SWAP_MODE, i, SWAP_MODES, 4).unwrap_or(&[0; 4]);
            let output = |bias: u8, scale: u8, clamp: u8, to: u8| {
                bias & 3 | (scale & 3) << 2 | (clamp & 1) << 4 | (to & 3) << 5
            };
            let texture = match order[1] {
                map @ 0..=7 => map | (order[0] & 7) << 4,
                _ => NO_TEXTURE,
            };
            // As `GXSetTevOrder` reads a channel name.
            let channel = match order[2] {
                0 | 2 | 4 => 4,
                1 | 3 | 5 => 5,
                other => other,
            };
            let bent = indirect.is_some_and(|r| {
                let t = &r[INDIRECT_STAGES + i * 12..][..12];
                // Matrix, wraps, bump alpha.
                t[3] != 0 || t[4] != 0 || t[5] != 0 || t[8] != 0
            });
            // The texture's color and alpha among the inputs, as `read_tev` in `src/sdk/gx/draw.cpp` looks for them.
            let reads = s[1..5].iter().any(|v| matches!(v & 15, 8 | 9))
                || s[10..14].iter().any(|v| v & 7 == 4);
            if order[1] < 8 && reads {
                drawn |= 1 << order[1];
                if let (true, Some(r)) = (bent, indirect) {
                    let t = r[INDIRECT_STAGES + i * 12];
                    bent_by |= 1 << (r[4 + usize::from(t & 3) * 4 + 1] & 7);
                }
            }
            state.extend([
                s[1] & 15 | (s[2] & 15) << 4,
                s[3] & 15 | (s[4] & 15) << 4,
                s[10] & 7 | (s[11] & 7) << 4,
                s[12] & 7 | (s[13] & 7) << 4,
                s[5] & 15 | (s[14] & 15) << 4,
                output(s[6], s[7], s[8], s[9]),
                output(s[15], s[16], s[17], s[18]),
                mat.byte(KCOLOR_SEL, i).filter(|v| *v != 0xFF).unwrap_or(0),
                mat.byte(KALPHA_SEL, i).filter(|v| *v != 0xFF).unwrap_or(0),
                texture,
                channel,
                swap(mode[1]),
                swap(mode[0]),
                u8::from(bent),
                0,
                0,
            ]);
        }

        let textures = (0..8)
            .filter(|i| le16(block, init + TEXTURE[old] + i * 2).is_some_and(|n| n != 0xFFFF))
            .count();
        *self.stages.entry(stages.into()).or_default() += 1;
        *self.textures.entry(textures as u32).or_default() += 1;
        let bends = indirect.map_or(0, |r| r[1]);
        *self.indirect.entry(bends.into()).or_default() += 1;
        *self.blend.entry(blend[0].into()).or_default() += 1;
        self.drawn_and_bent_by += u64::from(drawn & bent_by != 0);
        self.fog += u64::from(fog);
        self.alpha_test += u64::from(test[0] != 7 || test[3] != 7);
        *self.states.entry(state).or_default() += 1;
        Some(())
    }

    pub fn distinct(&self) -> usize {
        self.states.len()
    }

    pub fn states(&self) -> String {
        let mut out =
            String::from("# TEV states for tests/tev/run.py --states: state, times seen, name\n");
        for (state, seen) in &self.states {
            for b in state {
                let _ = write!(out, "{b:02x}");
            }
            let _ = writeln!(out, " {seen} material");
        }
        out
    }
}
