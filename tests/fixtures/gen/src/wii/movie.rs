//! Movies (THP). The frames have the right sizes but no picture and no sound in them, so they test reading and not
//! decoding.

use super::Big;

pub fn movie(frames: u32, sound: bool) -> Vec<u8> {
    const SAMPLES: u32 = 1600;
    let parts = if sound { 2 } else { 1 };
    let head: u32 = 8 + parts * 4;
    // Video: a JPEG's first and last marker. Sound: the header of a DSP frame and no samples.
    let size = (head + 32 + if sound { 96 } else { 0 }).next_multiple_of(32);
    let mut b = Big::new();
    b.name("THP", 4)
        .u32s(&[0x11000, size, if sound { SAMPLES } else { 0 }]);
    b.f32s(&[29.97])
        .u32s(&[frames, size, size * frames, 0x30, 0, 0, 0]);
    b.u32(parts)
        .bytes(&[0, if sound { 1 } else { 0xFF }])
        .bytes(&[0xFF; 14]);
    b.u32s(&[640, 368, 0]);
    if sound {
        b.u32s(&[1, 48000, SAMPLES * frames, 1]);
    }
    b.align(32);
    let movie = b.len() as u32;
    b.set(0x28, movie).set(0x2C, movie + size * (frames - 1));
    for _ in 0..frames {
        let end = b.len() + size as usize;
        b.u32s(&[size, size, 32]);
        if sound {
            b.u32(80);
        }
        b.bytes(&[0xFF, 0xD8]).zeros(28).bytes(&[0xFF, 0xD9]);
        b.zeros(end - b.len());
    }
    b.0
}
