//! Reading `VTX1` and `SHP1`: formats, arrays, matrix groups and display lists.
//!
//! What GX does with them is in `docs/mesh-format.md`, "Decoding the source". A vertex is kept as the places of its
//! values in the file, so nothing is converted before the output format of its shape is known.

use super::swap::{u16_at, u32_at, Block};

/// GXAttr numbers.
pub const PNMTXIDX: usize = 0;
pub const POS: usize = 9;
pub const NRM: usize = 10;
pub const CLR0: usize = 11;
pub const TEX0: usize = 13;
pub const NBT: usize = 25;
const ATTR_END: u32 = 0xFF;

/// Vertices of all display lists of a model, and one for each primitive, matrix group and shape. Far above any real one;
/// lists may overlap, so the file's size is no limit.
const MAX_WORK: usize = 1 << 21;
/// GX matrix slots, and entries of one group's table.
pub const SLOTS: usize = 10;

/// Where a corner's values are, see [`Corner::at`].
pub const AT_POS: usize = 0;
pub const AT_NRM: usize = 1;
pub const AT_COLOR: usize = 4;
pub const AT_TEX: usize = 6;
const VALUES: usize = 14;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Number {
    U8,
    S8,
    U16,
    S16,
    F32,
}

impl Number {
    fn from_code(code: u32) -> Option<Self> {
        [Self::U8, Self::S8, Self::U16, Self::S16, Self::F32]
            .get(code as usize)
            .copied()
    }

    pub fn size(self) -> usize {
        match self {
            Self::U8 | Self::S8 => 1,
            Self::U16 | Self::S16 => 2,
            Self::F32 => 4,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Color {
    Rgb565,
    Rgb8,
    Rgbx8,
    Rgba4,
    Rgba6,
    Rgba8,
}

impl Color {
    fn from_code(code: u32) -> Option<Self> {
        [
            Self::Rgb565,
            Self::Rgb8,
            Self::Rgbx8,
            Self::Rgba4,
            Self::Rgba6,
            Self::Rgba8,
        ]
        .get(code as usize)
        .copied()
    }

    fn size(self) -> usize {
        match self {
            Self::Rgb565 | Self::Rgba4 => 2,
            Self::Rgb8 | Self::Rgba6 => 3,
            Self::Rgbx8 | Self::Rgba8 => 4,
        }
    }

    /// Few bits are widened by repeating them, as GX does.
    fn read(self, b: &[u8]) -> [u8; 4] {
        let x5 = |v: u32| ((v & 31) << 3 | (v & 31) >> 2) as u8;
        let x6 = |v: u32| ((v & 63) << 2 | (v & 63) >> 4) as u8;
        let x4 = |v: u32| (v & 15) as u8 * 17;
        let word = b.iter().fold(0, |w, b| w << 8 | u32::from(*b));
        match self {
            Self::Rgb565 => [x5(word >> 11), x6(word >> 5), x5(word), 255],
            Self::Rgb8 | Self::Rgbx8 => [b[0], b[1], b[2], 255],
            Self::Rgba4 => [x4(word >> 12), x4(word >> 8), x4(word >> 4), x4(word)],
            Self::Rgba6 => [x6(word >> 18), x6(word >> 12), x6(word >> 6), x6(word)],
            Self::Rgba8 => [b[0], b[1], b[2], b[3]],
        }
    }
}

/// An entry of the model's format list.
#[derive(Clone, Copy)]
struct Format {
    count: u32,
    kind: u32,
    frac: u8,
}

/// A position, normal or texture coordinate's format.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Values {
    pub number: Number,
    pub frac: u8,
    /// Values that are there; the others read as 0.
    pub count: usize,
}

#[derive(Clone, Copy)]
struct Array {
    /// In the file.
    start: usize,
    end: usize,
}

/// `VTX1`.
pub struct Vertices<'a> {
    file: &'a [u8],
    formats: [Option<Format>; 32],
    /// By GXAttr.
    arrays: [Option<Array>; 32],
}

impl<'a> Vertices<'a> {
    pub fn parse(file: &'a [u8], block: Block) -> Result<Self, String> {
        let data = block.data;
        let mut formats = [None; 32];
        let mut at = u32_at(data, 0x08)? as usize;
        loop {
            let attr = u32_at(data, at)?;
            if attr == ATTR_END {
                break;
            }
            let format = Format {
                count: u32_at(data, at + 4)?,
                kind: u32_at(data, at + 8)?,
                frac: (u32_at(data, at + 12)? >> 24) as u8,
            };
            match formats.get_mut(attr as usize) {
                Some(f @ None) => *f = Some(format),
                _ => return Err(format!("the format list has attribute {attr} twice")),
            }
            at += 16;
        }

        let mut arrays = [None; 32];
        let mut starts = Vec::new();
        let attributes = [POS, NRM, NBT].into_iter().chain(CLR0..TEX0 + 8);
        for (i, attr) in attributes.enumerate() {
            let start = u32_at(data, 0x0C + i * 4)? as usize;
            if start != 0 {
                starts.push((start, attr));
            }
        }
        for (start, attr) in &starts {
            // Up to whatever comes next. Two attributes may share an array.
            let next = starts.iter().map(|s| s.0).filter(|s| s > start).min();
            let end = next.unwrap_or(data.len()).min(data.len());
            if *start > end {
                return Err(format!(
                    "the array of attribute {attr} is outside the block"
                ));
            }
            arrays[*attr] = Some(Array {
                start: block.at + start,
                end: block.at + end,
            });
        }
        Ok(Vertices {
            file,
            formats,
            arrays,
        })
    }

    /// How an attribute that a shape uses is stored.
    fn values(&self, attr: usize) -> Result<Values, String> {
        let from = if attr == NBT { NRM } else { attr };
        let format = self.formats[from]
            .ok_or_else(|| format!("attribute {attr} is not in the format list"))?;
        let number = Number::from_code(format.kind)
            .ok_or_else(|| format!("attribute {attr} has number type {}", format.kind))?;
        let (count, frac) = match attr {
            NRM | NBT => (
                3,
                // GX has no scale for normals; the list's is ignored.
                match number {
                    Number::S8 => 6,
                    Number::S16 => 14,
                    Number::F32 => 0,
                    _ => return Err("normals are unsigned".into()),
                },
            ),
            _ if number == Number::F32 => (0, 0),
            _ => (0, format.frac),
        };
        if frac > 31 {
            return Err(format!("attribute {attr} has a scale of 2^-{frac}"));
        }
        let count = match (attr, format.count) {
            (NRM, 0) | (NBT, 0..=2) => count,
            (POS, c @ 0..=1) => 2 + c as usize,
            (TEX0.., c @ 0..=1) if attr != NBT => 1 + c as usize,
            (_, c) => return Err(format!("attribute {attr} has component count {c}")),
        };
        Ok(Values {
            number,
            frac,
            count,
        })
    }

    fn color(&self, attr: usize) -> Result<(Color, bool), String> {
        let format = self.formats[attr]
            .ok_or_else(|| format!("attribute {attr} is not in the format list"))?;
        let color = Color::from_code(format.kind)
            .ok_or_else(|| format!("attribute {attr} has color type {}", format.kind))?;
        Ok((color, format.count != 0))
    }

    /// The three values of element 0, or zeros. `MirrorCamera` reads them.
    pub fn first(&self, attr: usize) -> [f32; 3] {
        let (Some(array), Ok(values)) = (self.arrays[attr], self.values(attr)) else {
            return [0.0; 3];
        };
        if values.count * values.number.size() > array.end - array.start {
            return [0.0; 3];
        }
        let v = self.read(&values, array.start);
        if v.iter().all(|v| v.is_finite()) {
            v
        } else {
            [0.0; 3]
        }
    }

    /// The numbers as stored, before scaling. Not for `F32`.
    pub fn raw(&self, values: &Values, at: usize) -> [i32; 3] {
        let mut out = [0; 3];
        for (i, o) in out.iter_mut().enumerate().take(values.count) {
            let b = &self.file[at + i * values.number.size()..];
            *o = match values.number {
                Number::U8 => b[0].into(),
                Number::S8 => (b[0] as i8).into(),
                Number::U16 => u16::from_be_bytes([b[0], b[1]]).into(),
                Number::S16 => i16::from_be_bytes([b[0], b[1]]).into(),
                Number::F32 => 0,
            };
        }
        out
    }

    /// The numbers as GX sees them. Exact: at most 16 bits and a power of two.
    pub fn read(&self, values: &Values, at: usize) -> [f32; 3] {
        if values.number != Number::F32 {
            let unit = 1.0 / (1u32 << values.frac) as f32;
            return self.raw(values, at).map(|v| v as f32 * unit);
        }
        let mut out = [0.0; 3];
        for (i, o) in out.iter_mut().enumerate().take(values.count) {
            let b = &self.file[at + i * 4..];
            *o = f32::from_be_bytes([b[0], b[1], b[2], b[3]]);
        }
        out
    }
}

/// How a display list names an attribute.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Access {
    None,
    Direct,
    Index(usize),
}

/// One vertex of a display list.
#[derive(Clone, Copy, Default)]
pub struct Corner {
    /// `PNMTXIDX / 3`.
    pub slot: u8,
    /// Source position index. 0xFFFF for a direct position.
    pub position: u16,
    /// Places in the file: position, normal, binormal, tangent, 2 colors, 8 texture coordinates.
    pub at: [u32; VALUES],
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Primitive {
    Quads,
    Triangles,
    Strip,
    Fan,
}

pub struct Run {
    pub primitive: Primitive,
    /// Into [`Shape::corners`].
    pub first: usize,
    pub count: usize,
}

pub struct Group {
    /// Matrices it loads, by slot. 0xFFFF: still loaded from the group before.
    pub matrices: Vec<u16>,
    pub runs: std::ops::Range<usize>,
    pub corners: std::ops::Range<usize>,
}

/// One shape, decoded as far as it can be without choosing output formats.
pub struct Shape {
    pub mtx_type: u8,
    /// Bit n: the descriptor list has GXAttr n.
    pub attrs: u32,
    pub position: Values,
    /// Also for binormal and tangent.
    pub normal: Option<Values>,
    pub colors: [Option<(Color, bool)>; 2],
    pub tex: [Option<Values>; 8],
    pub groups: Vec<Group>,
    pub runs: Vec<Run>,
    pub corners: Vec<Corner>,
}

impl Shape {
    pub fn has(&self, attr: usize) -> bool {
        self.attrs >> attr & 1 != 0
    }

    pub fn color(&self, vertices: &Vertices, n: usize, corner: &Corner) -> [u8; 4] {
        let Some((color, alpha)) = self.colors[n] else {
            return [0; 4];
        };
        let at = corner.at[AT_COLOR + n] as usize;
        let mut c = color.read(&vertices.file[at..][..color.size()]);
        if !alpha {
            c[3] = 255;
        }
        c
    }
}

/// `SHP1`.
pub struct Shapes<'a> {
    block: Block<'a>,
    pub count: usize,
    work_left: usize,
}

impl<'a> Shapes<'a> {
    pub fn parse(block: Block<'a>) -> Result<Self, String> {
        Ok(Shapes {
            block,
            count: u16_at(block.data, 0x08)?.into(),
            work_left: MAX_WORK,
        })
    }

    fn work(&mut self, amount: usize) -> Result<(), String> {
        self.work_left = self
            .work_left
            .checked_sub(amount)
            .ok_or("the model has over two million vertices")?;
        Ok(())
    }

    /// Place of record `index` in the table whose offset is at `field`.
    fn record(&self, field: usize, index: usize, size: usize) -> Result<usize, String> {
        let table = u32_at(self.block.data, field)? as usize;
        index
            .checked_mul(size)
            .and_then(|n| n.checked_add(table))
            .filter(|at| *at < self.block.data.len())
            .ok_or_else(|| format!("record {index} of the table at {field:#x} is missing"))
    }

    /// Shape `number`, as the game counts them.
    pub fn read(&mut self, number: usize, vertices: &Vertices) -> Result<Shape, String> {
        self.work(1)?;
        let data = self.block.data;
        let entry = u16_at(data, self.record(0x10, number, 2)?)?;
        let init = self.record(0x0C, entry.into(), 0x28)?;
        let mtx_type = data[init];
        if mtx_type > 3 {
            return Err(format!("matrix type {mtx_type}"));
        }
        let group_count = usize::from(u16_at(data, init + 2)?);
        // The descriptor index is in bytes.
        let descriptors = self.record(0x18, u16_at(data, init + 4)?.into(), 1)?;
        let first_mtx = usize::from(u16_at(data, init + 6)?);
        let first_draw = usize::from(u16_at(data, init + 8)?);

        let access = self.descriptors(descriptors)?;
        let mut attrs = 0;
        for (attr, a) in access.iter().enumerate() {
            if *a != Access::None {
                attrs |= 1 << attr;
            }
        }
        let has = |attr: usize| access[attr] != Access::None;
        if !has(POS) {
            return Err("no positions".into());
        }
        if has(NRM) && has(NBT) {
            return Err("both a normal and a normal with tangents".into());
        }
        let values = |attr: usize| has(attr).then(|| vertices.values(attr)).transpose();
        let color = |attr: usize| has(attr).then(|| vertices.color(attr)).transpose();
        let mut tex = [None; 8];
        for (n, t) in tex.iter_mut().enumerate() {
            *t = values(TEX0 + n)?;
        }
        let mut shape = Shape {
            mtx_type,
            attrs,
            position: vertices.values(POS)?,
            normal: values(if has(NBT) { NBT } else { NRM })?,
            colors: [color(CLR0)?, color(CLR0 + 1)?],
            tex,
            groups: Vec::new(),
            runs: Vec::new(),
            corners: Vec::new(),
        };
        let reader = Reader::new(&shape, &access, vertices)?;
        for g in 0..group_count {
            let group = self
                .group(&mut shape, &reader, first_mtx + g, first_draw + g)
                .map_err(|e| format!("matrix group {g}: {e}"))?;
            shape.groups.push(group);
        }
        Ok(shape)
    }

    fn descriptors(&self, mut at: usize) -> Result<[Access; 32], String> {
        let mut access = [Access::None; 32];
        let mut seen = 0u32;
        loop {
            let attr = u32_at(self.block.data, at)?;
            if attr == ATTR_END {
                return Ok(access);
            }
            let kind = match u32_at(self.block.data, at + 4)? {
                0 => Access::None,
                1 => Access::Direct,
                2 => Access::Index(1),
                3 => Access::Index(2),
                k => return Err(format!("attribute {attr} has descriptor {k}")),
            };
            let known = attr <= 20 || attr as usize == NBT;
            if !known || seen >> attr & 1 != 0 {
                return Err(format!("attribute {attr} is unknown or there twice"));
            }
            // Matrix numbers are always one byte in the list.
            if attr < POS as u32 && matches!(kind, Access::Index(_)) {
                return Err(format!("matrix number {attr} is indexed"));
            }
            seen |= 1 << attr;
            access[attr as usize] = kind;
            at += 8;
        }
    }

    fn group(
        &mut self,
        shape: &mut Shape,
        reader: &Reader,
        mtx: usize,
        draw: usize,
    ) -> Result<Group, String> {
        self.work(1)?;
        let data = self.block.data;
        let at = self.record(0x24, mtx, 8)?;
        let use_mtx = u16_at(data, at)?;
        let count = usize::from(u16_at(data, at + 2)?);
        let first = u32_at(data, at + 4)? as usize;
        let matrices = if shape.mtx_type != 3 {
            vec![use_mtx]
        } else if count > SLOTS {
            return Err(format!("{count} matrices"));
        } else {
            (0..count)
                .map(|i| u16_at(data, self.record(0x1C, first.saturating_add(i), 2)?))
                .collect::<Result<_, _>>()?
        };

        let at = self.record(0x28, draw, 8)?;
        let size = u32_at(data, at)? as usize;
        let place = u32_at(data, at + 4)? as usize;
        let start = (u32_at(data, 0x20)? as usize).saturating_add(place);
        let list = start
            .checked_add(size)
            .and_then(|end| data.get(start..end))
            .ok_or("its display list is outside the block")?;

        let (first_run, first_corner) = (shape.runs.len(), shape.corners.len());
        let mut p = 0;
        while p < list.len() && list[p] != 0 {
            // The low three bits choose a vertex format, and J3D only sets number 0.
            let primitive = match list[p] {
                0x80 => Primitive::Quads,
                0x90 => Primitive::Triangles,
                0x98 => Primitive::Strip,
                0xA0 => Primitive::Fan,
                c => return Err(format!("command {c:#04x} in a display list")),
            };
            let count = usize::from(u16_at(list, p + 1)?);
            let bytes = count * reader.stride;
            let corners = (p + 3)
                .checked_add(bytes)
                .and_then(|end| list.get(p + 3..end))
                .ok_or("a primitive is cut short")?;
            self.work(1 + count)?;
            let first = shape.corners.len();
            let base = self.block.at + start + p + 3;
            for (i, c) in corners.chunks_exact(reader.stride).enumerate() {
                let corner = reader.corner(c, base + i * reader.stride)?;
                shape.corners.extend(corner);
            }
            shape.runs.push(Run {
                primitive,
                first,
                count: shape.corners.len() - first,
            });
            p += 3 + bytes;
        }
        self.work((list.len() - p) / 32)?;
        if list[p..].iter().any(|b| *b != 0) {
            return Err("a display list goes on after a zero".into());
        }
        Ok(Group {
            matrices,
            runs: first_run..shape.runs.len(),
            corners: first_corner..shape.corners.len(),
        })
    }
}

/// What to read for one place in a [`Corner`].
struct Field {
    /// In the display-list vertex.
    offset: usize,
    /// 0: the value itself. Else bytes of the index.
    index: usize,
    array: Array,
    stride: usize,
    /// Into the array's element.
    part: usize,
    size: usize,
    target: usize,
}

/// Reads the vertices of one shape's display lists.
struct Reader {
    stride: usize,
    skinned: bool,
    /// Places of `TEXnMTXIDX`.
    tex_mtx: Vec<usize>,
    fields: Vec<Field>,
}

impl Reader {
    /// The attributes of a vertex always come in GXAttr order, whatever the order of the descriptor list.
    fn new(shape: &Shape, access: &[Access; 32], vertices: &Vertices) -> Result<Self, String> {
        let mut stride = 0;
        let mut tex_mtx = Vec::new();
        for (attr, a) in access.iter().enumerate().take(POS) {
            if *a != Access::None {
                if attr != PNMTXIDX {
                    tex_mtx.push(stride);
                }
                stride += 1;
            }
        }
        let mut fields = Vec::new();
        let order = [POS, NRM, NBT].into_iter().chain(CLR0..TEX0 + 8);
        for attr in order {
            if access[attr] == Access::None {
                continue;
            }
            // Bytes in an array element as J3D sets it up, and bytes read.
            let (element, size, target) = match attr {
                CLR0 | 12 => {
                    let color = shape.colors[attr - CLR0].map(|c| c.0);
                    let size = color.map_or(4, Color::size);
                    (4, size, AT_COLOR + attr - CLR0)
                }
                _ => {
                    let v = match attr {
                        POS => shape.position,
                        NRM | NBT => shape.normal.ok_or("no normal")?,
                        _ => shape.tex[attr - TEX0].ok_or("no coordinate")?,
                    };
                    let full = if (POS..=NRM).contains(&attr) || attr == NBT {
                        3
                    } else {
                        2
                    };
                    // J3D only tells f32 from the rest.
                    let element = if v.number == Number::F32 { 4 } else { 2 } * full;
                    let target = match attr {
                        POS => AT_POS,
                        NRM | NBT => AT_NRM,
                        _ => AT_TEX + attr - TEX0,
                    };
                    (element, v.count * v.number.size(), target)
                }
            };
            let parts = if attr == NBT { 3 } else { 1 };
            let three = attr == NBT && vertices.formats[NRM].is_some_and(|f| f.count == 2);
            for part in 0..parts {
                let (offset, index, array) = match access[attr] {
                    Access::Index(bytes) => {
                        let array = vertices.arrays[attr]
                            .ok_or_else(|| format!("attribute {attr} has no array"))?;
                        let nth = if three { part } else { 0 };
                        (stride + nth * bytes, bytes, array)
                    }
                    _ => (stride + part * size, 0, Array { start: 0, end: 0 }),
                };
                fields.push(Field {
                    offset,
                    index,
                    array,
                    stride: element * parts,
                    part: part * size,
                    size,
                    target: target + part,
                });
            }
            stride += match access[attr] {
                Access::Index(bytes) if three => bytes * 3,
                Access::Index(bytes) => bytes,
                _ => size * parts,
            };
        }
        Ok(Reader {
            stride,
            skinned: access[PNMTXIDX] != Access::None,
            tex_mtx,
            fields,
        })
    }

    /// `at` is where `bytes` lies in the file. None for a vertex whose position index is the highest there is, 0xFF or
    /// 0xFFFF: GX leaves it out, and the primitive goes on with the next one as if it weren't there. In the other
    /// attributes these are indices like any other.
    fn corner(&self, bytes: &[u8], at: usize) -> Result<Option<Corner>, String> {
        let mut corner = Corner {
            position: 0xFFFF,
            ..Corner::default()
        };
        if self.skinned {
            let m = bytes[0];
            if m % 3 != 0 || usize::from(m / 3) >= SLOTS {
                return Err(format!("a vertex names matrix {m}"));
            }
            corner.slot = m / 3;
        }
        for t in &self.tex_mtx {
            // The game only ever derives these from the position's matrix.
            let same = |base: u8| bytes[0].checked_add(base) == Some(bytes[*t]);
            if !self.skinned || !(same(0) || same(30)) {
                return Err("a texture matrix differs from the position's".into());
            }
        }
        for f in &self.fields {
            let place = if f.index == 0 {
                at + f.offset
            } else {
                let i = match f.index {
                    1 => bytes[f.offset].into(),
                    _ => usize::from(bytes[f.offset]) << 8 | usize::from(bytes[f.offset + 1]),
                };
                if f.target == AT_POS && i == (1 << (f.index * 8)) - 1 {
                    return Ok(None);
                }
                let place = f.array.start + i * f.stride + f.part;
                if place + f.size > f.array.end {
                    return Err(format!("index {i} is outside its array"));
                }
                if f.target == AT_POS {
                    corner.position = i as u16;
                }
                place
            };
            corner.at[f.target] = place as u32;
        }
        Ok(Some(corner))
    }
}
