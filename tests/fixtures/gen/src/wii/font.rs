//! Fonts (BRFNT): every character is a box with a pattern of its own number.

use super::{block, nw4r_file, short, Big};

/// `ranges` are characters from and to. Each has the low 12 bits of its code as 3 by 4 dots.
/// `ways` uses the other two ways to map characters too.
pub fn font(ranges: &[(u16, u16)], ways: bool) -> Vec<u8> {
    const ACROSS: u16 = 8;
    let codes: Vec<u16> = ranges.iter().flat_map(|(a, b)| *a..=*b).collect();
    let count = short(codes.len());
    // Sheets of 128 by 64 in I4. A cell is one bigger than the character in it.
    let (cell_w, cell_h) = (15u16, 15u16);
    let (width, height) = (128u16, 64u16);
    let down = height / (cell_h + 1);
    let sheet = usize::from(width) * usize::from(height) / 2;
    let sheets = count.div_ceil(ACROSS * down);
    let mut texels = vec![0u8; sheet * usize::from(sheets)];
    for (i, code) in codes.iter().enumerate() {
        let i = i as u16;
        let place = i % (ACROSS * down);
        let (left, top) = (place % ACROSS * 16 + 1, place / ACROSS * 16 + 1);
        for bit in 0..12 {
            let (x, y) = (left + bit % 3 * 4 + 1, top + bit / 3 * 3 + 1);
            let bright = if code >> (11 - bit) & 1 == 1 { 15 } else { 4 };
            for (x, y) in (0..6).map(|n| (x + n % 3, y + n / 3)) {
                let (x, y) = (usize::from(x), usize::from(y));
                // Tiles of 8 by 8, 32 bytes each.
                let tile = y / 8 * (usize::from(width) / 8) + x / 8;
                let at =
                    usize::from(i / (ACROSS * down)) * sheet + tile * 32 + y % 8 * 4 + x % 8 / 2;
                texels[at] |= if x % 2 == 0 { bright << 4 } else { bright };
            }
        }
    }

    let mut info = Big::new();
    // Line height, the character for unknown ones, default widths, UTF-16.
    info.bytes(&[1, 16]).u16(0).bytes(&[0, 13, 14, 1]);
    info.zeros(12).bytes(&[16, 14, 13, 0]);
    let mut glyphs = Big::new();
    glyphs.bytes(&[cell_w as u8, cell_h as u8, 13, 14]);
    glyphs.u32(sheet as u32);
    glyphs.u16s(&[sheets, 0, ACROSS, down, width, height]);
    glyphs.u32(0).zeros(16).bytes(&texels);
    let mut widths = Big::new();
    widths.u16s(&[0, count - 1]).u32(0);
    (0..count).for_each(|_| {
        widths.bytes(&[0, 13, 14]);
    });
    let mut maps = Vec::new();
    let mut first = 0;
    for (n, (from, to)) in ranges.iter().enumerate() {
        let mut b = Big::new();
        let glyphs = first..first + to - from + 1;
        first = glyphs.end;
        match if ways { n % 3 } else { 0 } {
            0 => b.u16s(&[*from, *to, 0, 0]).u32(0).u16(glyphs.start),
            1 => {
                b.u16s(&[*from, *to, 1, 0]).u32(0);
                b.u16s(&glyphs.collect::<Vec<_>>())
            }
            _ => {
                b.u16s(&[0, 0xFFFF, 2, 0]).u32(0).u16(to - from + 1);
                b.u16s(
                    &(*from..=*to)
                        .zip(glyphs)
                        .flat_map(|(c, g)| [c, g])
                        .collect::<Vec<_>>(),
                )
            }
        };
        maps.push(block("CMAP", &b));
    }
    let mut blocks = vec![
        block("FINF", &info),
        block("TGLP", &glyphs),
        block("CWDH", &widths),
    ];
    blocks.extend(maps);

    file(&blocks)
}

/// Colored pictures from 0x30 on, as large and as far apart as those of the game's controls: cells of 34 by 35, nine on each
/// sheet of 128 by 128 in RGB5A3. Each is a square with its number in dots, in too many
/// colors to be compressed.
pub fn controls() -> Vec<u8> {
    const COUNT: u16 = 39;
    let mut texels = Vec::new();
    for sheet in 0..COUNT.div_ceil(9) {
        for tile in 0..32u16 * 32 {
            for i in 0..16 {
                let (x, y) = (tile % 32 * 4 + i % 4, tile / 32 * 4 + i / 4);
                let code = 0x30 + sheet * 9 + y / 36 * 3 + x / 35;
                let (cx, cy) = (x % 35, y % 36);
                let inside = x < 105 && y < 108 && (2..32).contains(&cx) && (4..34).contains(&cy);
                let dot = cy / 8 == 2 && cx % 4 < 2 && code >> (7 - (cx / 4).min(7)) & 1 == 1;
                let color: u16 = match (inside, dot) {
                    (false, _) => 0,
                    // A soft rim.
                    (true, false) if cx == 2 || cx == 31 => 0x3F5A,
                    (true, false) => {
                        0x8000 | (16 + x * 5 % 16) << 10 | (y * 3 % 16) << 5 | ((x + y) % 32)
                    }
                    (true, true) => 0xFFFF,
                };
                texels.extend(color.to_be_bytes());
            }
        }
    }
    let mut info = Big::new();
    info.bytes(&[1, 32]).u16(0).bytes(&[0, 32, 30, 1]);
    info.zeros(12).bytes(&[32, 32, 25, 0]);
    let mut glyphs = Big::new();
    glyphs.bytes(&[34, 35, 26, 32]).u32(0x8000);
    glyphs.u16s(&[COUNT.div_ceil(9), 5, 3, 3, 128, 128]);
    glyphs.u32(0).zeros(16).bytes(&texels);
    let mut widths = Big::new();
    widths.u16s(&[0, COUNT - 1]).u32(0);
    (0..COUNT).for_each(|_| {
        widths.bytes(&[0xFF, 32, 30]);
    });
    let mut map = Big::new();
    map.u16s(&[0x30, 0x30 + COUNT - 1, 0, 0]).u32(0).u16(0);
    file(&[
        block("FINF", &info),
        block("TGLP", &glyphs),
        block("CWDH", &widths),
        block("CMAP", &map),
    ])
}

fn file(blocks: &[Vec<u8>]) -> Vec<u8> {
    // The offsets between blocks count from the start of the file and point behind the block headers.
    let mut bodies = Vec::new();
    let mut at = 16;
    for b in blocks {
        bodies.push(at as u32 + 8);
        at += b.len();
    }
    let mut b = Big(nw4r_file("RFNT", 0x104, blocks));
    let info = bodies[0] as usize;
    b.set(info + 8, bodies[1]).set(info + 12, bodies[2]);
    b.set(info + 16, bodies[3]);
    b.set(bodies[1] as usize + 20, bodies[1] + 40);
    for pair in bodies[3..].windows(2) {
        b.set(pair[0] as usize + 8, pair[1]);
    }
    b.0
}
