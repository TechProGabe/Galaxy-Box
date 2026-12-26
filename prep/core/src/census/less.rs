//! What files would take if they were stored without repeating themselves, and without losing a bit (M11). Counts only: the converters
//! don't write anything like it. Three kinds: the normals of a collision file, the keys of a joint animation, the columns of a table.
//!
//! Each count has two ways, where the second does more than the first. A size here is the whole file's.

use std::collections::{HashMap, HashSet};

use super::{block, le16, le32};

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub(super) struct Less {
    pub now: usize,
    pub first: usize,
    pub second: usize,
}

fn f32_at(data: &[u8], at: usize) -> Option<f32> {
    le32(data, at).map(f32::from_bits)
}

/// Steps from one number to the next that lie between two.
fn steps(a: f32, b: f32) -> u32 {
    let order = |x: f32| {
        let bits = x.to_bits() as i32;
        i64::from(if bits < 0 {
            i32::MIN.wrapping_sub(bits)
        } else {
            bits
        })
    };
    u32::try_from((order(a) - order(b)).unsigned_abs()).unwrap_or(u32::MAX)
}

/// How normals come out.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub(super) struct Normals {
    pub all: usize,
    /// The largest part follows from the two others and up to 15 steps.
    pub two_parts: usize,
    /// Edges of triangles that all have one face, which follow from its normal, one part and two corrections: of up to 7 steps, up to
    /// 127 and up to 32767.
    pub edges: [usize; 3],
    /// Edges between triangles with different faces, or that are a face as well.
    pub of_several: usize,
}

impl Normals {
    pub fn add(&mut self, other: Normals) {
        self.all += other.all;
        self.two_parts += other.two_parts;
        self.of_several += other.of_several;
        for (a, b) in self.edges.iter_mut().zip(other.edges) {
            *a += b;
        }
    }
}

/// Two parts, and a byte with the third's axis, sign and correction: 9 bytes instead of 12.
fn from_two_parts(n: [f32; 3]) -> bool {
    let axis = (0..3).max_by(|a, b| n[*a].abs().total_cmp(&n[*b].abs()));
    let axis = axis.unwrap_or(0);
    let (a, b) = (f64::from(n[(axis + 1) % 3]), f64::from(n[(axis + 2) % 3]));
    let third = (1.0 - a * a - b * b).max(0.0).sqrt() as f32;
    n.iter().all(|x| x.is_finite()) && steps(third.copysign(n[axis]), n[axis]) <= 15
}

/// The most steps that an edge's normal needs when it is made of its face's normal and one of its own parts.
fn from_the_face(face: [f32; 3], edge: [f32; 3]) -> u32 {
    let (n, e) = (face.map(f64::from), edge);
    let mut best = u32::MAX;
    for i in 0..3 {
        let (j, l) = ((i + 1) % 3, (i + 2) % 3);
        let known = f64::from(e[i]);
        let across = n[j] * n[j] + n[l] * n[l];
        if across == 0.0 || !across.is_finite() || !known.is_finite() {
            continue;
        }
        let d = -n[i] * known;
        let h = (1.0 - known * known - d * d / across).max(0.0).sqrt() / across.sqrt();
        for h in [h, -h] {
            let x = (d * n[j] / across - h * n[l]) as f32;
            let y = (d * n[l] / across + h * n[j]) as f32;
            best = best.min(steps(x, e[j]).max(steps(y, e[l])));
        }
    }
    best
}

/// A converted KCL file (`conv/kcl.rs`). First: two parts of each normal. Second: edges from their faces where that is less.
pub(super) fn normals(data: &[u8]) -> Option<(Less, Normals)> {
    let at = |i: usize| Some(le32(data, i * 4)? as usize & !1);
    let (from, triangles, tree) = (at(1)?, at(2)?.checked_add(16)?, at(3)?);
    let all: Vec<[f32; 3]> = data
        .get(from..triangles)?
        .chunks_exact(12)
        .map(|v| [0, 4, 8].map(|i| f32_at(v, i).unwrap_or(0.0)))
        .collect();
    // The one face of each edge; none if there are several.
    let mut face_of: HashMap<usize, Option<usize>> = HashMap::new();
    let mut faces = HashSet::new();
    for t in data.get(triangles..tree)?.chunks_exact(16) {
        let index = |i: usize| le16(t, 4 + i * 2).map(usize::from);
        let face = index(1)?;
        faces.insert(face);
        for i in 2..5 {
            let known = face_of.entry(index(i)?).or_insert(Some(face));
            if *known != Some(face) {
                *known = None;
            }
        }
    }
    let mut found = Normals {
        all: all.len(),
        ..Normals::default()
    };
    let (mut first, mut second) = (0, 0);
    for (i, n) in all.iter().enumerate() {
        let two = from_two_parts(*n);
        found.two_parts += usize::from(two);
        let bytes = if two { 9 } else { 12 };
        first += bytes;
        let face = match face_of.get(&i) {
            Some(Some(f)) if !faces.contains(&i) => all.get(*f),
            Some(_) => {
                found.of_several += 1;
                None
            }
            None => None,
        };
        // The part, a byte for which one it is and the side, and the corrections
        let edge = face.map(|f| match from_the_face(*f, *n) {
            0..=7 => (0, 6),
            8..=127 => (1, 7),
            128..=32767 => (2, 9),
            _ => (3, 12),
        });
        if let Some((kind, _)) = edge {
            if let Some(count) = found.edges.get_mut(kind) {
                *count += 1;
            }
        }
        second += edge.map_or(bytes, |(_, b)| b.min(bytes));
    }
    let rest = data.len().checked_sub(all.len() * 12)?;
    let less = Less {
        now: data.len(),
        first: rest + first,
        second: rest + second,
    };
    Some((less, found))
}

/// A converted BCK file with keys. First: the times of a track in one or two bytes each. Second: also no tangents for a track where all are
/// zero, and equal tracks once.
pub(super) fn keys(data: &[u8]) -> Option<Less> {
    let b = block(data, b"ANK1")?;
    let tracks = usize::from(le16(b, 0x0C)?) * 3;
    let table = le32(b, 0x14)? as usize;
    let mut seen = HashSet::new();
    let mut contents = HashSet::new();
    let (mut now, mut first, mut second) = (0, 0, 0);
    for i in 0..tracks * 3 {
        let kind = i % 3; // scale, rotation, translation
        let row = table + i * 6;
        let count = usize::from(le16(b, row)?);
        let start = usize::from(le16(b, row + 2)?);
        let both = le16(b, row + 4)? != 0;
        if count == 0 || !seen.insert((kind, start, count, both)) {
            continue;
        }
        let width = if kind == 1 { 2 } else { 4 };
        let each = match (count, both) {
            (1, _) => 1,
            (_, false) => 3,
            (_, true) => 4,
        };
        let pool = le32(b, 0x18 + kind * 4)? as usize;
        let bytes = b.get(pool + start * width..pool + (start + count * each) * width)?;
        now += bytes.len();
        let is_new = contents.insert((width, each, bytes));
        if count == 1 {
            first += width;
            second += if is_new { width } else { 0 };
            continue;
        }
        let value = |n: usize| match width {
            2 => le16(bytes, n * 2).map(|v| f32::from(v as i16)),
            _ => f32_at(bytes, n * 4),
        };
        let mut most = 0f32;
        let (mut whole, mut flat) = (true, true);
        for k in 0..count {
            let time = value(k * each)?;
            whole &= time >= 0.0 && time.fract() == 0.0;
            most = most.max(time);
            for t in 2..each {
                flat &= value(k * each + t)? == 0.0;
            }
        }
        let time = match most {
            _ if !whole => width,
            m if m <= 255.0 => 1,
            m if m <= 65535.0 => 2,
            _ => width,
        };
        first += count * (time.min(width) + (each - 1) * width);
        let parts = if flat { 1 } else { each - 1 };
        second += if is_new {
            count * (time.min(width) + parts * width)
        } else {
            0
        };
    }
    // Tracks may lie over each other in a pool. Then this isn't the way to count
    let rest = data.len().checked_sub(now)?;
    Some(Less {
        now: data.len(),
        first: rest + first,
        second: rest + second,
    })
}

/// A converted BCSV file. First: columns with the same contents once; the fields keep their names, and only their places change. Second:
/// also whole numbers without a sign in two bytes or one, as the types that the game knows already.
pub(super) fn columns(data: &[u8]) -> Option<Less> {
    let head = |i: usize| le32(data, i * 4).map(|v| v as usize);
    let (rows, fields, from, stride) = (head(0)?, head(1)?, head(2)?, head(3)?);
    let body = data.get(from..from.checked_add(rows.checked_mul(stride)?)?)?;
    if rows == 0 || stride == 0 {
        return None;
    }
    // Fields that share a word are one column
    let mut cells: HashMap<(usize, usize), bool> = HashMap::new();
    for i in 0..fields {
        let field = 16 + i * 12;
        let place = usize::from(le16(data, field + 8)?);
        let kind = *data.get(field + 11)?;
        let width = match kind {
            1 => 32,
            4 => 2,
            5 => 1,
            _ => 4,
        };
        if place + width > stride {
            return None;
        }
        let number = matches!(kind, 0 | 3) && le32(data, field + 4)? == u32::MAX;
        let known = cells.entry((place, width)).or_insert(number);
        *known &= number;
    }
    let mut seen = HashSet::new();
    let (mut first, mut second) = (0, 0);
    for ((place, width), number) in &cells {
        let column: Vec<&[u8]> = body
            .chunks_exact(stride)
            .map(|r| &r[*place..place + width])
            .collect();
        let most = column
            .iter()
            .filter_map(|v| le32(v, 0))
            .max()
            .unwrap_or(u32::MAX);
        if !seen.insert(column) {
            continue;
        }
        first += width;
        second += match most {
            0..=0x7F if *number => 1,
            0..=0x7FFF if *number => 2,
            _ => *width,
        };
    }
    let size = |row: usize| data.len() - body.len() + rows * row.next_multiple_of(4).min(stride);
    Some(Less {
        now: data.len(),
        first: size(first),
        second: size(second),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn put(data: &mut [u8], at: usize, v: u32) {
        data[at..at + 4].copy_from_slice(&v.to_le_bytes());
    }

    #[test]
    fn neighbours() {
        assert_eq!(steps(1.0, 1.0), 0);
        assert_eq!(steps(1.0, f32::from_bits(1f32.to_bits() + 3)), 3);
        assert_eq!(steps(0.0, -0.0), 0);
        assert_eq!(steps(f32::from_bits(1), -f32::from_bits(1)), 2);
    }

    #[test]
    fn normals_of_a_triangle() {
        let unit = |v: [f64; 3]| {
            let length = (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]).sqrt();
            v.map(|x| (x / length) as f32)
        };
        let face = [0.3, 0.8, -0.5];
        let along = [0.7, -0.2, 0.1];
        let cross = |a: [f64; 3], b: [f64; 3]| {
            [0, 1, 2].map(|i| a[(i + 1) % 3] * b[(i + 2) % 3] - a[(i + 2) % 3] * b[(i + 1) % 3])
        };
        let edge = cross(face, along);
        // The last one is no normal: nothing follows from its parts
        let normals = [
            unit(face),
            unit(edge),
            unit(cross(face, edge)),
            [0.5, 0.5, 0.5],
        ];
        let mut data = vec![0; 56];
        for (i, at) in [56u32 | 1, 56, 56 + 48 - 16, 56 + 48 + 16]
            .iter()
            .enumerate()
        {
            put(&mut data, i * 4, *at);
        }
        data.extend(normals.iter().flatten().flat_map(|v| v.to_le_bytes()));
        data.extend(1f32.to_le_bytes());
        data.extend([0u16, 0, 1, 2, 3, 0].iter().flat_map(|v| v.to_le_bytes()));
        data.extend([0; 8]);
        let (less, found) = normals_of(&data);
        assert_eq!((found.all, found.two_parts, found.of_several), (4, 3, 0));
        assert_eq!(found.edges[0] + found.edges[1], 2);
        assert_eq!(less.now - less.first, 9);
        assert!(less.second < less.first);
        assert_eq!(super::normals(&data[..80]), None);
    }

    fn normals_of(data: &[u8]) -> (Less, Normals) {
        super::normals(data).unwrap_or_default()
    }

    #[test]
    fn keys_of_a_joint() {
        // One joint: 9 tracks. The first turns with two keys, the second is the same, the others have one value
        let mut b = vec![0; 0x24 + 9 * 6];
        put(&mut b, 0x0C, 1);
        put(&mut b, 0x14, 0x24);
        let mut row = |i: usize, count: u16, first: u16| {
            let at = 0x24 + i * 6;
            b[at..at + 2].copy_from_slice(&count.to_le_bytes());
            b[at + 2..at + 4].copy_from_slice(&first.to_le_bytes());
        };
        for i in 0..9 {
            row(i, 1, 0);
        }
        row(1, 2, 1);
        row(4, 2, 7);
        let (scale, turn) = (b.len(), b.len() + 4);
        b.extend(1f32.to_le_bytes());
        b.extend(
            [5i16, 0, 100, 0, 30, 200, 0, 0, 100, 0, 30, 200, 0]
                .iter()
                .flat_map(|v| v.to_le_bytes()),
        );
        let moves = b.len();
        b.extend(2f32.to_le_bytes());
        for (at, v) in [(0x18, scale), (0x1C, turn), (0x20, moves)] {
            put(&mut b, at, v as u32);
        }
        b.resize(b.len().next_multiple_of(4), 0);
        let mut file = vec![0; 32];
        file[12] = 1;
        file.extend(b"1KNA");
        file.extend(((b.len()) as u32).to_le_bytes());
        file.extend(&b[8..]);
        // Four times of 2 bytes, then in one. Then one track of the two, without its two tangents
        let less = keys(&file).unwrap_or_default();
        assert_eq!((less.now - less.first, less.now - less.second), (4, 24 - 6));
    }

    #[test]
    fn columns_of_a_table() {
        // Two equal words, a third that differs, two rows
        let mut data = vec![0; 16 + 3 * 12];
        for (i, v) in [2, 3, 52, 12].iter().enumerate() {
            put(&mut data, i * 4, *v);
        }
        for i in 0..3 {
            put(&mut data, 16 + i * 12 + 4, u32::MAX);
            put(&mut data, 16 + i * 12 + 8, i as u32 * 4);
        }
        for v in [7u32, 7, 70_000, 9, 9, 1] {
            data.extend(v.to_le_bytes());
        }
        let less = columns(&data).unwrap_or_default();
        assert_eq!((less.now - less.first, less.now - less.second), (8, 8));
        put(&mut data, 52 + 8, 70);
        let less = columns(&data).unwrap_or_default();
        assert_eq!((less.now - less.first, less.now - less.second), (8, 16));
        assert_eq!(columns(&data[..60]), None);
    }
}
