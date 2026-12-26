//! Particle effects (JPC).

use super::texture::Picture;
use super::{block, short, Big};

/// One effect for each entry: how many blocks beyond the needed two it has, 0 to 8, and if it goes on for ever.
/// Every effect uses the first texture.
pub fn effects(extras: &[(usize, bool)], textures: &[(&str, Picture)]) -> Vec<u8> {
    let mut b = Big::new();
    b.name("JPAC2-10", 8);
    b.u16s(&[short(extras.len()), short(textures.len())]).u32(0);
    for (i, (extra, forever)) in extras.iter().enumerate() {
        let extra = &more()[..*extra];
        let has = |kind: &[u8]| extra.iter().filter(|b| b.starts_with(kind)).count() as u8;
        b.u16s(&[short(i), short(3 + extra.len())]);
        b.bytes(&[has(b"FLD1"), has(b"KFA1"), 1, 0]);
        b.bytes(&emitter(*forever)).bytes(&shape());
        extra.iter().for_each(|e| {
            b.bytes(e);
        });
        b.bytes(&block("TDB1", Big::new().u16(0)));
    }
    b.align(32);
    let at = b.len() as u32;
    b.set(12, at);
    for (name, picture) in textures {
        let mut t = Big::new();
        t.u32(0).name(name, 0x14).bytes(&picture.bti());
        b.bytes(&block("TEX1", &t));
    }
    b.0
}

/// Emits about a particle a frame from a point upwards, for a second or for ever. With variations: the order of the random numbers counts.
fn emitter(forever: bool) -> Vec<u8> {
    let mut b = Big::new();
    b.u32(0).u32(0); // flags, unused
    b.f32s(&[1.0, 1.0, 1.0]); // scale
    b.f32s(&[0.0; 3]); // position
    b.f32s(&[0.0, 1.0, 0.0]); // direction
    b.f32s(&[0.0, 0.0, 0.5, 5.0]); // starting speeds: from the middle, from the axis, in any direction, in the emitter's
    b.f32s(&[0.1, 0.5]); // spread, variation of the speed
    b.f32s(&[1.0, 0.5, 0.5]); // rate and its variation, variation of the lifetime
    b.f32s(&[1.0, 0.0, 0.0, 0.0]); // the part of the volume it comes from, air
    b.u16s(&[0, 0, 0, if forever { 0 } else { 60 }, 0, 30, 0, 0]); // turns, frames, the first one, lifetime, size, divisions
    b.bytes(&[0; 4]);
    block("BEM1", &b)
}

/// A square that faces the camera.
fn shape() -> Vec<u8> {
    let mut b = Big::new();
    b.u32(0).u16s(&[0, 0]).f32s(&[25.0, 25.0]);
    b.u16(0).zeros(0x2C - 18);
    block("BSP1", &b)
}

/// One of each block that an effect can do without, some twice.
fn more() -> Vec<Vec<u8>> {
    let field = |kind: u32| {
        let mut b = Big::new();
        b.u32(kind).f32s(&[0.0; 13]).zeros(4);
        block("FLD1", &b)
    };
    let curve = |id: u8, keys: &[f32]| {
        let mut b = Big::new();
        b.bytes(&[id, (keys.len() / 4) as u8, 0, 0]).f32s(keys);
        block("KFA1", &b)
    };
    vec![
        block("ESP1", Big::new().zeros(0x58)),
        block("SSP1", Big::new().zeros(0x40)),
        block("ETX1", Big::new().zeros(0x20)),
        field(0),
        field(2),
        curve(0, &[0.0, 1.0, 0.0, 0.0, 30.0, 0.0, 0.0, 0.0]),
        curve(5, &[0.0, 1.0, 0.0, 0.0]),
    ]
}
