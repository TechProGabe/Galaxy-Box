//! Recorded races: `.gst`, one packet for each frame.

use super::Big;

/// Runs along x for `frames` frames, a step at a time. The first packet says where it starts and which animation plays.
pub fn race(frames: u32) -> Vec<u8> {
    let mut b = Big::new();
    for i in 0..frames {
        let at = [i as u16 * 16, 0, 0];
        let number = i as u8;
        if i == 0 {
            // Position, rotation about y, an animation by name, its frame and its speed.
            b.bytes(&[number, 4 + 6 + 1 + 4 + 2 + 1]).u16(0x1035);
            b.u16s(&at).bytes(&[0]).bytes(b"Run\0").u16(0).bytes(&[8]);
        } else {
            b.bytes(&[number, 4 + 6]).u16(0x0001).u16s(&at);
        }
    }
    b.0
}
