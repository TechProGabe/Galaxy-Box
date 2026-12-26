//! Tables: BCSV, which the game reads with `JMapInfo`.
//!
//! The layout stays as it is and every number is swapped, so the game's own accessor works on the result in place.
//! Rows hold bit fields: several columns can name the same word, each with its own mask and shift. The accessor loads
//! the whole word, then masks, then shifts, so a swapped word needs no change to masks and shifts, but it must be
//! swapped once and not once per column.
//!
//! Many tables have columns that say the same in every row. Those are stored once: a column has its place in the row by itself, so two can
//! have the same place. Nothing may write to a table in memory, then.

use std::collections::HashMap;

use super::{be, ConvertError, Converter, Emit, Input, Output};
use crate::pack::format::Kind;

const HEADER: usize = 16;
const FIELD: usize = 12;

// `JMAP_VALUE_TYPE_*`
const LONG: u8 = 0;
const STRING: u8 = 1;
const FLOAT: u8 = 2;
const LONG_2: u8 = 3;
const SHORT: u8 = 4;
const BYTE: u8 = 5;
const STRING_PTR: u8 = 6;

pub struct Table;

impl Converter for Table {
    fn name(&self) -> &'static str {
        "bcsv"
    }

    /// Tables have no signature, so this goes by the names the game attaches a `JMapInfo` to: `.bcsv`; `.banmt`
    /// (`BckCtrl`); `.tbl` (message IDs and object names); `.pa` (`KCollisionServer`); and what `StageDataHolder` finds
    /// under `jmp` in a stage archive: files without an extension, and the points of each rail, where the rail's number
    /// takes the extension's place (`jmp/path/CommonPathPointInfo.7`). `.bcam` is one too, but belongs to the camera
    /// converter, which can call [`to_little_endian`].
    fn matches(&self, input: &Input) -> bool {
        let (folder, name) = input.path.rsplit_once('/').unwrap_or(("", input.path));
        let in_jmp = || folder.split('/').any(|f| f.eq_ignore_ascii_case("jmp"));
        input.has_extension(&["bcsv", "banmt", "tbl", "pa"])
            || ((!name.contains('.') || is_rail_points(name)) && in_jmp())
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let data = to_little_endian(input.data).map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::TABLE,
            flags: 0,
            data,
        })
    }
}

/// `StageDataHolder::getCommonPathPointInfoFromRailDataIndex` prints the number with `%d`.
fn is_rail_points(name: &str) -> bool {
    name.split_once('.').is_some_and(|(name, number)| {
        name.eq_ignore_ascii_case("CommonPathPointInfo")
            && !number.is_empty()
            && number.bytes().all(|b| b.is_ascii_digit())
    })
}

/// Padding after the last string is dropped; nothing can reach it.
pub fn to_little_endian(data: &[u8]) -> Result<Vec<u8>, String> {
    let head = |i: usize| be::u32(data, i * 4).ok_or("shorter than its header");
    let (rows, columns) = (head(0)? as usize, head(1)? as usize);
    let (rows_at, row_size) = (head(2)? as usize, head(3)? as usize);
    if columns > (data.len() - HEADER) / FIELD {
        return Err(format!("{columns} columns don't fit in the file"));
    }
    if rows_at < HEADER + columns * FIELD || rows_at > data.len() {
        return Err("the rows start in the wrong place".into());
    }
    // A row without bytes would let the row count be anything.
    let fits = rows == 0 || (row_size > 0 && rows <= (data.len() - rows_at) / row_size);
    if !fits {
        return Err(format!(
            "{rows} rows of {row_size} bytes don't fit in the file"
        ));
    }
    let strings_at = rows_at + rows * row_size;

    let mut out = data.to_vec();
    for i in 0..4 {
        out[i * 4..i * 4 + 4].reverse();
    }
    let mut words = Vec::new();
    let mut pointers = Vec::new();
    let mut texts = Vec::new();
    let mut fields = Vec::with_capacity(columns);
    for (i, field) in data[HEADER..].chunks_exact(FIELD).take(columns).enumerate() {
        let offset = u16::from_be_bytes([field[8], field[9]]) as usize;
        let size = match field[11] {
            LONG | LONG_2 | FLOAT => 4,
            SHORT => 2,
            BYTE => 1,
            STRING_PTR => {
                pointers.push(offset);
                4
            }
            STRING => {
                texts.push(offset);
                0
            }
            t => return Err(format!("column {i} has unknown type {t}")),
        };
        if matches!(field[11], LONG | LONG_2 | SHORT | BYTE) && field[10] >= 32 {
            // The two CPUs disagree on what that shift gives.
            return Err(format!("column {i} is shifted by {}", field[10]));
        }
        // Zero-sized for text, which then needs at least one byte.
        if offset + size.max(1) > row_size {
            return Err(format!("column {i} is outside the row"));
        }
        if size > 0 {
            words.push(Word { offset, size });
        }
        fields.push((offset, size));
    }

    // Each word once, a containing word before those inside it.
    words.sort_by_key(|w| (w.offset, usize::MAX - w.size));
    words.dedup();
    let mut outer: Vec<Word> = Vec::new();
    for w in words {
        match outer.last() {
            Some(o) if w.offset < o.end() => {
                if w.end() > o.end() {
                    return Err(format!("columns overlap at byte {} of the row", w.offset));
                }
            }
            _ => outer.push(w),
        }
    }
    let around = |offset: usize| {
        let i = outer.partition_point(|w| w.offset <= offset);
        i.checked_sub(1)
            .map(|i| outer[i])
            .filter(|w| offset < w.end())
    };

    for (i, (offset, size)) in fields.iter().enumerate() {
        let f = &mut out[HEADER + i * FIELD..][..FIELD];
        f[0..4].reverse();
        f[4..8].reverse();
        // A short or byte column inside a bigger word moves to the mirrored place, because swapping the big word
        // reversed all its bytes. For a column that is the whole word this gives the same offset.
        let new = match around(*offset) {
            Some(w) if *size > 0 => w.offset + w.end() - (offset + size),
            _ => *offset,
        };
        f[8..10].copy_from_slice(&(new as u16).to_le_bytes());
    }

    // Text in the row runs to its zero byte. It has to end before anything that gets swapped.
    texts.sort_unstable();
    texts.dedup();
    let mut text_ends = Vec::with_capacity(texts.len());
    for (i, t) in texts.iter().enumerate() {
        if around(*t).is_some() {
            return Err(format!("columns overlap at byte {t} of the row"));
        }
        let next_word = outer.get(outer.partition_point(|w| w.offset <= *t));
        let next_word = next_word.map_or(row_size, |w| w.offset);
        let next_text = texts.get(i + 1).copied().unwrap_or(row_size);
        text_ends.push((*t, next_word.min(next_text)));
    }

    pointers.sort_unstable();
    pointers.dedup();
    let strings = &data[strings_at..];
    let last_zero = strings.iter().rposition(|b| *b == 0);
    let mut last_string = None;
    if row_size > 0 {
        let rows = data[rows_at..strings_at].chunks_exact(row_size);
        for (r, (row, new)) in rows
            .zip(out[rows_at..strings_at].chunks_exact_mut(row_size))
            .enumerate()
        {
            for p in &pointers {
                let to = be::u32(row, *p).unwrap_or(u32::MAX) as usize;
                if last_zero.is_none_or(|z| to > z) {
                    return Err(format!("row {r} has a string outside the file"));
                }
                last_string = last_string.max(Some(to));
            }
            for (from, to) in &text_ends {
                if !row[*from..*to].contains(&0) {
                    return Err(format!("row {r} has text that doesn't end"));
                }
            }
            for w in &outer {
                new[w.offset..w.end()].reverse();
            }
        }
    }
    let used = last_string.map_or(0, |s| {
        let length = strings[s..].iter().position(|b| *b == 0);
        s + length.unwrap_or(0) + 1
    });
    out.truncate(strings_at + used);
    Ok(narrower(&out, &outer, &text_ends).unwrap_or(out))
}

/// The table with equal words once, and without the bytes that belong to no column. `None` if it wouldn't get smaller. `words` don't overlap,
/// `texts` run from the first number to the second.
fn narrower(data: &[u8], words: &[Word], texts: &[(usize, usize)]) -> Option<Vec<u8>> {
    let head = |i: usize| {
        let b = data.get(i * 4..i * 4 + 4)?;
        Some(u32::from_le_bytes(b.try_into().ok()?) as usize)
    };
    let (rows, columns, from, stride) = (head(0)?, head(1)?, head(2)?, head(3)?);
    if rows == 0 || stride == 0 {
        return None;
    }
    let (body, strings) = data[from..].split_at_checked(rows * stride)?;

    // What to copy, big words first: so all lie as they would in C.
    let mut order: Vec<Word> = words.to_vec();
    order.sort_by_key(|w| (std::cmp::Reverse(w.size), w.offset));
    let mut known: HashMap<Vec<&[u8]>, usize> = HashMap::new();
    let mut moved = Vec::new();
    let mut kept = Vec::new();
    let mut size = 0;
    for w in order {
        let content: Vec<&[u8]> = body
            .chunks_exact(stride)
            .map(|r| &r[w.offset..w.end()])
            .collect();
        let to = *known.entry(content).or_insert_with(|| {
            kept.push((w, size));
            size += w.size;
            size - w.size
        });
        moved.push((w, to));
    }
    for (start, end) in texts {
        let w = Word {
            offset: *start,
            size: end - start,
        };
        kept.push((w, size));
        moved.push((w, size));
        size += w.size;
    }
    let size = size.next_multiple_of(4);
    if size >= stride {
        return None;
    }

    let mut out = data[..from].to_vec();
    out[12..16].copy_from_slice(&(size as u32).to_le_bytes());
    for field in out[HEADER..].chunks_exact_mut(FIELD).take(columns) {
        let at = usize::from(u16::from_le_bytes([field[8], field[9]]));
        let (w, to) = moved
            .iter()
            .find(|(w, _)| (w.offset..w.end()).contains(&at))?;
        field[8..10].copy_from_slice(&((to + at - w.offset) as u16).to_le_bytes());
    }
    for r in body.chunks_exact(stride) {
        let row = out.len();
        out.resize(row + size, 0);
        for (w, to) in &kept {
            out[row + to..][..w.size].copy_from_slice(&r[w.offset..w.end()]);
        }
    }
    out.extend(strings);
    Some(out)
}

#[derive(Clone, Copy, PartialEq, Eq)]
struct Word {
    offset: usize,
    size: usize,
}

impl Word {
    fn end(self) -> usize {
        self.offset + self.size
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::super::convert;
    use super::*;

    /// Hash, mask, offset, shift, type.
    type Column = (u32, u32, u16, u8, u8);

    pub fn table(columns: &[Column], row_size: usize, rows: &[Vec<u8>], strings: &[u8]) -> Vec<u8> {
        let mut out = Vec::new();
        let rows_at = HEADER + columns.len() * FIELD;
        for v in [rows.len(), columns.len(), rows_at, row_size] {
            out.extend((v as u32).to_be_bytes());
        }
        for (hash, mask, offset, shift, kind) in columns {
            out.extend(hash.to_be_bytes());
            out.extend(mask.to_be_bytes());
            out.extend(offset.to_be_bytes());
            out.extend([*shift, *kind]);
        }
        for r in rows {
            assert_eq!(r.len(), row_size);
            out.extend(r);
        }
        out.extend(strings);
        out
    }

    /// What each of the game's getters gives for one cell. `None` where it returns false.
    #[derive(Debug, PartialEq)]
    struct Cell {
        unsigned: Option<u32>,
        signed: Option<i32>,
        /// Bits, so that NaNs compare.
        float: Option<u32>,
        text: Option<Vec<u8>>,
    }

    /// `JMapInfo::getValueFast`, all of them, in either byte order.
    struct Reader<'a> {
        data: &'a [u8],
        little: bool,
    }

    impl Reader<'_> {
        fn u16(&self, at: usize) -> u16 {
            let b = [self.data[at], self.data[at + 1]];
            if self.little {
                u16::from_le_bytes(b)
            } else {
                u16::from_be_bytes(b)
            }
        }
        fn u32(&self, at: usize) -> u32 {
            let b = self.data[at..at + 4].try_into().unwrap();
            if self.little {
                u32::from_le_bytes(b)
            } else {
                u32::from_be_bytes(b)
            }
        }
        fn text(&self, at: usize) -> Vec<u8> {
            let s = &self.data[at..];
            s[..s.iter().position(|b| *b == 0).unwrap()].to_vec()
        }
        fn shape(&self) -> (usize, usize, Vec<[u32; 4]>) {
            let columns = self.u32(4) as usize;
            let of = |i: usize| {
                let at = 16 + i * 12;
                let [shift, kind] = [self.data[at + 10], self.data[at + 11]];
                [self.u32(at), self.u32(at + 4), shift.into(), kind.into()]
            };
            (
                self.u32(0) as usize,
                columns,
                (0..columns).map(of).collect(),
            )
        }
        fn cell(&self, row: usize, column: usize) -> Cell {
            let item = 16 + column * 12;
            let mask = self.u32(item + 4);
            let (shift, kind) = (self.data[item + 10], self.data[item + 11]);
            let entries = self.u32(8) as usize;
            let entry = |i: usize| entries + i * self.u32(12) as usize;
            let at = entry(row) + self.u16(item + 8) as usize;
            let raw = match kind {
                0 | 3 => Some(self.u32(at)),
                4 => Some(self.u16(at) as u32),
                5 => Some(self.data[at] as u32),
                _ => None,
            };
            let signed = match (kind, mask) {
                _ if shift != 0 => None,
                (0, 0xFFFF_FFFF) => Some(self.u32(at) as i32),
                (4, 0xFFFF) => Some(self.u16(at) as i16 as i32),
                (5, 0xFF) => Some(self.data[at] as i8 as i32),
                _ => None,
            };
            Cell {
                unsigned: raw.map(|r| (r & mask) >> shift),
                signed,
                float: (kind == 2).then(|| self.u32(at)),
                text: match kind {
                    6 => Some(self.text(entry(self.u32(0) as usize) + self.u32(at) as usize)),
                    1 => Some(self.text(at)),
                    _ => None,
                },
            }
        }
    }

    /// Converts and compares every cell. Returns the converted table.
    fn check(data: &[u8]) -> Vec<u8> {
        let new = to_little_endian(data).unwrap();
        let big = Reader {
            data,
            little: false,
        };
        let little = Reader {
            data: &new,
            little: true,
        };
        assert_eq!(big.shape(), little.shape());
        let (rows, columns, _) = big.shape();
        for r in 0..rows {
            for c in 0..columns {
                assert_eq!(big.cell(r, c), little.cell(r, c), "row {r} column {c}");
            }
        }
        new
    }

    pub struct Random(pub u32);
    impl Random {
        pub fn next(&mut self, below: u32) -> u32 {
            self.0 = self.0.wrapping_mul(1664525).wrapping_add(1013904223);
            (self.0 >> 8) % below
        }
    }

    /// One of everything: bit fields sharing a word, every type, a word on an odd offset, both kinds of string.
    pub fn sample() -> Vec<u8> {
        let columns = [
            (0x1111, 0x0000_00FF, 0, 0, LONG),
            (0x2222, 0x00FF_FF00, 0, 8, LONG),
            (0x3333, 0xFF00_0000, 0, 24, LONG_2),
            (0x4444, 0xFFFF_FFFF, 4, 0, LONG),
            (0x5555, 0xFFFF_FFFF, 8, 0, FLOAT),
            (0x6666, 0xFFFF_FFFF, 12, 0, STRING_PTR),
            (0x7777, 0xFFFF, 16, 0, SHORT),
            (0x8888, 0x0FF0, 18, 4, SHORT),
            (0x9999, 0xFF, 20, 0, BYTE),
            (0xAAAA, 0x3C, 21, 2, BYTE),
            (0xBBBB, 0, 22, 0, STRING),
            (0xCCCC, 0xFFFF_FFFF, 29, 0, LONG),
        ];
        let mut rows = Vec::new();
        for (i, string) in [0u32, 6, 6, 9].into_iter().enumerate() {
            let i = i as u8;
            let mut row = vec![0x12 + i, 0x34, 0x56, 0x78];
            row.extend((-5 - i as i32).to_be_bytes());
            row.extend((1.5f32 * (i as f32 + 1.0)).to_be_bytes());
            row.extend(string.to_be_bytes());
            row.extend([0xFF, 0xFE - i, 0xAB, 0xCD, 0x80 + i, 0xB7]);
            row.extend([b'n', b'a' + i, 0, 0xEE, 0xEE, 0xEE, 0xEE]);
            row.extend([1, 2, 3, i, 0xEE, 0xEE, 0xEE]);
            rows.push(row);
        }
        table(&columns, 36, &rows, b"first\0ab\0last\0@@@@@@@@")
    }

    #[test]
    fn every_type_reads_the_same() {
        let old = sample();
        let new = check(&old);
        // Only the padding went.
        assert_eq!(new.len(), old.len() - 8);
        let little = Reader {
            data: &new,
            little: true,
        };
        // And against values worked out by hand, so that both readers can't be wrong together.
        assert_eq!(little.cell(1, 0).unsigned, Some(0x78));
        assert_eq!(little.cell(1, 1).unsigned, Some(0x3456));
        assert_eq!(little.cell(1, 2).unsigned, Some(0x13));
        assert_eq!(little.cell(1, 3).signed, Some(-6));
        assert_eq!(little.cell(1, 4).float, Some(3.0f32.to_bits()));
        assert_eq!(little.cell(1, 5).text, Some(b"ab".to_vec()));
        assert_eq!(little.cell(1, 6).signed, Some(-3));
        assert_eq!(little.cell(1, 7).unsigned, Some(0xBC));
        assert_eq!(little.cell(1, 8).signed, Some(-127));
        assert_eq!(little.cell(1, 9).unsigned, Some(0xD));
        assert_eq!(little.cell(1, 10).text, Some(b"nb".to_vec()));
        assert_eq!(little.cell(1, 11).unsigned, Some(0x0102_0301));
    }

    #[test]
    fn equal_columns_are_stored_once() {
        let columns = [
            (1, 0xFFFF_FFFF, 0, 0, LONG),
            (2, 0xFFFF, 4, 0, SHORT),
            (3, 0x0F, 8, 0, LONG_2), // as 1
            (4, 0xF0, 8, 4, LONG_2),
            (5, 0xFF, 11, 0, BYTE), // the end of 1
            (6, 0xFFFF_FFFF, 12, 0, LONG),
            (7, 0xFFFF, 16, 0, SHORT), // as 2
        ];
        let row =
            |a: u8, b: u8| [0, 0, a, 9, 1, b, 7, 7, 0, 0, a, 9, 5, 5, b, 5, 1, b, 7, 7].to_vec();
        let new = check(&table(&columns, 20, &[row(1, 2), row(3, 4)], b""));
        let word = |at: usize| u32::from_le_bytes(new[at..at + 4].try_into().unwrap());
        // Two words and a short, and two bytes to the next multiple of 4
        assert_eq!((word(12), new.len()), (12, 16 + 7 * 12 + 2 * 12));
        let places: Vec<_> = (0..7).map(|i| new[16 + i * 12 + 8]).collect();
        assert_eq!(places, [0, 8, 0, 0, 0, 4, 8]);
        // One row says nothing about columns, but takes no more than it has to either
        assert!(check(&table(&columns, 20, &[row(1, 2)], b"")).len() < 16 + 7 * 12 + 20);
    }

    #[test]
    fn small_columns_inside_a_bigger_word_move() {
        let columns = [
            (1, 0xFFFF_FFFF, 0, 0, LONG),
            (2, 0xFFFF, 0, 0, SHORT),
            (3, 0xFFFF, 2, 0, SHORT),
            (4, 0xFF, 1, 0, BYTE),
            (5, 0xFF, 5, 0, BYTE),
            (6, 0xFFFF, 4, 0, SHORT),
        ];
        let new = check(&table(&columns, 6, &[vec![1, 2, 3, 4, 5, 6]], b""));
        let little = Reader {
            data: &new,
            little: true,
        };
        let cells: Vec<_> = (0..6)
            .map(|c| little.cell(0, c).unsigned.unwrap())
            .collect();
        assert_eq!(cells, [0x0102_0304, 0x0102, 0x0304, 2, 6, 0x0506]);
    }

    #[test]
    fn random_tables_read_the_same() {
        let mut random = Random(5);
        for _ in 0..500 {
            let (mut columns, mut at) = (Vec::new(), 0u16);
            for _ in 0..1 + random.next(6) {
                let kind = random.next(7) as u8;
                let (size, full) = match kind {
                    SHORT => (2, 0xFFFF),
                    BYTE => (1, 0xFF),
                    STRING => (8, 0),
                    _ => (4, u32::MAX),
                };
                // Bit fields: the word is cut at random places, all naming the same offset.
                let bits = size as u32 * 8;
                let split = if matches!(kind, LONG | LONG_2 | SHORT | BYTE) {
                    random.next(bits)
                } else {
                    0
                };
                let hash = random.next(u32::MAX);
                if split > 0 {
                    let low = (1u32 << split) - 1;
                    columns.push((hash, low, at, 0, kind));
                    columns.push((hash ^ 1, full & !low, at, split as u8, kind));
                } else {
                    columns.push((hash, full, at, 0, kind));
                }
                at += size + random.next(3) as u16;
            }
            let strings = b"\0one\0two\0three\0";
            let rows: Vec<Vec<u8>> = (0..random.next(5))
                .map(|_| {
                    let mut row: Vec<u8> = (0..at).map(|_| random.next(256) as u8).collect();
                    for c in &columns {
                        let o = c.2 as usize;
                        if c.4 == STRING_PTR {
                            let s = random.next(strings.len() as u32);
                            row[o..o + 4].copy_from_slice(&s.to_be_bytes());
                        } else if c.4 == STRING {
                            row[o + random.next(8) as usize] = 0;
                        }
                    }
                    row
                })
                .collect();
            check(&table(&columns, at as usize, &rows, strings));
        }
    }

    #[test]
    fn empty_tables() {
        assert_eq!(check(&table(&[], 0, &[], b"")).len(), 16);
        check(&table(&[(1, 0xFF, 0, 0, BYTE)], 1, &[], b"@@@@"));
    }

    #[test]
    fn mistakes_are_named() {
        let one = |kind, row_size: usize, strings: &[u8]| {
            let columns = [(1, u32::MAX, 0, 0, kind)];
            to_little_endian(&table(&columns, row_size, &[vec![9; row_size]], strings))
        };
        let has = |r: Result<Vec<u8>, String>, what: &str| {
            let e = r.unwrap_err();
            assert!(e.contains(what), "{e}");
        };
        has(one(7, 4, b""), "unknown type 7");
        has(one(LONG, 3, b""), "outside the row");
        has(one(STRING_PTR, 4, b"a\0"), "string outside");
        has(one(STRING, 4, b"\0"), "text that doesn't end");
        let two = |a: Column, b: Column| to_little_endian(&table(&[a, b], 8, &[vec![0; 8]], b""));
        has(
            two((1, 0, 0, 0, LONG), (2, 0, 2, 0, LONG)),
            "overlap at byte 2",
        );
        has(
            two((1, 0, 0, 0, LONG), (2, 0, 2, 0, STRING)),
            "overlap at byte 2",
        );
        let mut huge = table(&[], 0, &[], b"");
        huge[..4].fill(0xFF);
        has(to_little_endian(&huge), "rows of 0 bytes");
    }

    #[test]
    fn damage_never_panics() {
        let old = sample();
        for at in 0..old.len() {
            let _ = to_little_endian(&old[..at]);
            for value in [0, 1, 4, 0x7F, 0x80, 0xFF] {
                let mut bad = old.clone();
                bad[at] = value;
                // Whatever is accepted must still read the same, with no read outside the file.
                if to_little_endian(&bad).is_ok() {
                    check(&bad);
                }
            }
        }
    }

    #[test]
    fn tables_are_known_by_name() {
        let old = sample();
        let kinds = |path: &str| {
            let mut out = Vec::new();
            let r = convert(&Input::new(path, &old), &mut |o| {
                out.push(o.kind);
                Ok(())
            });
            r.map(|()| out)
        };
        for path in [
            "a.arc/X.BCSV",
            "a/messageid.tbl",
            "o/a.arc/a.banmt",
            "o/a.arc/a.pa",
            "s/a.arc/jmp/placement/common/objinfo",
            "s/a.arc/jmp/path/commonpathpointinfo.0",
            "s/a.arc/jmp/path/CommonPathPointInfo.81",
        ] {
            assert_eq!(kinds(path), Ok(vec![Kind::TABLE]), "{path}");
        }
        for path in [
            "a.arc/objinfo",
            "jmp",
            "a/jmp/x.unk",
            "a/jmp/x.7",
            "a/jmp/commonpathpointinfo.",
            "a/commonpathpointinfo.7",
            "a/bcsv",
        ] {
            assert!(matches!(kinds(path), Err(ConvertError::UnknownType { .. })));
        }
    }
}
