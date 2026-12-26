//! The converters notice when a file is damaged, but not when a picture in it is scrambled. This looks at the texels.

use gxfixture::wii::font::font;
use gxfixture::wii::texture::{Picture, FORMATS};
use gxprep_core::conv::tex::file::Bti;
use gxprep_core::conv::tex::gx::{decode_level, decode_palette, GxFormat};

#[test]
fn every_format_shows_the_same_squares() {
    for (name, _) in FORMATS {
        // Three levels, the smallest smaller than a tile.
        let bti = Picture::new("test", name, 32, 16).with_levels(3).bti();
        let source = Bti::parse(&bti, 0).unwrap().source;
        let palette = source
            .palette
            .map_or(Vec::new(), |(format, data)| decode_palette(format, data));
        let mut at = 0;
        for level in 0..3 {
            let (w, h) = (32 >> level, 16 >> level);
            let size = source.format.level_size(w, h);
            let texels = &source.data[at..at + size];
            at += size;
            let texels = decode_level(source.format, texels, &palette, w, h)
                .unwrap()
                .0;
            let side = w / 8;
            let bright = |i: u32| texels[i as usize][0] > 100;
            for i in 0..w * h {
                let odd = (i % w / side + i / w / side) % 2 == 1;
                assert_eq!(bright(i), !odd, "{name}, level {level}, texel {i}");
            }
        }
    }
}

#[test]
fn letters_show_their_code() {
    let file = font(&[(0x20, 0x7E)], false);
    let at = file.windows(4).position(|w| w == b"TGLP").unwrap() + 8;
    let word = |at: usize| u32::from_be_bytes(file[at..at + 4].try_into().unwrap()) as usize;
    let sheet = &file[word(at + 20)..][..word(at + 4)];
    let texels = decode_level(GxFormat::I4, sheet, &[], 128, 64).unwrap().0;
    // `A` is the 34th letter from the space: the second in the second sheet's first row.
    let second = &file[word(at + 20) + word(at + 4)..][..word(at + 4)];
    let more = decode_level(GxFormat::I4, second, &[], 128, 64).unwrap().0;
    let dots = |texels: &[[u8; 4]], column: usize| -> u16 {
        let dot = |bit: usize| texels[(3 + bit / 3 * 3) * 128 + column * 16 + 3 + bit % 3 * 4][0];
        (0..12).fold(0, |v, bit| v << 1 | u16::from(dot(bit) > 128))
    };
    assert_eq!(dots(&texels, 0), 0x20);
    assert_eq!(dots(&texels, 7), 0x27);
    assert_eq!(dots(&more, 1), u16::from(b'A'));
}
