//! Materials that bend the copy of the screen: what their indirect matrices can move it by, in pixels. For the chip's limits
//! (`docs/renderer.md`, "Bending"). Reads the files as they are on the disc.
//!
//! The game puts the copy in the place of the textures named in [`SCREEN`] (`DisplayListMaker::checkTexture`,
//! `MR::initMirrorReflection`, `EffectSystem`, `LayoutManager::replaceIndDummyTexture`). The list has the names of materials and textures,
//! so it is a file of its own and not part of the report. Matrices that the game's code sets itself are not in any file.

use std::collections::BTreeSet;
use std::fmt::Write;

use crate::conv::tex::gx::{decode_level, decode_palette};
use crate::conv::tex::{Bti, Source};

const SCREEN: [&str; 2] = ["inddummy", "mirrortex"];

/// `GXTexMapID` or index for nothing.
const NONE: u16 = 0xFFFF;

pub(super) struct Bend {
    path: String,
    material: String,
    stage: usize,
    matrix: u8,
    bent: String,
    offsets: String,
    /// The largest entry times 2 to the power of the exponent.
    largest: f32,
    /// The furthest that the texels of the offset texture really move it, across and down.
    real: Option<[f32; 2]>,
    /// The archive that the file is in has an animation of indirect matrices.
    animated: bool,
}

impl Bend {
    /// Layouts and their animations lie in different folders of one archive.
    pub fn look_for(&mut self, folders: &BTreeSet<String>) {
        let archive = |path: &str| path.find(".arc/").map(|i| path[..i].to_string());
        self.animated = self.path.ends_with(".brlyt")
            && folders
                .iter()
                .any(|f| archive(&format!("{f}/")) == archive(&self.path));
    }
}

pub(super) fn be16(data: &[u8], at: usize) -> Option<u16> {
    let bytes = data.get(at..at.checked_add(2)?)?.try_into().ok()?;
    Some(u16::from_be_bytes(bytes))
}

pub(super) fn be32(data: &[u8], at: usize) -> Option<usize> {
    let bytes = data.get(at..at.checked_add(4)?)?.try_into().ok()?;
    Some(u32::from_be_bytes(bytes) as usize)
}

fn float(data: &[u8], at: usize) -> Option<f32> {
    be32(data, at).map(|v| f32::from_bits(v as u32))
}

fn name_at(data: &[u8], at: usize) -> Option<String> {
    let text = data.get(at..)?;
    let end = text.iter().take(64).position(|b| *b == 0)?;
    Some(text[..end].escape_ascii().to_string())
}

fn is_screen(name: &str) -> bool {
    let name = name.to_ascii_lowercase();
    SCREEN.contains(&name.strip_suffix(".tpl").unwrap_or(&name))
}

/// Two rows of three, for S, T and U, and the exponent already in.
type Matrix = [f32; 6];

fn largest(m: &Matrix) -> f32 {
    m.iter().fold(0.0, |most, v| most.max(v.abs()))
}

fn matrix(data: &[u8], at: usize) -> Option<Matrix> {
    let scale = 2f32.powi((*data.get(at + 24)? as i8).into());
    let mut m = [0.0; 6];
    for (i, v) in m.iter_mut().enumerate() {
        *v = float(data, at + i * 4)? * scale;
    }
    Some(m)
}

/// Offsets S, T and U are the texel's alpha, blue and green. `bias` has a bit for each that counts from 128.
fn moved(m: &Matrix, bias: u8, source: &Source) -> Option<[f32; 2]> {
    let palette = source
        .palette
        .map_or_else(Vec::new, |(f, data)| decode_palette(f, data));
    let texels = decode_level(
        source.format,
        source.data,
        &palette,
        source.width,
        source.height,
    )
    .ok()?
    .0;
    let mut most = [0f32; 2];
    for t in texels {
        let mut offset = [t[3], t[2], t[1]].map(f32::from);
        for (i, v) in offset.iter_mut().enumerate() {
            *v -= f32::from(bias >> i & 1) * 128.0;
        }
        for (row, most) in most.iter_mut().enumerate() {
            let by: f32 = (0..3).map(|i| m[row * 3 + i] * offset[i]).sum();
            *most = most.max(by.abs());
        }
    }
    Some(most)
}

fn describe(name: &str, source: Option<&Source>) -> String {
    source.map_or_else(
        || name.to_string(),
        |s| format!("{name} {}x{} {}", s.width, s.height, s.format.name()),
    )
}

/// The names of a `ResNTAB`.
fn names(block: &[u8], at: usize) -> Option<Vec<String>> {
    let count = usize::from(be16(block, at)?);
    (0..count)
        .map(|i| name_at(block, at + usize::from(be16(block, at + 6 + i * 4)?)))
        .collect()
}

/// `MAT3` and `TEX1` of a `.bdl` or `.bmd`. Older models have no indirect data.
pub(super) fn model(path: &str, file: &[u8]) -> Option<Vec<Bend>> {
    let mut found = Vec::new();
    let (mut mat, mut tex) = (None, None);
    let mut at = 0x20;
    for _ in 0..be32(file, 0x0C)? {
        let size = be32(file, at + 4)?;
        let block = file.get(at..at.checked_add(size)?)?;
        match block.get(..4)? {
            b"MAT3" => mat = Some(block),
            b"TEX1" => tex = Some(block),
            _ => {}
        }
        at += size.max(8);
    }
    let (Some(mat), Some(tex)) = (mat, tex) else {
        return Some(found);
    };
    let textures = names(tex, be32(tex, 0x10)?)?;
    if !textures.iter().any(|n| is_screen(n)) {
        return Some(found);
    }
    let texture = |n: u16| Bti::parse(tex, be32(tex, 0x0C)? + usize::from(n) * 32).ok();
    let (names_at, indirect) = (be32(mat, 0x14)?, be32(mat, 0x18)?);
    if indirect == 0 || indirect.wrapping_sub(names_at) as u32 <= 4 {
        return Some(found);
    }
    let materials = names(mat, names_at)?;
    for m in 0..usize::from(be16(mat, 8)?) {
        let data = mat.get(indirect + m * 0x138..)?.get(..0x138)?;
        if data[0] != 1 || data[1] == 0 {
            continue;
        }
        let entry = usize::from(be16(mat, be32(mat, 0x10)? + m * 2)?);
        let init = be32(mat, 0x0C)? + entry * 0x14C;
        // The number in the file's list, of texture `map` of this material.
        let number = |map: u8| -> Option<u16> {
            let i = be16(mat, init + 0x84 + usize::from(map) * 2)?;
            (map < 8 && i != NONE).then_some(())?;
            be16(mat, be32(mat, 0x48)? + usize::from(i) * 2)
        };
        let stages = *mat.get(be32(mat, 0x58)? + usize::from(*mat.get(init + 4)?))?;
        for stage in 0..usize::from(stages.min(16)) {
            let t = &data[0x78 + stage * 12..][..12];
            let order = be16(mat, init + 0xBC + stage * 2)?;
            if t[3] == 0 || t[0] > 3 || order == NONE {
                continue;
            }
            let map = *mat.get(be32(mat, 0x4C)? + usize::from(order) * 4 + 1)?;
            let Some(bent) = number(map) else { continue };
            let bent_name = textures.get(usize::from(bent))?;
            if !is_screen(bent_name) {
                continue;
            }
            // 1 to 3 are the matrices, 5 to 7 and 9 to 11 take only their scale.
            let m3 = matrix(
                data,
                0x14 + usize::from((t[3] & 3).wrapping_sub(1).min(2)) * 28,
            )?;
            let offsets = number(data[4 + usize::from(t[0]) * 4 + 1]);
            let source = offsets.and_then(texture);
            let source = source.as_ref().map(|b| &b.source);
            let offsets = offsets.and_then(|n| textures.get(usize::from(n)));
            found.push(Bend {
                path: path.into(),
                material: materials.get(m).cloned().unwrap_or_default(),
                stage,
                matrix: t[3],
                bent: describe(bent_name, texture(bent).as_ref().map(|b| &b.source)),
                offsets: describe(offsets.map_or("?", |n| n), source),
                largest: largest(&m3),
                // Whole 8-bit offsets through a matrix of six entries.
                real: source
                    .filter(|_| t[1] == 0 && t[3] <= 3)
                    .and_then(|s| moved(&m3, t[2], s)),
                animated: false,
            });
        }
    }
    Some(found)
}

/// How the disc stores a texture that an indirect stage reads: its texels move another picture. Format, width and height; none for
/// a layout's, which is a file of its own.
pub(super) type Mover = (&'static str, u16, u16);

fn mover(t: Option<Bti>) -> Mover {
    t.map_or(("?", 0, 0), |b| {
        let s = b.source;
        (s.format.name(), s.width as u16, s.height as u16)
    })
}

/// Each such texture of a model once, whatever it moves.
pub(super) fn model_movers(file: &[u8]) -> Option<Vec<Mover>> {
    let (mut mat, mut tex) = (None, None);
    let mut at = 0x20;
    for _ in 0..be32(file, 0x0C)? {
        let size = be32(file, at + 4)?;
        let block = file.get(at..at.checked_add(size)?)?;
        match block.get(..4)? {
            b"MAT3" => mat = Some(block),
            b"TEX1" => tex = Some(block),
            _ => {}
        }
        at += size.max(8);
    }
    let (Some(mat), Some(tex)) = (mat, tex) else {
        return Some(Vec::new());
    };
    let (names_at, indirect) = (be32(mat, 0x14)?, be32(mat, 0x18)?);
    if indirect == 0 || indirect.wrapping_sub(names_at) as u32 <= 4 {
        return Some(Vec::new());
    }
    let mut found = BTreeSet::new();
    for m in 0..usize::from(be16(mat, 8)?) {
        let data = mat.get(indirect + m * 0x138..)?.get(..0x138)?;
        if data[0] != 1 {
            continue;
        }
        let entry = usize::from(be16(mat, be32(mat, 0x10)? + m * 2)?);
        let init = be32(mat, 0x0C)? + entry * 0x14C;
        for stage in 0..usize::from(data[1].min(4)) {
            let map = data[4 + stage * 4 + 1];
            let i = be16(mat, init + 0x84 + usize::from(map) * 2)?;
            if map < 8 && i != NONE {
                found.insert(be16(mat, be32(mat, 0x48)? + usize::from(i) * 2)?);
            }
        }
    }
    let first = be32(tex, 0x0C)?;
    let texture = |n: &u16| mover(Bti::parse(tex, first + usize::from(*n) * 32).ok());
    Some(found.iter().map(texture).collect())
}

/// Each such texture of a `.jpc` once.
pub(super) fn particle_movers(file: &[u8]) -> Option<Vec<Mover>> {
    let mut textures = Vec::new();
    let mut at = be32(file, 12)?;
    for _ in 0..be16(file, 10)? {
        let size = be32(file, at + 4)?;
        textures.push((at, size));
        at = at.checked_add(size)?;
    }
    let mut found = BTreeSet::new();
    let mut at = 16;
    for _ in 0..be16(file, 8)? {
        let blocks = be16(file, at + 2)?;
        at += 8;
        let (mut extra, mut list) = (None, None);
        for _ in 0..blocks {
            let size = be32(file, at + 4)?;
            let block = file.get(at..at.checked_add(size)?)?;
            match block.get(..4)? {
                b"ETX1" => extra = Some(block),
                b"TDB1" => list = Some(block),
                _ => {}
            }
            at += size.max(8);
        }
        let (Some(extra), Some(list)) = (extra, list) else {
            continue;
        };
        if be32(extra, 8)? & 1 != 0 {
            found.insert(be16(list, 8 + usize::from(*extra.get(0x25)?) * 2)?);
        }
    }
    let texture = |n: &u16| {
        let (at, size) = *textures.get(usize::from(*n))?;
        Some(mover(Bti::parse(file.get(..at + size)?, at + 0x20).ok()))
    };
    found.iter().map(texture).collect()
}

/// The effects of a `.jpc`. `JPAResource` bends the first texture by the one that `ETX1` names.
pub(super) fn particles(path: &str, file: &[u8]) -> Option<Vec<Bend>> {
    let mut found = Vec::new();
    let mut textures = Vec::new();
    let mut at = be32(file, 12)?;
    for _ in 0..be16(file, 10)? {
        let size = be32(file, at + 4)?;
        textures.push((
            name_at(file, at + 0x0C)?,
            Bti::parse(file.get(..at + size)?, at + 0x20).ok(),
        ));
        at += size;
    }
    let mut at = 16;
    for _ in 0..be16(file, 8)? {
        let id = be16(file, at)?;
        let blocks = be16(file, at + 2)?;
        at += 8;
        let (mut shape, mut extra, mut list) = (None, None, None);
        for _ in 0..blocks {
            let size = be32(file, at + 4)?;
            let block = file.get(at..at.checked_add(size)?)?;
            match block.get(..4)? {
                b"BSP1" => shape = Some(block),
                b"ETX1" => extra = Some(block),
                b"TDB1" => list = Some(block),
                _ => {}
            }
            at += size.max(8);
        }
        let (Some(shape), Some(extra), Some(list)) = (shape, extra, list) else {
            continue;
        };
        if be32(extra, 8)? & 1 == 0 {
            continue;
        }
        let texture = |i: u8| textures.get(usize::from(be16(list, 8 + usize::from(i) * 2)?));
        // The first texture, or all that an animation shows.
        let mut first = vec![*shape.get(0x20)?];
        if shape.get(0x1E)? & 1 != 0 {
            let moving = be32(shape, 8)? & 0x0100_0000 != 0;
            let from = 0x34 + if moving { 0x28 } else { 0 };
            first = shape
                .get(from..from + usize::from(*shape.get(0x1F)?))?
                .to_vec();
        }
        let screen = first.iter().filter_map(|i| texture(*i));
        let Some(bent) = screen.into_iter().find(|t| is_screen(&t.0)) else {
            continue;
        };
        let m = matrix(extra, 0x0C)?;
        let offsets = texture(*extra.get(0x25)?);
        let source = offsets.and_then(|t| t.1.as_ref()).map(|b| &b.source);
        found.push(Bend {
            path: path.into(),
            material: format!("effect {id}"),
            stage: 0,
            matrix: 1,
            bent: describe(&bent.0, bent.1.as_ref().map(|b| &b.source)),
            offsets: describe(offsets.map_or("?", |t| &t.0), source),
            largest: largest(&m),
            real: source.and_then(|s| moved(&m, 7, s)),
            animated: false,
        });
    }
    Some(found)
}

/// The materials of a `.brlyt`. Their textures are files of their own, so only names. The matrix comes from a scale, a turn and a
/// move, as `CalcIndTexMtx` has it.
pub(super) fn layout(path: &str, file: &[u8]) -> Option<Vec<Bend>> {
    let mut found = Vec::new();
    let mut textures = Vec::new();
    let mut at = usize::from(be16(file, 12)?);
    for _ in 0..be16(file, 14)? {
        let size = be32(file, at + 4)?;
        let block = file.get(at..at.checked_add(size)?)?;
        match block.get(..4)? {
            b"txl1" => {
                for i in 0..usize::from(be16(block, 8)?) {
                    textures.push(name_at(block, 12 + be32(block, 12 + i * 8)?)?);
                }
            }
            b"mat1" => {
                for i in 0..usize::from(be16(block, 8)?) {
                    let from = be32(block, 12 + i * 4)?;
                    layout_material(path, block.get(from..)?, &textures, &mut found)?;
                }
            }
            _ => {}
        }
        at += size.max(8);
    }
    Some(found)
}

fn layout_material(path: &str, m: &[u8], textures: &[String], found: &mut Vec<Bend>) -> Option<()> {
    let bits = be32(m, 0x3C)?;
    let count = |shift: u32, length: u32| bits >> shift & ((1 << length) - 1);
    let texture = |map: u8| {
        (usize::from(map) < count(0, 4))
            .then(|| be16(m, 0x40 + usize::from(map) * 4))
            .flatten()
            .and_then(|n| textures.get(usize::from(n)))
    };
    let matrices = 0x40
        + count(0, 4) * 4
        + count(4, 4) * 20
        + (count(8, 4) + count(25, 1) + count(27, 1) + count(12, 1)) * 4;
    let orders = matrices + count(13, 2) * 20;
    let stages = orders + count(15, 3) * 4;
    for stage in 0..count(18, 5) {
        let s = m.get(stages + stage * 16..)?.get(..16)?;
        let selected = s[13] >> 3 & 15;
        // Bit 8 of the map is in the next byte: no texture.
        let Some(bent) = texture(s[2]).filter(|n| s[3] & 1 == 0 && is_screen(n)) else {
            continue;
        };
        if selected == 0 {
            continue;
        }
        let index = usize::from((selected & 3).wrapping_sub(1).min(2));
        let v: Option<Vec<f32>> = (0..5)
            .map(|i| float(m, matrices + index * 20 + i * 4))
            .collect();
        let v = v.filter(|_| index < count(13, 2)).unwrap_or(vec![0.0; 5]);
        let (sin, cos) = v[2].to_radians().sin_cos();
        let matrix = [cos * v[3], -sin * v[4], v[0], sin * v[3], cos * v[4], v[1]];
        let offsets = m.get(orders + usize::from(s[12]) * 4 + 1);
        found.push(Bend {
            path: path.into(),
            material: name_at(m, 0).unwrap_or_else(|| m[..20].escape_ascii().to_string()),
            stage,
            matrix: selected,
            bent: bent.clone(),
            offsets: offsets
                .and_then(|n| texture(*n))
                .cloned()
                .unwrap_or("?".into()),
            largest: largest(&matrix),
            real: None,
            animated: false,
        });
    }
    Some(())
}

/// The materials of a `.brlyt` with a map that one TEV stage draws and another, or the same, is bent by.
pub(super) fn layout_drawn_and_bent_by(file: &[u8]) -> Option<u64> {
    let mut found = 0;
    let mut at = usize::from(be16(file, 12)?);
    for _ in 0..be16(file, 14)? {
        let size = be32(file, at + 4)?;
        let block = file.get(at..at.checked_add(size)?)?;
        if block.starts_with(b"mat1") {
            for i in 0..usize::from(be16(block, 8)?) {
                let m = block.get(be32(block, 12 + i * 4)?..)?;
                found += u64::from(is_drawn_and_bent_by(m)?);
            }
        }
        at += size.max(8);
    }
    Some(found)
}

fn is_drawn_and_bent_by(m: &[u8]) -> Option<bool> {
    // As in `layout_material`.
    let bits = be32(m, 0x3C)?;
    let count = |shift: u32, length: u32| bits >> shift & ((1 << length) - 1);
    let orders = 0x40
        + count(0, 4) * 4
        + (count(4, 4) + count(13, 2)) * 20
        + (count(8, 4) + count(25, 1) + count(27, 1) + count(12, 1)) * 4;
    let stages = orders + count(15, 3) * 4;
    let (mut drawn, mut bent_by) = (0u8, 0u8);
    for stage in 0..count(18, 5) {
        let s = m.get(stages + stage * 16..)?.get(..16)?;
        let inputs = |i: usize| [s[i] & 15, s[i] >> 4, s[i + 1] & 15, s[i + 1] >> 4];
        let reads = inputs(4).iter().any(|v| matches!(v, 8 | 9)) || inputs(8).contains(&4);
        if s[2] > 7 || s[3] & 1 != 0 || !reads {
            continue;
        }
        drawn |= 1 << s[2];
        if s[13] >> 3 & 15 != 0 && usize::from(s[12]) < count(15, 3) {
            bent_by |= 1 << (m.get(orders + usize::from(s[12]) * 4 + 1)? & 7);
        }
    }
    Some(drawn & bent_by != 0)
}

/// Largest first.
pub(super) fn write(bends: &[Bend], unreadable: u64) -> String {
    let mut out = String::from(
        "# From gxprep census. Materials that bend the screen's copy. Has names of materials and textures.\n\
         # largest: the largest entry of the matrix, exponent included. possible: that times 127, in pixels.\n\
         # real: the furthest its texels move it, across and down. animated: that archive has animated indirect matrices.\n",
    );
    let _ = writeln!(
        out,
        "# {} materials, {unreadable} files that could not be read",
        bends.len()
    );
    out += "largest\tpossible\treal\tstage\tmatrix\tbent\toffsets\tanimated\tmaterial\tfile\n";
    let mut sorted: Vec<&Bend> = bends.iter().collect();
    sorted.sort_by(|a, b| {
        let by_name = || (&a.path, &a.material, a.stage).cmp(&(&b.path, &b.material, b.stage));
        b.largest.total_cmp(&a.largest).then_with(by_name)
    });
    for b in sorted {
        let real = match b.real {
            Some([x, y]) => format!("{x:.2} {y:.2}"),
            None => "-".into(),
        };
        let _ = writeln!(
            out,
            "{:.4}\t{:.1}\t{real}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
            b.largest,
            b.largest * 127.0,
            b.stage,
            b.matrix,
            b.bent,
            b.offsets,
            if b.animated { "yes" } else { "no" },
            b.material,
            b.path
        );
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn put(out: &mut Vec<u8>, at: usize, bytes: &[u8]) {
        if out.len() < at + bytes.len() {
            out.resize(at + bytes.len(), 0);
        }
        out[at..at + bytes.len()].copy_from_slice(bytes);
    }

    fn put32(out: &mut Vec<u8>, at: usize, v: usize) {
        put(out, at, &(v as u32).to_be_bytes());
    }

    /// Two rows with 0.5 for S and T, times 2 to the power of 4.
    fn put_matrix(out: &mut Vec<u8>, at: usize) {
        for (i, v) in [0.5f32, 0.0, 0.0, 0.0, -0.25, 0.0].iter().enumerate() {
            put(out, at + i * 4, &v.to_be_bytes());
        }
        put(out, at + 24, &[4]);
    }

    fn put_names(out: &mut Vec<u8>, at: usize, names: &[&str]) {
        put(out, at, &[0, names.len() as u8, 0xFF, 0xFF]);
        let mut text = 4 + names.len() * 4;
        for (i, name) in names.iter().enumerate() {
            put(out, at + 4 + i * 4, &[0, 0, 0, text as u8]);
            put(out, at + text, &[name.as_bytes(), &[0]].concat());
            text += name.len() + 1;
        }
    }

    /// 4x4 texels, IA8: alpha 128 but for one of 132, grey 128 but for one of 118.
    fn texels() -> Vec<u8> {
        let mut out = [128u8, 128].repeat(16);
        out[6] = 132;
        out[9] = 118;
        out
    }

    /// An `IA8` texture of 4x4 whose texels are `image` bytes after it.
    fn timg(image: u8) -> [u8; 32] {
        let mut t = [0; 32];
        t[0] = 3;
        (t[3], t[5]) = (4, 4);
        t[0x18] = 1;
        t[0x1F] = image;
        t
    }

    fn block(tag: &[u8; 4], mut data: Vec<u8>) -> Vec<u8> {
        data.resize(data.len().next_multiple_of(4), 0);
        put(&mut data, 0, tag);
        let size = data.len();
        put32(&mut data, 4, size);
        data
    }

    fn sample_model(screen: &str) -> Vec<u8> {
        let mut tex = Vec::new();
        put(&mut tex, 8, &[0, 2]);
        put32(&mut tex, 0x0C, 0x20);
        put32(&mut tex, 0x10, 0x80);
        put(&mut tex, 0x20, &timg(0x40));
        put(&mut tex, 0x40, &timg(0x20));
        put(&mut tex, 0x60, &texels());
        put_names(&mut tex, 0x80, &["Wave", screen]);

        let mut mat = Vec::new();
        put(&mut mat, 8, &[0, 1]);
        let tables = [
            (0x0C, 0x100),
            (0x10, 0x260),
            (0x14, 0x270),
            (0x18, 0x300),
            (0x48, 0x268),
            (0x4C, 0x26C),
            (0x58, 0x264),
        ];
        for (field, at) in tables {
            put32(&mut mat, field, at);
        }
        put(&mut mat, 0x100, &[0xFF; 0x14C]);
        put(&mut mat, 0x104, &[0]);
        // Map 0 is the screen, map 1 the offsets.
        put(&mut mat, 0x100 + 0x84, &[0, 1, 0, 0]);
        put(&mut mat, 0x100 + 0xBC, &[0, 0]);
        put(&mut mat, 0x260, &[0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1]);
        put(&mut mat, 0x26C, &[0, 0, 4, 0]);
        put_names(&mut mat, 0x270, &["Water"]);
        put(&mut mat, 0x300, &[1, 1, 0, 0, 1, 1]);
        put_matrix(&mut mat, 0x314 + 28);
        // Stage 0: 8 bits, all three from 128, the second matrix.
        put(&mut mat, 0x300 + 0x78, &[0, 0, 7, 2]);
        put(&mut mat, 0x300 + 0x137, &[0]);

        let mut out = b"J3D2bdl4".to_vec();
        put32(&mut out, 0x0C, 2);
        out.resize(0x20, 0);
        out.extend(block(b"MAT3", mat));
        out.extend(block(b"TEX1", tex));
        out
    }

    #[test]
    fn a_model() {
        let file = sample_model("IndDummy");
        let found = model("a.arc/a.bdl", &file).unwrap();
        assert_eq!(found.len(), 1);
        // S moves it by 4 at most through 8, T by 10 through 4.
        assert_eq!(found[0].real, Some([32.0, 40.0]));
        assert_eq!(model_movers(&file).unwrap(), [("IA8", 4, 4)]);
        let text = write(&found, 0);
        let line = "8.0000\t1016.0\t32.00 40.00\t0\t2\tIndDummy 4x4 IA8\tWave 4x4 IA8\tno\tWater\ta.arc/a.bdl";
        assert_eq!(text.lines().last(), Some(line));
        assert!(model("a", &sample_model("Other")).unwrap().is_empty());
        for at in 0..file.len() {
            let _ = (model("a", &file[..at]), model_movers(&file[..at]));
            let mut bad = file.clone();
            bad[at] = 0xFF;
            let _ = (model("a", &bad), model_movers(&bad));
        }
    }

    #[test]
    fn effects() {
        let mut shape = vec![0; 0x34];
        shape[0x20] = 1;
        let mut extra = vec![0; 0x28];
        extra[11] = 1;
        put_matrix(&mut extra, 0x0C);
        let mut file = b"JPAC2-10".to_vec();
        put(&mut file, 8, &[0, 1, 0, 2]);
        put(&mut file, 16, &[0, 77, 0, 3, 0, 0, 2, 0]);
        file.extend(block(b"BSP1", shape));
        file.extend(block(b"ETX1", extra));
        file.extend(block(b"TDB1", vec![0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1]));
        let textures = file.len();
        put32(&mut file, 12, textures);
        for name in ["Wave", "IndDummy"] {
            let mut t = Vec::new();
            put(&mut t, 0x0C, name.as_bytes());
            put(&mut t, 0x20, &timg(0x20));
            put(&mut t, 0x40, &texels());
            file.extend(block(b"TEX1", t));
        }
        let found = particles("e.jpc", &file).unwrap();
        assert_eq!(found.len(), 1);
        assert_eq!(found[0].material, "effect 77");
        assert_eq!(particle_movers(&file).unwrap(), [("IA8", 4, 4)]);
        assert_eq!((found[0].largest, found[0].real), (8.0, Some([32.0, 40.0])));
        for at in 0..file.len() {
            let _ = (particles("e", &file[..at]), particle_movers(&file[..at]));
            let mut bad = file.clone();
            bad[at] = 0xFF;
            let _ = (particles("e", &bad), particle_movers(&bad));
        }
    }

    #[test]
    fn a_layout() {
        let mut list = Vec::new();
        put(&mut list, 8, &[0, 2]);
        put32(&mut list, 12, 16);
        put32(&mut list, 20, 25);
        put(&mut list, 28, b"Wave.tpl\0IndDummy.tpl\0");
        let mut mat = Vec::new();
        put(&mut mat, 8, &[0, 1]);
        put32(&mut mat, 12, 16);
        put(&mut mat, 16, b"Glass");
        // Two textures, one indirect matrix, one indirect stage, one TEV stage.
        put32(&mut mat, 16 + 0x3C, 2 | 1 << 13 | 1 << 15 | 1 << 18);
        put(&mut mat, 16 + 0x40, &[0, 1, 0, 0, 0, 0, 0, 0]);
        for (i, v) in [0f32, 0.0, 90.0, 2.0, 3.0].iter().enumerate() {
            put(&mut mat, 16 + 0x48 + i * 4, &v.to_be_bytes());
        }
        put(&mut mat, 16 + 0x5C, &[0, 1, 0, 0]);
        put(
            &mut mat,
            16 + 0x60,
            &[0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7 | 1 << 3, 0, 0],
        );
        let mut file = b"RLYT\xFE\xFF\0\x0A\0\0\0\0\0\x10\0\x02".to_vec();
        file.extend(block(b"txl1", list));
        file.extend(block(b"mat1", mat));
        let mut found = layout("l.arc/blyt/a.brlyt", &file).unwrap();
        assert_eq!(found.len(), 1);
        let b = &mut found[0];
        assert_eq!(
            (b.material.as_str(), b.bent.as_str()),
            ("Glass", "IndDummy.tpl")
        );
        assert_eq!((b.offsets.as_str(), b.largest), ("Wave.tpl", 3.0));
        // Its stage has no texture among its inputs, then map 0's color, then that of map 1, which bends it.
        let inputs = file.len() - 16 + 4;
        for (map, input, count) in [(1, 0, 0), (0, 8, 0), (1, 8, 1)] {
            (file[inputs], file[inputs - 2]) = (input, map);
            assert_eq!(layout_drawn_and_bent_by(&file), Some(count));
        }
        b.look_for(&BTreeSet::from(["other.arc/anim".to_string()]));
        assert!(!b.animated);
        b.look_for(&BTreeSet::from(["l.arc/anim".to_string()]));
        assert!(b.animated);
        for at in 0..file.len() {
            let _ = (
                layout("l", &file[..at]),
                layout_drawn_and_bent_by(&file[..at]),
            );
            let mut bad = file.clone();
            bad[at] = 0xFF;
            let _ = (layout("l", &bad), layout_drawn_and_bent_by(&bad));
        }
    }
}
