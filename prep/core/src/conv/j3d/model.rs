//! Models (`.bdl`, `.bmd`) and material tables (`.bmt`). See `docs/model-format.md`.
//!
//! Every block the console still needs keeps its layout with its numbers swapped. `VTX1` and `SHP1` become a mesh,
//! `MDL3` is dropped, and `TEX1` gets texture records in place of pixels.

use super::check::check;
use super::mesh::{self, Facts, Mesh};
use super::pattern::Pattern;
use super::swap::{assemble, blocks, layout_size, printable, Block, Layout, Swapper, SKIP};
use super::vertex::{Shapes, Vertices};
use crate::conv::tex::exceptions::Rule;
use crate::conv::tex::file::TIMG_SIZE;
use crate::conv::tex::{Bti, Options, TextureSet};

/// Texels of all textures of one file, before anything is known about them. 64 MB as DXT5.
const MAX_TEXELS: u64 = 64 << 20;
const MAX_TEXTURES: usize = 4096;

const NONE: u16 = 0xFFFF;

/// A converted file. Empty sections aren't stored.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Model {
    pub main: Vec<u8>,
    pub vertices: Vec<u8>,
    pub commands: Vec<u8>,
    pub pixels: Vec<u8>,
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Kind {
    /// `J3DModelLoader_v21`: `MAT2` in place of `MAT3`.
    Old,
    Model,
    Materials,
}

fn kind_of(file: &[u8]) -> Option<Kind> {
    match file.get(..8)? {
        b"J3D2bmd2" => Some(Kind::Old),
        b"J3D2bmd3" | b"J3D2bdl3" | b"J3D2bdl4" => Some(Kind::Model),
        b"J3D2bmt3" => Some(Kind::Materials),
        _ => None,
    }
}

pub fn is_model(file: &[u8]) -> bool {
    kind_of(file).is_some()
}

/// `path` is for the texture exception list.
pub fn convert(path: &str, file: &[u8]) -> Result<Model, String> {
    convert_with(path, file, &[])
}

/// `patterns`: what animations of textures next to it can put on its maps.
pub fn convert_with(path: &str, file: &[u8], patterns: &[Pattern]) -> Result<Model, String> {
    let kind = kind_of(file).ok_or("not a model")?;
    if u32::try_from(file.len()).is_err() {
        return Err("over 4 GB".into());
    }
    let blocks = blocks(file)?;
    let find = |tag: &[u8; 4]| -> Result<Option<Block>, String> {
        let mut found = blocks.iter().filter(|b| b.tag == *tag);
        let first = found.next().copied();
        match found.next() {
            Some(_) => Err(format!("{} is there twice", String::from_utf8_lossy(tag))),
            None => Ok(first),
        }
    };
    let need = |tag: &[u8; 4]| {
        find(tag)?.ok_or_else(|| format!("{} is missing", String::from_utf8_lossy(tag)))
    };

    // The loader takes either one from its own version only, and skips the other.
    let material_tag = if kind == Kind::Old { b"MAT2" } else { b"MAT3" };
    let material_block = find(material_tag)?;
    // A `.bdl` could do on the Wii with `MDL3` alone. There is nothing to draw from then.
    if material_block.is_none() && find(b"MDL3")?.is_some() {
        return Err("materials only as GX display lists (MDL3)".into());
    }
    let materials = material_block
        .map(|b| within(b, |s| self::materials(s, kind == Kind::Old, patterns)))
        .transpose()?;
    let texture_block = find(b"TEX1")?;
    let textures = texture_block
        .map(|b| {
            let uses = materials.as_ref().map_or(&[][..], |m| &m.1.uses);
            textures(path, b, uses).map_err(|e| format!("TEX1: {e}"))
        })
        .transpose()?;

    let mut out: Vec<([u8; 4], Vec<u8>)> = Vec::new();
    let mut mesh = Mesh {
        cpu: Vec::new(),
        gpu: Vec::new(),
        cmd: Vec::new(),
    };
    if kind != Kind::Materials {
        let (inf, jnt) = (need(b"INF1")?, need(b"JNT1")?);
        let shp = need(b"SHP1")?;
        let (joint_block, joints) = within(jnt, joints)?;
        let shapes = Shapes::parse(shp).map_err(|e| format!("SHP1: {e}"))?;
        let counts = [
            joints,
            materials.as_ref().map_or(0, |m| m.1.count),
            shapes.count,
        ];
        let (info_block, vertex_count) = within(inf, |s| information(s, counts))?;
        let envelopes = find(b"EVP1")?
            .map(|b| within(b, |s| envelopes(s, joints)))
            .transpose()?;
        let envelope_count = envelopes.as_ref().map_or(0, |e| e.1);
        let draws = find(b"DRW1")?
            .map(|b| within(b, |s| draw_matrices(s, joints, envelope_count)))
            .transpose()?;

        let facts = Facts {
            draw_matrices: draws.as_ref().map_or(0, |d| d.1),
            vertex_count,
            source_positions: materials.as_ref().is_some_and(|m| m.1.fur),
        };
        let vertices = Vertices::parse(file, need(b"VTX1")?).map_err(|e| format!("VTX1: {e}"))?;
        mesh = mesh::convert(&vertices, shapes, &facts)?;
        check(&mesh).map_err(|e| format!("the converted mesh is wrong ({e})"))?;

        // In the order the loader expects: whatever a block needs is there before it.
        out.push((*b"INF1", info_block));
        if let Some((block, _)) = envelopes {
            out.push((*b"EVP1", block));
        }
        if let Some((block, _)) = draws {
            out.push((*b"DRW1", block));
        }
        out.push((*b"JNT1", joint_block));
        let mut block = vec![0; 32];
        block.extend(&mesh.cpu);
        out.push((*b"MSH1", block));
    }
    if let Some((block, _)) = materials {
        out.push((*material_tag, block));
    }
    let mut pixels = Vec::new();
    if let Some((block, p)) = textures {
        out.push((*b"TEX1", block));
        pixels = p;
    }
    Ok(Model {
        main: assemble(&file[..4], &file[4..8], out),
        vertices: mesh.gpu,
        commands: mesh.cmd,
        pixels,
    })
}

/// Swaps a block, naming it in errors.
fn within<T>(
    block: Block,
    swap: impl FnOnce(&mut Swapper) -> Result<T, String>,
) -> Result<(Vec<u8>, T), String> {
    let mut s = Swapper::new(block.data);
    let result = s.numbers(0, 4, 2).and_then(|()| swap(&mut s));
    let result = result.map_err(|e| format!("{}: {e}", String::from_utf8_lossy(&block.tag)))?;
    Ok((s.finish(), result))
}

/// `J3DModelInfoBlock`. Returns the vertex count.
fn information(s: &mut Swapper, counts: [usize; 3]) -> Result<u32, String> {
    s.numbers(0x08, 2, 1)?;
    s.numbers(0x0C, 4, 3)?;
    let mut at = s.place(0x14)?;
    if at == 0 {
        return Err("no hierarchy".into());
    }
    loop {
        let (kind, value) = (s.u16(at)?, usize::from(s.u16(at + 2)?));
        s.numbers(at, 2, 2)?;
        let exists = match kind {
            0 => break,
            // Down and up a level.
            1 | 2 => true,
            // Joint, material, shape.
            0x10..=0x12 => value < counts[usize::from(kind) - 0x10],
            _ => return Err(format!("hierarchy node of type {kind:#x}")),
        };
        if !exists {
            return Err(format!("the hierarchy names {kind:#x} number {value}"));
        }
        at += 4;
    }
    s.u32(0x10)
}

/// `J3DEnvelopeBlock`. Returns the number of envelopes.
fn envelopes(s: &mut Swapper, joints: usize) -> Result<u16, String> {
    s.numbers(0x08, 2, 1)?;
    s.numbers(0x0C, 4, 4)?;
    let count = s.u16(0x08)?;
    let [sizes, indices, weights, inverse] = [
        s.place(0x0C)?,
        s.place(0x10)?,
        s.place(0x14)?,
        s.place(0x18)?,
    ];
    let mut used = 0;
    if count != 0 {
        if [sizes, indices, weights, inverse].contains(&0) {
            return Err("a table is missing".into());
        }
        s.numbers(sizes, 1, count.into())?;
        let mut total = 0;
        for i in 0..usize::from(count) {
            total += usize::from(s.u8(sizes + i)?);
        }
        s.numbers(indices, 2, total)?;
        s.numbers(weights, 4, total)?;
        for i in 0..total {
            let joint = usize::from(s.u16(indices + i * 2)?);
            if joint >= joints {
                return Err(format!("an envelope names joint {joint}"));
            }
            used = used.max(joint + 1);
        }
    }
    if inverse != 0 {
        // One per joint, but not every exporter may write those that no envelope uses.
        let there = s.src().len().saturating_sub(inverse) / 48;
        s.numbers(inverse, 4, joints.min(there).max(used) * 12)?;
    }
    Ok(count)
}

/// `J3DDrawBlock`. Returns the entries that are left once the loader has taken off the envelopes, which are there twice.
fn draw_matrices(s: &mut Swapper, joints: usize, envelopes: u16) -> Result<u16, String> {
    s.numbers(0x08, 2, 1)?;
    s.numbers(0x0C, 4, 2)?;
    let stored = s.u16(0x08)?;
    let count = stored
        .checked_sub(envelopes)
        .ok_or("fewer matrices than envelopes")?;
    let (flags, indices) = (s.place(0x0C)?, s.place(0x10)?);
    if stored != 0 && (flags == 0 || indices == 0) {
        return Err("a table is missing".into());
    }
    s.numbers(flags, 1, stored.into())?;
    s.numbers(indices, 2, stored.into())?;
    for i in 0..usize::from(count) {
        let index = usize::from(s.u16(indices + i * 2)?);
        let limit = if s.u8(flags + i)? == 1 {
            envelopes.into()
        } else {
            joints
        };
        if index >= limit {
            return Err(format!("draw matrix {i} names number {index}"));
        }
    }
    Ok(count)
}

/// `J3DJointBlock`. Returns the number of joints.
fn joints(s: &mut Swapper) -> Result<usize, String> {
    // Kind, scale compensation, scale, rotation, translation, radius, box.
    const JOINT: &Layout = &[
        (2, 1),
        (1, 1),
        (SKIP, 1),
        (4, 3),
        (2, 3),
        (SKIP, 2),
        (4, 10),
    ];
    s.numbers(0x08, 2, 1)?;
    s.numbers(0x0C, 4, 3)?;
    let count = usize::from(s.u16(0x08)?);
    let entries = indexed(s, 0x10, count)?;
    table(s, 0x0C, JOINT, entries)?;
    let names = s.place(0x14)?;
    s.names(names)?;
    Ok(count)
}

/// Swaps an index table with `count` entries at the offset in `field`, and returns how many records it reaches.
fn indexed(s: &mut Swapper, field: usize, count: usize) -> Result<usize, String> {
    if count == 0 {
        return Ok(0);
    }
    table(s, field, &[(2, 1)], count)?;
    let at = s.place(field)?;
    let mut used = 0;
    for i in 0..count {
        used = used.max(usize::from(s.u16(at + i * 2)?) + 1);
    }
    Ok(used)
}

/// Swaps `count` records at the offset in `field`.
fn table(s: &mut Swapper, field: usize, layout: &Layout, count: usize) -> Result<(), String> {
    if count == 0 {
        return Ok(());
    }
    match s.place(field)? {
        0 => Err(format!("the table at {field:#x} is missing")),
        at => s.records(at, layout, count),
    }
}

/// What the rest needs to know about the materials.
struct Materials {
    count: usize,
    /// By texture number: used by an indirect stage, so its texels are offsets and not a picture.
    /// By number in `TEX1`: an indirect stage reads it.
    /// By texture: read by an indirect stage, and by any other.
    uses: Vec<[bool; 2]>,
    /// `MR::isUseFur`.
    fur: bool,
}

/// A table of `MAT3` and which bytes of a material's init data index it.
struct Link {
    /// Of the table's offset in the block header: `MAT3`, `MAT2`.
    field: [usize; 2],
    /// Of the first index in the init data: `MAT3`, `MAT2`. 0: that version has none.
    index: [usize; 2],
    /// Bytes of an index. All ones means none.
    size: usize,
    count: usize,
    record: &'static Layout,
}

const BYTES_4: &Layout = &[(1, 4)];

const fn link(
    field: [usize; 2],
    index: [usize; 2],
    size: usize,
    count: usize,
    record: &'static Layout,
) -> Link {
    Link {
        field,
        index,
        size,
        count,
        record,
    }
}

const TEX_GEN_COUNT: usize = 6;
const TEX_COORDS: usize = 7;
const TEX_NUMBERS: usize = 9;
const STAGE_INPUTS: usize = 10;
const STAGE_COUNT: usize = 13;

/// Everything `J3DMaterialFactory` and `J3DMaterialFactory_v21` read through the init data. Light data, second texture
/// coordinates and second texture matrices are in the file, but the game has no code for them.
const LINKS: [Link; 23] = [
    link([0x1C, 0x18], [0x01, 0x01], 1, 1, &[(4, 1)]), // cull mode
    link([0x20, 0x1C], [0x08, 0x08], 2, 2, BYTES_4),   // material color
    link([0x24, 0x20], [0x02, 0x02], 1, 1, &[(1, 1)]), // color channel count
    link([0x28, 0x24], [0x0C, 0x0C], 2, 4, &[(1, 8)]), // color channels
    link([0x2C, 0], [0x14, 0], 2, 2, BYTES_4),         // ambient color
    link([0x6C, 0x60], [0x146, 0x132], 2, 1, &[(1, 8)]), // alpha compare
    link([0x34, 0x28], [0x03, 0x03], 1, 1, &[(1, 1)]), // texture coordinate count
    link([0x38, 0x2C], [0x28, 0x14], 2, 8, BYTES_4),   // texture coordinates
    link(
        [0x40, 0x34], // texture matrices
        [0x48, 0x34],
        2,
        8,
        // Flags, center, scale, rotation, translation, effect matrix.
        &[(1, 4), (4, 5), (2, 1), (SKIP, 2), (4, 18)],
    ),
    link([0x48, 0x3C], [0x84, 0x70], 2, 8, &[(2, 1)]), // texture numbers
    link([0x4C, 0x40], [0xBC, 0xA8], 2, 16, BYTES_4),  // stage inputs
    link([0x50, 0x44], [0xDC, 0xC8], 2, 4, &[(2, 4)]), // registers
    link([0x54, 0x48], [0x94, 0x80], 2, 4, BYTES_4),   // constants
    link([0x58, 0x4C], [0x04, 0x04], 1, 1, &[(1, 1)]), // stage count
    link([0x5C, 0x50], [0xE4, 0xD0], 2, 16, &[(1, 20)]), // stages
    link([0x60, 0x54], [0x104, 0xF0], 2, 16, BYTES_4), // swap mode of a stage
    link([0x64, 0x58], [0x124, 0x110], 2, 4, BYTES_4), // swap tables
    link(
        [0x68, 0x5C], // fog
        [0x144, 0x130],
        2,
        1,
        // Type, adjust, center, four distances, color, adjust table.
        &[(1, 2), (2, 1), (4, 4), (1, 4), (2, 10)],
    ),
    link([0x70, 0x64], [0x148, 0x134], 2, 1, BYTES_4), // blending
    link([0x74, 0x68], [0x06, 0x06], 1, 1, BYTES_4),   // depth
    link([0x78, 0x6C], [0x05, 0x05], 1, 1, &[(1, 1)]), // depth before texture
    link([0x7C, 0x70], [0x07, 0x07], 1, 1, &[(1, 1)]), // dither
    link(
        [0x80, 0x74], // bump scale
        [0x14A, 0x136],
        2,
        1,
        &[(1, 1), (SKIP, 3), (4, 3)],
    ),
];

/// `J3DMaterialInitData` and its older version. Skipped: indices of the tables the game has no code for.
const INIT: [&Layout; 2] = [
    &[
        (1, 8),
        (2, 8),
        (SKIP, 0x10),
        (2, 8),
        (SKIP, 0x10),
        (2, 8),
        (SKIP, 0x2C),
        (2, 12),
        (1, 32),
        (2, 56),
        (SKIP, 0x18),
        (2, 4),
    ],
    &[
        (1, 8),
        (2, 14),
        (SKIP, 0x10),
        (2, 8),
        (SKIP, 0x2C),
        (2, 12),
        (1, 32),
        (2, 56),
        (SKIP, 0x18),
        (2, 4),
    ],
];
const _: () = assert!(LINKS[TEX_GEN_COUNT].field[0] == 0x34);
const _: () = assert!(LINKS[TEX_COORDS].field[0] == 0x38);
const _: () = assert!(LINKS[TEX_NUMBERS].field[0] == 0x48);
const _: () = assert!(LINKS[STAGE_INPUTS].field[0] == 0x4C);
const _: () = assert!(LINKS[STAGE_COUNT].field[0] == 0x58);

/// `J3DIndInitData`: flags and orders, three matrices of 6 floats and an exponent, scales and stages.
const INDIRECT: &Layout = &[
    (1, 0x14),
    (4, 6),
    (1, 4),
    (4, 6),
    (1, 4),
    (4, 6),
    (1, 4),
    (1, 0xD0),
];

/// `J3DMaterialBlock` or `J3DMaterialBlock_v21`.
fn materials(s: &mut Swapper, old: bool, patterns: &[Pattern]) -> Result<Materials, String> {
    let version = usize::from(old);
    let init_size = layout_size(INIT[version]);
    s.numbers(0x08, 2, 1)?;
    s.numbers(0x0C, 4, if old { 27 } else { 30 })?;
    let count = usize::from(s.u16(0x08)?);
    let entries = indexed(s, 0x10, count)?;
    table(s, 0x0C, INIT[version], entries)?;
    let init = s.place(0x0C)?;

    // An index into one of the tables, by the number of the init data.
    let index =
        |s: &Swapper, link: &Link, entry: usize, i: usize| -> Result<Option<usize>, String> {
            let at = init + entry * init_size + link.index[version] + i * link.size;
            Ok(match link.size {
                1 => Some(s.u8(at)?).filter(|v| *v != 0xFF).map(usize::from),
                _ => Some(s.u16(at)?).filter(|v| *v != NONE).map(usize::from),
            })
        };
    for (n, link) in LINKS.iter().enumerate() {
        if link.index[version] == 0 {
            continue;
        }
        let mut used = 0;
        for entry in 0..entries {
            let mut count = link.count;
            if n == TEX_COORDS {
                // The only table where the game stops at a count.
                count = match index(s, &LINKS[TEX_GEN_COUNT], entry, 0)? {
                    Some(i) => {
                        let at = s.place(LINKS[TEX_GEN_COUNT].field[version])? + i;
                        count.min(s.u8(at)?.into())
                    }
                    None => 0,
                };
            }
            for i in 0..count {
                if let Some(v) = index(s, link, entry, i)? {
                    used = used.max(v + 1);
                }
            }
        }
        table(s, link.field[version], link.record, used)?;
    }

    let name_table = s.place(0x14)?;
    let names = s.names(name_table)?;
    let fur = names
        .iter()
        .take(count)
        .any(|n| n.windows(3).any(|w| w == b"Fur"));

    let mut uses = Vec::new();
    // What a map of a material has at first, and what the archive's animations put there.
    let mut mark = |s: &Swapper, m: usize, map: usize, drawn: bool| -> Result<(), String> {
        if map >= 8 {
            return Ok(());
        }
        let entry = usize::from(s.u16(s.place(0x10)? + m * 2)?);
        let link = &LINKS[TEX_NUMBERS];
        let first = match index(s, link, entry, map)? {
            Some(i) => Some(s.u16(s.place(link.field[version])? + i * 2)?),
            None => None,
        };
        let swapped = patterns
            .iter()
            .filter(|p| usize::from(p.map) == map && names.get(m) == Some(&&p.material[..]))
            .flat_map(|p| p.textures.iter().copied());
        for texture in first.into_iter().chain(swapped).map(usize::from) {
            if texture >= uses.len() {
                uses.resize(texture + 1, [false; 2]);
            }
            uses[texture][usize::from(drawn)] = true;
        }
        Ok(())
    };
    // As in the loader: an offset right at the name table means there is no indirect data.
    let indirect = if old { 0 } else { s.place(0x18)? };
    if indirect != 0 && (indirect as u32).wrapping_sub(name_table as u32) > 4 {
        // By material, not by init data.
        s.records(indirect, INDIRECT, count)?;
        for m in 0..count {
            let at = indirect + m * layout_size(INDIRECT);
            if s.u8(at)? != 1 {
                continue;
            }
            for stage in 0..usize::from(s.u8(at + 1)?.min(3)) {
                let map = s.u8(at + 5 + stage * 4)?;
                mark(s, m, map.into(), false)?;
            }
        }
        for m in 0..count {
            let entry = usize::from(s.u16(s.place(0x10)? + m * 2)?);
            let stages = match index(s, &LINKS[STAGE_COUNT], entry, 0)? {
                Some(i) => s.u8(s.place(LINKS[STAGE_COUNT].field[version])? + i)?,
                None => 0,
            };
            for stage in 0..usize::from(stages.min(16)) {
                // Coordinate, map, color channel.
                let link = &LINKS[STAGE_INPUTS];
                if let Some(i) = index(s, link, entry, stage)? {
                    let map = s.u8(s.place(link.field[version])? + i * 4 + 1)?;
                    mark(s, m, map.into(), true)?;
                }
            }
        }
    }
    Ok(Materials { count, uses, fur })
}

/// The files next to a model that `NormalMapBase::setupTexture` takes as normal maps: a texture called `Nswap_x` stands for `x.bti`.
pub fn normal_maps(data: &[u8]) -> Vec<String> {
    const MARK: &[u8] = b"Nswap_";
    let starts = (0..data.len()).filter(|i| data[*i..].starts_with(MARK));
    let names = starts.filter_map(|at| {
        let name = &data[at + MARK.len()..];
        let end = name.iter().take(64).position(|b| *b == 0)?;
        Some(format!("{}.bti", name[..end].escape_ascii()))
    });
    names.collect()
}

/// `J3DTextureBlock`, put together anew: the structs, a record for each different texture, the names.
fn textures(path: &str, block: Block, uses: &[[bool; 2]]) -> Result<(Vec<u8>, Vec<u8>), String> {
    let s = Swapper::new(block.data);
    let count = usize::from(s.u16(0x08)?);
    let (first, name_table) = (s.place(0x0C)?, s.place(0x10)?);
    if count > MAX_TEXTURES {
        return Err(format!("{count} textures"));
    }
    let names = Swapper::new(block.data).names(name_table)?;

    let mut set = TextureSet::new();
    let mut structs = Vec::with_capacity(count);
    let mut texels = 0;
    for i in 0..count {
        let name = names.get(i).copied().unwrap_or_default();
        let failed = |e: &dyn std::fmt::Display| format!("texture {i} ({}): {e}", printable(name));
        let timg =
            Bti::parse(block.data, first.saturating_add(i * TIMG_SIZE)).map_err(|e| failed(&e))?;
        texels += u64::from(timg.source.width) * u64::from(timg.source.height);
        if texels > MAX_TEXELS {
            return Err("over 64 million texels".into());
        }
        // `NormalMapBase` looks for normal maps by this part of the name. They are offsets into its light, and `swapColorGB`
        // writes to them.
        let normals = name.windows(5).any(|w| w == b"ormal");
        let [moves, drawn] = uses.get(i).copied().unwrap_or_default();
        let options = Options {
            // The console changes normal maps itself, whatever draws them, and in one place only.
            rule: match normals {
                true => Some(Rule::Offsets),
                false if moves && !drawn => Some(Rule::OnlyOffsets),
                false => Rule::for_uses(moves, drawn),
            },
            ..Options::default()
        };
        let options = options.named(&format!("{path}:{}", printable(name)));
        let record = set
            .convert(&timg.source, &options)
            .map_err(|e| failed(&e))?;
        structs.push((timg, record));
    }

    let structs_at = 32;
    let records_at = structs_at + count * TIMG_SIZE;
    let names_at = records_at + set.records_size();
    let mut out = vec![0; structs_at];
    out[0x08..0x0A].copy_from_slice(&(count as u16).to_le_bytes());
    out[0x0C..0x10].copy_from_slice(&(structs_at as u32).to_le_bytes());
    for (i, (timg, record)) in structs.iter().enumerate() {
        let from = structs_at + i * TIMG_SIZE;
        let to = records_at + record * crate::conv::tex::record::RECORD_SIZE;
        out.extend(timg.to_bytes((to - from) as u32));
    }
    let (records, pixels) = set.finish();
    out.extend(records);
    if name_table != 0 {
        out[0x10..0x14].copy_from_slice(&(names_at as u32).to_le_bytes());
        put_names(&names, &s, name_table, &mut out)?;
    }
    Ok((out, pixels))
}

/// A `ResNTAB` with the old hashes and only the names, each once.
fn put_names(names: &[&[u8]], s: &Swapper, old: usize, out: &mut Vec<u8>) -> Result<(), String> {
    let start = out.len();
    out.extend((names.len() as u16).to_le_bytes());
    out.extend([0xFF; 2]);
    let mut at = 4 + names.len() * 4;
    let mut places: std::collections::BTreeMap<&[u8], u16> = Default::default();
    let mut text = Vec::new();
    for (i, name) in names.iter().enumerate() {
        out.extend(s.u16(old + 4 + i * 4)?.to_le_bytes());
        let place = match places.get(name) {
            Some(p) => *p,
            None => {
                let p = u16::try_from(at).map_err(|_| "the names are too long")?;
                places.insert(name, p);
                text.extend(*name);
                text.push(0);
                at += name.len() + 1;
                p
            }
        };
        out.extend(place.to_le_bytes());
    }
    out.extend(text);
    debug_assert_eq!(out.len(), start + at);
    Ok(())
}
