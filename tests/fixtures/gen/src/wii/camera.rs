//! Camera animations: `.canm`, with a value for every frame or with keys. (`.bcam` files are tables.)

use super::Big;

/// Position, target, twist and field of view: the camera moves closer over `frames`.
pub fn path(keys: bool, frames: u32) -> Vec<u8> {
    let last = (frames - 1) as f32;
    // From, to.
    let curves: [(f32, f32); 8] = [
        (0.0, 0.0),
        (300.0, 300.0),
        (2000.0, 1000.0),
        (0.0, 0.0),
        (100.0, 100.0),
        (0.0, 0.0),
        (0.0, 0.0),
        (45.0, 45.0),
    ];
    let mut b = Big::new();
    b.name(if keys { "ANDOCKAN" } else { "ANDOCANM" }, 8);
    b.u32s(&[1, 0, 1, 4, frames, if keys { 96 } else { 64 }]);
    let mut values = Vec::new();
    for (from, to) in curves {
        let first = values.len() as u32;
        let count = if from.to_bits() == to.to_bits() {
            values.push(from);
            1
        } else if keys {
            values.extend([0.0, from, 0.0, last, to, 0.0]);
            2
        } else {
            values.extend((0..frames).map(|i| from + (to - from) * i as f32 / last));
            frames
        };
        b.u32s(&[count, first]);
        if keys {
            b.u32(0);
        }
    }
    b.u32(values.len() as u32 * 4).f32s(&values);
    b.0
}
