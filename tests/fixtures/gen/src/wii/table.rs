//! Tables (BCSV), from text.

use super::{hash31, short, Big};

/// `columns` are `name:type`, where the type is one of
///
/// | | |
/// |---|---|
/// | `i` | 32-bit number |
/// | `h` | 16-bit number |
/// | `b` | 8-bit number |
/// | `f` | 32-bit float |
/// | `s` | string at the end of the file |
/// | `t` | text of up to 31 characters in the row |
/// | `iN` | the next N bits of a 32-bit word that such columns share |
///
/// A cell `-` is empty text or 0.
pub fn table(columns: &[String], rows: &[Vec<String>]) -> Result<Vec<u8>, String> {
    struct Column {
        kind: char,
        mask: u32,
        shift: u8,
        offset: usize,
    }
    let mut parsed: Vec<Column> = Vec::new();
    let mut head = Big::new();
    // Biggest first, so that everything lies on a multiple of its size.
    let mut places: Vec<(usize, usize)> = Vec::new();
    let mut names = Vec::new();
    let mut shared = 32;
    for (i, c) in columns.iter().enumerate() {
        let (name, kind) = c.split_once(':').ok_or(format!("{c}: no type"))?;
        names.push(name);
        if !c.is_ascii() || kind.is_empty() {
            return Err(format!(
                "{c}: only ASCII names, which hash the same in every encoding, and a type"
            ));
        }
        let (kind, bits) = kind.split_at(1);
        let kind = kind.chars().next().unwrap_or_default();
        let (mut mask, mut shift) = (u32::MAX, 0);
        let mut new_word = true;
        match kind {
            'i' if !bits.is_empty() => {
                let bits: u8 = bits.parse().map_err(|_| format!("{c}: bad type"))?;
                if shared + bits > 32 {
                    shared = 0;
                } else {
                    new_word = false;
                }
                shift = shared;
                mask = (((1u64 << bits) - 1) << shift) as u32;
                shared += bits;
            }
            'h' => mask = 0xFFFF,
            'b' => mask = 0xFF,
            'i' | 'f' | 's' | 't' => {}
            _ => return Err(format!("{c}: unknown type")),
        }
        let rank = match kind {
            'h' => 1,
            'b' => 2,
            't' => 3,
            _ => 0,
        };
        if new_word {
            places.push((rank, i));
        }
        parsed.push(Column {
            kind,
            mask,
            shift,
            offset: usize::MAX,
        });
    }
    places.sort_unstable();
    let mut size = 0;
    for (rank, i) in places {
        parsed[i].offset = size;
        size += [4, 2, 1, 32][rank];
    }
    size = size.next_multiple_of(4);
    // The shared words' later columns are where the first one is.
    let mut word = 0;
    for c in &mut parsed {
        match c.offset {
            usize::MAX => c.offset = word,
            offset if c.mask != u32::MAX && c.kind == 'i' => word = offset,
            _ => {}
        }
    }

    let rows_at = 16 + columns.len() * 12;
    head.u32s(&[rows.len(), columns.len(), rows_at, size].map(|v| v as u32));
    for (name, c) in names.iter().zip(&parsed) {
        let kind = match c.kind {
            'i' => 0,
            't' => 1,
            'f' => 2,
            'h' => 4,
            'b' => 5,
            _ => 6,
        };
        head.u32s(&[hash31(name), c.mask]).u16(short(c.offset));
        head.bytes(&[c.shift, kind]);
    }

    let mut strings = Big::new();
    let mut known = std::collections::BTreeMap::new();
    let mut body = Big::new();
    for row in rows {
        if row.len() != columns.len() {
            let (a, b) = (row.len(), columns.len());
            return Err(format!("{a} cells for {b} columns: {}", row.join(" ")));
        }
        let start = body.len();
        body.zeros(size);
        for (cell, c) in row.iter().zip(&parsed) {
            let at = start + c.offset;
            let bad = || format!("bad cell {cell}");
            let number = || match cell.as_str() {
                "-" => Ok(0),
                n => n.parse::<i64>().map(|v| v as u32).map_err(|_| bad()),
            };
            let text = if cell == "-" { "" } else { cell };
            match c.kind {
                'i' => {
                    let old = u32::from_be_bytes(body.0[at..at + 4].try_into().unwrap());
                    body.set(at, old | ((number()? << c.shift) & c.mask));
                }
                'h' => {
                    body.set16(at, number()? as u16);
                }
                'b' => body.0[at] = number()? as u8,
                'f' => {
                    let v: f32 = match text {
                        "" => 0.0,
                        t => t.parse().map_err(|_| bad())?,
                    };
                    body.set(at, v.to_bits());
                }
                't' if text.len() < 32 => {
                    body.0[at..at + text.len()].copy_from_slice(text.as_bytes())
                }
                't' => return Err(bad()),
                _ => {
                    let to = *known.entry(text.to_string()).or_insert_with(|| {
                        let to = strings.len() as u32;
                        strings.bytes(&bytes_of(text)).zeros(1);
                        to
                    });
                    body.set(at, to);
                }
            }
        }
    }
    head.bytes(&body.0).bytes(&strings.0);
    // Filled up like the originals, which the converter takes off again.
    while head.len() % 32 != 0 {
        head.bytes(b"@");
    }
    Ok(head.0)
}

/// A cell's text. `sjis:8367` is for names that aren't ASCII: the bytes themselves.
fn bytes_of(text: &str) -> Vec<u8> {
    let Some(digits) = text.strip_prefix("sjis:") else {
        return text.into();
    };
    let pair = |at: usize| u8::from_str_radix(&digits[at..at + 2], 16);
    let bytes: Result<Vec<u8>, _> = (0..digits.len()).step_by(2).map(pair).collect();
    bytes.expect("pairs of hex digits after sjis:")
}
