//! Made-up models, and two slow decoders to compare: one reads the model as GX would, the other the converted mesh as
//! the NV2A would. The first shares no code with the converter.

use super::mesh::Mesh;

pub struct Random(pub u32);

impl Random {
    pub fn next(&mut self, below: u32) -> u32 {
        self.0 = self.0.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
        ((u64::from(self.0) * u64::from(below)) >> 32) as u32
    }

    /// -1 to 1.
    pub fn unit(&mut self) -> f32 {
        self.next(20_001) as f32 / 10_000.0 - 1.0
    }
}

pub const S16: u32 = 3;
pub const F32: u32 = 4;
pub const NONE: u32 = 0;
pub const DIRECT: u32 = 1;
pub const INDEX8: u32 = 2;
pub const INDEX16: u32 = 3;

/// One attribute of a made-up model.
#[derive(Clone, Copy)]
pub struct Attribute {
    pub attr: u32,
    pub access: u32,
    pub count: u32,
    pub kind: u32,
    pub frac: u8,
    /// Biggest coordinate; for normals, their length.
    pub size: f32,
}

pub fn attribute(attr: u32, access: u32, count: u32, kind: u32, frac: u8, size: f32) -> Attribute {
    Attribute {
        attr,
        access,
        count,
        kind,
        frac,
        size,
    }
}

/// One vertex: matrix slot, and which element of every array.
pub type Vertex = (u8, u16);

#[derive(Clone, Default)]
pub struct Group {
    pub use_matrix: u16,
    pub table: Vec<u16>,
    /// GX command and vertices.
    pub primitives: Vec<(u8, Vec<Vertex>)>,
}

#[derive(Clone, Default)]
pub struct ShapeSpec {
    pub mtx_type: u8,
    pub skinned: bool,
    /// Texture coordinate whose matrix index the lists carry, and what is added to it.
    pub tex_matrix: Option<(u32, u8)>,
    /// Attributes left out of this shape.
    pub without: Vec<u32>,
    pub groups: Vec<Group>,
}

#[derive(Clone)]
pub struct Spec {
    pub attributes: Vec<Attribute>,
    /// Elements in every array.
    pub elements: u16,
    pub joints: u16,
    pub envelopes: u16,
    pub shapes: Vec<ShapeSpec>,
    pub material: &'static str,
    pub kind: &'static [u8; 8],
    pub seed: u32,
}

pub fn spec(attributes: Vec<Attribute>) -> Spec {
    Spec {
        attributes,
        elements: 60,
        joints: 24,
        envelopes: 5,
        shapes: Vec::new(),
        material: "Body",
        kind: b"J3D2bdl4",
        seed: 1,
    }
}

/// Strips, fans, quads and lists over random vertices, in groups that pass matrices on to each other.
pub fn random_shape(
    r: &mut Random,
    elements: u16,
    matrices: u16,
    mtx_type: u8,
    skinned: bool,
) -> ShapeSpec {
    let mut loaded = [false; 10];
    let mut groups = Vec::new();
    for g in 0..1 + r.next(6) {
        let mut group = Group {
            use_matrix: r.next(matrices.into()) as u16,
            ..Group::default()
        };
        if mtx_type == 3 {
            let count = 1 + r.next(10) as usize;
            for loaded in loaded.iter_mut().take(count) {
                let keep = g > 0 && r.next(3) == 0;
                group.table.push(if keep {
                    0xFFFF
                } else {
                    r.next(matrices.into()) as u16
                });
                *loaded |= !keep;
            }
            if !loaded[0] {
                group.table[0] = 0;
                loaded[0] = true;
            }
        } else {
            loaded[0] = true;
        }
        let slots: Vec<u8> = (0..10).filter(|s| loaded[usize::from(*s)]).collect();
        for _ in 0..1 + r.next(5) {
            let command = [0x80, 0x90, 0x98, 0xA0][r.next(4) as usize];
            let long = if r.next(3) == 0 { 40 } else { 9 };
            let vertices = (0..r.next(long)).map(|_| {
                let slot = slots[r.next(slots.len() as u32) as usize];
                (
                    if skinned { slot } else { 0 },
                    r.next(elements.into()) as u16,
                )
            });
            group.primitives.push((command, vertices.collect()));
        }
        groups.push(group);
    }
    ShapeSpec {
        mtx_type,
        skinned,
        groups,
        ..ShapeSpec::default()
    }
}

fn put(out: &mut Vec<u8>, size: usize, v: u32) {
    out.extend(&v.to_be_bytes()[4 - size..]);
}

pub fn pad(out: &mut Vec<u8>) {
    // What the real files are padded with.
    for i in 0..out.len().next_multiple_of(32) - out.len() {
        out.push(b"This is padding data to alignme"[i]);
    }
}

/// A block of 32-bit header fields after the first word, and tables whose offsets go into the header.
pub struct BlockMaker {
    pub data: Vec<u8>,
}

impl BlockMaker {
    pub fn new(tag: &[u8; 4], header: usize) -> Self {
        let mut data = tag.to_vec();
        data.resize(header, 0);
        BlockMaker { data }
    }

    pub fn set(&mut self, at: usize, size: usize, v: u32) {
        self.data[at..at + size].copy_from_slice(&v.to_be_bytes()[4 - size..]);
    }

    pub fn table(&mut self, field: usize, bytes: &[u8]) {
        while self.data.len() % 4 != 0 {
            self.data.push(b'P');
        }
        self.set(field, 4, self.data.len() as u32);
        self.data.extend(bytes);
    }

    pub fn finish(mut self) -> Vec<u8> {
        pad(&mut self.data);
        self.set(4, 4, self.data.len() as u32);
        self.data
    }
}

pub fn file(kind: &[u8; 8], blocks: &[Vec<u8>]) -> Vec<u8> {
    let mut out = kind.to_vec();
    let size = 32 + blocks.iter().map(Vec::len).sum::<usize>();
    put(&mut out, 4, size as u32);
    put(&mut out, 4, blocks.len() as u32);
    out.extend([0xFF; 16]);
    blocks.iter().for_each(|b| out.extend(b));
    out
}

pub fn name_table(names: &[&str]) -> Vec<u8> {
    let mut out = Vec::new();
    put(&mut out, 2, names.len() as u32);
    put(&mut out, 2, 0xFFFF);
    let mut at = 4 + names.len() * 4;
    for n in names {
        let hash = n.bytes().fold(0u32, |h, b| (h * 3 + u32::from(b)) & 0xFFFF);
        put(&mut out, 2, hash);
        put(&mut out, 2, at as u32);
        at += n.len() + 1;
    }
    for n in names {
        out.extend(n.bytes());
        out.push(0);
    }
    out
}

fn floats(out: &mut Vec<u8>, values: impl IntoIterator<Item = f32>) {
    values.into_iter().for_each(|v| put(out, 4, v.to_bits()));
}

impl Attribute {
    /// One element as GX reads it.
    fn element(&self, r: &mut Random) -> Vec<u8> {
        if matches!(self.attr, 11 | 12) {
            let bytes = [2, 3, 4, 2, 3, 4][self.kind as usize];
            return (0..bytes).map(|_| r.next(256) as u8).collect();
        }
        let vectors = if self.attr == 25 { 3 } else { 1 };
        let mut out = Vec::new();
        for _ in 0..vectors {
            let mut v = [r.unit(), r.unit(), r.unit()];
            let mut count = 3;
            let mut frac = self.frac;
            if matches!(self.attr, 10 | 25) {
                let length = v.map(|c| c * c).iter().sum::<f32>().sqrt().max(0.01);
                v = v.map(|c| c / length);
                frac = if self.kind == 1 { 6 } else { 14 };
            } else if self.attr == 9 {
                count = 2 + self.count as usize;
            } else {
                count = 1 + self.count as usize;
            }
            for c in &v[..count] {
                let c = c * self.size;
                let scaled = (c * (1u64 << frac) as f32) as i32;
                match self.kind {
                    0 => put(&mut out, 1, scaled.unsigned_abs().min(255)),
                    1 => put(&mut out, 1, scaled.clamp(-128, 127) as u32 & 0xFF),
                    2 => put(&mut out, 2, scaled.unsigned_abs().min(65535)),
                    3 => put(&mut out, 2, scaled.clamp(-32768, 32767) as u32 & 0xFFFF),
                    _ => floats(&mut out, [c]),
                }
            }
        }
        out
    }

    fn stride(&self) -> usize {
        let number = if self.kind == F32 { 4 } else { 2 };
        match self.attr {
            9 | 10 => number * 3,
            25 => number * 9,
            11 | 12 => 4,
            _ => number * 2,
        }
    }
}

pub fn build(spec: &Spec) -> Vec<u8> {
    let mut r = Random(spec.seed);
    let elements: Vec<Vec<Vec<u8>>> = spec
        .attributes
        .iter()
        .map(|a| (0..spec.elements).map(|_| a.element(&mut r)).collect())
        .collect();

    let mut vtx = BlockMaker::new(b"VTX1", 0x40);
    let mut formats = Vec::new();
    for a in &spec.attributes {
        // The normals with tangents are listed as normals.
        put(&mut formats, 4, if a.attr == 25 { 10 } else { a.attr });
        put(&mut formats, 4, a.count);
        put(&mut formats, 4, a.kind);
        formats.extend([a.frac, 0xFF, 0xFF, 0xFF]);
    }
    put(&mut formats, 4, 0xFF);
    formats.extend([0; 12]);
    vtx.table(0x08, &formats);
    for (a, e) in spec.attributes.iter().zip(&elements) {
        if a.access != DIRECT {
            let mut array = Vec::new();
            for e in e {
                array.extend(e);
                array.resize(array.len() + a.stride() - e.len(), 0xCC);
            }
            pad(&mut array);
            let field = match a.attr {
                9 => 0,
                10 => 1,
                25 => 2,
                n => n as usize - 8,
            };
            vtx.table(0x0C + field * 4, &array);
        }
    }

    let mut shp = BlockMaker::new(b"SHP1", 0x2C);
    let count = spec.shapes.len();
    shp.set(8, 2, count as u32);
    let (mut inits, mut indices, mut descriptors) = (Vec::new(), Vec::new(), Vec::new());
    let (mut tables, mut lists) = (Vec::new(), Vec::new());
    let (mut groups, mut draws) = (Vec::new(), Vec::new());
    // Stored back to front, so that the index table matters.
    for shape in spec.shapes.iter().rev() {
        put(&mut inits, 1, shape.mtx_type.into());
        inits.push(0xFF);
        put(&mut inits, 2, shape.groups.len() as u32);
        put(&mut inits, 2, descriptors.len() as u32);
        put(&mut inits, 2, groups.len() as u32 / 8);
        put(&mut inits, 2, draws.len() as u32 / 8);
        inits.extend([0xFF; 2]);
        floats(&mut inits, [1.0; 7]);

        let used = || {
            let all = spec.attributes.iter().zip(&elements);
            all.filter(|(a, _)| !shape.without.contains(&a.attr))
        };
        if shape.skinned {
            put(&mut descriptors, 4, 0);
            put(&mut descriptors, 4, DIRECT);
        }
        if let Some((t, _)) = shape.tex_matrix {
            put(&mut descriptors, 4, 1 + t);
            put(&mut descriptors, 4, DIRECT);
        }
        for a in &spec.attributes {
            let left_out = shape.without.contains(&a.attr);
            put(&mut descriptors, 4, a.attr);
            put(&mut descriptors, 4, if left_out { NONE } else { a.access });
        }
        put(&mut descriptors, 4, 0xFF);
        put(&mut descriptors, 4, 0);

        for group in &shape.groups {
            put(&mut groups, 2, group.use_matrix.into());
            put(&mut groups, 2, group.table.len() as u32);
            put(&mut groups, 4, tables.len() as u32 / 2);
            group
                .table
                .iter()
                .for_each(|m| put(&mut tables, 2, (*m).into()));
            let start = lists.len();
            for (command, vertices) in &group.primitives {
                lists.push(*command);
                put(&mut lists, 2, vertices.len() as u32);
                for (slot, element) in vertices {
                    if shape.skinned {
                        lists.push(slot * 3);
                    }
                    if let Some((_, base)) = shape.tex_matrix {
                        lists.push(slot * 3 + base);
                    }
                    let mut order: Vec<_> = used().collect();
                    order.sort_by_key(|(a, _)| if a.attr == 25 { 10 } else { a.attr });
                    for (a, e) in order {
                        let parts = if a.attr == 25 && a.count == 2 { 3 } else { 1 };
                        match a.access {
                            DIRECT => lists.extend(&e[usize::from(*element)]),
                            INDEX8 => (0..parts).for_each(|_| lists.push(*element as u8)),
                            // Tangents from other elements than the normal.
                            _ => (0..parts).for_each(|p| {
                                let i = (u32::from(*element) + p) % u32::from(spec.elements);
                                put(&mut lists, 2, i);
                            }),
                        }
                    }
                }
            }
            lists.resize(lists.len().next_multiple_of(32), 0);
            put(&mut draws, 4, (lists.len() - start) as u32);
            put(&mut draws, 4, start as u32);
        }
    }
    (0..count).for_each(|n| put(&mut indices, 2, (count - 1 - n) as u32));
    shp.table(0x0C, &inits);
    shp.table(0x10, &indices);
    shp.table(0x18, &descriptors);
    shp.table(0x1C, &tables);
    pad(&mut shp.data);
    shp.table(0x20, &lists);
    shp.table(0x24, &groups);
    shp.table(0x28, &draws);

    let mut inf = BlockMaker::new(b"INF1", 0x18);
    inf.set(8, 2, 2);
    inf.set(0x0C, 4, 3);
    inf.set(0x10, 4, spec.elements.into());
    let mut nodes = vec![0x10, 0, 1, 0, 0x11, 0];
    for n in 0..count as u32 {
        nodes.extend([0x12, n]);
    }
    nodes.extend([2, 0, 0, 0]);
    let mut hierarchy = Vec::new();
    nodes.iter().for_each(|n| put(&mut hierarchy, 2, *n));
    inf.table(0x14, &hierarchy);

    let mut blocks = vec![inf.finish(), vtx.finish()];
    blocks.push(envelope_block(spec, &mut r));
    blocks.push(draw_block(spec));
    blocks.push(joint_block(spec, &mut r));
    blocks.push(shp.finish());
    blocks.push(material_block(spec, &mut r));
    if &spec.kind[4..7] == b"bdl" {
        let mut mdl = BlockMaker::new(b"MDL3", 0x40);
        mdl.table(0x0C, &[0x61; 300]);
        blocks.push(mdl.finish());
    }
    blocks.push(texture_block(&["skin", "wave", "skin_copy", "bodyNormal"]));
    file(spec.kind, &blocks)
}

fn envelope_block(spec: &Spec, r: &mut Random) -> Vec<u8> {
    let mut evp = BlockMaker::new(b"EVP1", 0x1C);
    evp.set(8, 2, spec.envelopes.into());
    if spec.envelopes > 0 {
        let (mut indices, mut weights) = (Vec::new(), Vec::new());
        let sizes: Vec<u8> = (0..spec.envelopes).map(|i| 1 + (i % 3) as u8).collect();
        for _ in 0..sizes.iter().map(|s| u32::from(*s)).sum() {
            put(&mut indices, 2, r.next(spec.joints.into()));
            floats(&mut weights, [r.unit()]);
        }
        let mut inverse = Vec::new();
        floats(
            &mut inverse,
            (0..spec.joints * 12).map(|i| f32::from(i) * 0.25),
        );
        evp.table(0x0C, &sizes);
        evp.table(0x10, &indices);
        evp.table(0x14, &weights);
        evp.table(0x18, &inverse);
    }
    evp.finish()
}

fn draw_block(spec: &Spec) -> Vec<u8> {
    let mut drw = BlockMaker::new(b"DRW1", 0x14);
    drw.set(8, 2, u32::from(spec.joints + spec.envelopes * 2));
    let (mut flags, mut indices) = (Vec::new(), Vec::new());
    for i in 0..spec.joints {
        flags.push(0);
        put(&mut indices, 2, i.into());
    }
    for i in 0..spec.envelopes * 2 {
        flags.push(1);
        put(&mut indices, 2, (i % spec.envelopes).into());
    }
    drw.table(0x0C, &flags);
    drw.table(0x10, &indices);
    drw.finish()
}

fn joint_block(spec: &Spec, r: &mut Random) -> Vec<u8> {
    let mut jnt = BlockMaker::new(b"JNT1", 0x18);
    jnt.set(8, 2, spec.joints.into());
    let (mut joints, mut indices) = (Vec::new(), Vec::new());
    for i in 0..spec.joints {
        put(&mut joints, 2, 1);
        joints.extend([0, 0xFF]);
        floats(&mut joints, [1.0, 2.0, 3.0]);
        (0..3).for_each(|_| put(&mut joints, 2, r.next(65536)));
        put(&mut joints, 2, 0xFFFF);
        floats(&mut joints, (0..10).map(|n| n as f32 + f32::from(i)));
        put(&mut indices, 2, i.into());
    }
    jnt.table(0x0C, &joints);
    jnt.table(0x10, &indices);
    jnt.table(0x14, &name_table(&vec!["joint"; spec.joints.into()]));
    jnt.finish()
}

/// One material that uses every table. Its second texture is used by an indirect stage.
fn material_block(spec: &Spec, r: &mut Random) -> Vec<u8> {
    let old = &spec.kind[4..] == b"bmd2";
    let mut mat = BlockMaker::new(if old { b"MAT2" } else { b"MAT3" }, 0x84);
    mat.set(8, 2, 1);
    // Per table: header field, place in the init data, index size, entries, bytes per record. 0: not in this version.
    type Row = ([usize; 2], [usize; 2], usize, usize, usize);
    let rows: [Row; 23] = [
        ([0x1C, 0x18], [1, 1], 1, 1, 4),
        ([0x20, 0x1C], [8, 8], 2, 2, 4),
        ([0x24, 0x20], [2, 2], 1, 1, 1),
        ([0x28, 0x24], [0x0C, 0x0C], 2, 4, 8),
        ([0x2C, 0], [0x14, 0], 2, 2, 4),
        ([0x34, 0x28], [3, 3], 1, 1, 1),
        ([0x38, 0x2C], [0x28, 0x14], 2, 3, 4),
        ([0x40, 0x34], [0x48, 0x34], 2, 8, 0x64),
        ([0x48, 0x3C], [0x84, 0x70], 2, 8, 2),
        ([0x4C, 0x40], [0xBC, 0xA8], 2, 16, 4),
        ([0x50, 0x44], [0xDC, 0xC8], 2, 4, 8),
        ([0x54, 0x48], [0x94, 0x80], 2, 4, 4),
        ([0x58, 0x4C], [4, 4], 1, 1, 1),
        ([0x5C, 0x50], [0xE4, 0xD0], 2, 16, 20),
        ([0x60, 0x54], [0x104, 0xF0], 2, 16, 4),
        ([0x64, 0x58], [0x124, 0x110], 2, 4, 4),
        ([0x68, 0x5C], [0x144, 0x130], 2, 1, 0x2C),
        ([0x6C, 0x60], [0x146, 0x132], 2, 1, 8),
        ([0x70, 0x64], [0x148, 0x134], 2, 1, 4),
        ([0x74, 0x68], [6, 6], 1, 1, 4),
        ([0x78, 0x6C], [5, 5], 1, 1, 1),
        ([0x7C, 0x70], [7, 7], 1, 1, 1),
        ([0x80, 0x74], [0x14A, 0x136], 2, 1, 16),
    ];
    let v = usize::from(old);
    let mut init = vec![0xFF; if old { 0x138 } else { 0x14C }];
    init[0] = 1;
    for (_, index, size, entries, _) in &rows {
        for i in 0..*entries {
            if index[v] != 0 {
                let at = index[v] + i * size;
                init[at..at + size].copy_from_slice(&(i as u32).to_be_bytes()[4 - size..]);
            }
        }
    }
    mat.table(0x0C, &init);
    mat.table(0x10, &[0, 0]);
    mat.table(0x14, &name_table(&[spec.material]));
    if !old {
        let mut ind = vec![0; 0x138];
        // One stage, which reads map 1.
        ind[..8].copy_from_slice(&[1, 1, 0, 0, 0, 1, 0, 0]);
        ind[0x14..0x18].copy_from_slice(&0.5f32.to_be_bytes());
        mat.table(0x18, &ind);
    }
    for (field, _, _, entries, bytes) in &rows {
        if field[v] == 0 {
            continue;
        }
        let mut data: Vec<u8> = (0..entries * bytes).map(|_| r.next(256) as u8).collect();
        match field[0] {
            0x34 => data = vec![3],
            0x48 => data = (0..8).flat_map(|n: u16| (n % 4).to_be_bytes()).collect(),
            _ => {}
        }
        mat.table(field[v], &data);
    }
    mat.finish()
}

/// 16x16 I8 textures. The first and third share an image.
pub fn texture_block(names: &[&str]) -> Vec<u8> {
    let mut tex = BlockMaker::new(b"TEX1", 0x20);
    tex.set(8, 2, names.len() as u32);
    let mut structs = Vec::new();
    for i in 0..names.len() {
        let image = names.len() * 32 + if i == 2 { 0 } else { i } * 256 - i * 32;
        structs.extend([1, 1, 0, 16, 0, 16, 1, 1]);
        structs.extend([0; 8]);
        structs.extend([0, 0, 0, 0, 1, 1, 0, 0, 1, 0, 0, 0]);
        put(&mut structs, 4, image as u32);
    }
    tex.table(0x0C, &structs);
    for i in 0..names.len() {
        // Smooth, so that a lossy format is good enough where it is allowed.
        tex.data
            .extend((0..=255u32).map(|p| (p / 32 + p % 8 * 4 + i as u32 * 40) as u8));
    }
    tex.table(0x10, &name_table(names));
    tex.finish()
}

/// What a corner looks like. Absent attributes are zeros.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Seen {
    pub matrix: u16,
    pub position: [f32; 3],
    /// Normal, binormal, tangent.
    pub normals: [[f32; 3]; 3],
    pub colors: [[u8; 4]; 2],
    pub tex: [[f32; 2]; 8],
}

pub type Triangle = [Seen; 3];

/// Not a line or a point, whatever the other attributes say.
fn visible(t: &Triangle) -> bool {
    let place = |s: &Seen| (s.matrix, s.position.map(f32::to_bits));
    place(&t[0]) != place(&t[1]) && place(&t[1]) != place(&t[2]) && place(&t[0]) != place(&t[2])
}

fn be(b: &[u8], at: usize, size: usize) -> usize {
    b[at..at + size]
        .iter()
        .fold(0, |v, b| v << 8 | usize::from(*b))
}

/// The triangles of each shape as GX draws them, straight from the source file.
pub fn decode_source(file: &[u8]) -> Vec<Vec<Triangle>> {
    let mut blocks = std::collections::BTreeMap::new();
    let mut at = 32;
    for _ in 0..be(file, 12, 4) {
        blocks.insert(file[at..at + 4].to_vec(), &file[at..]);
        at += be(file, at + 4, 4);
    }
    let (vtx, shp) = (blocks[&b"VTX1"[..]], blocks[&b"SHP1"[..]]);

    // (count, type, frac) by attribute
    let mut formats = std::collections::BTreeMap::new();
    let mut at = be(vtx, 8, 4);
    while be(vtx, at, 4) != 0xFF {
        let format = (be(vtx, at + 4, 4), be(vtx, at + 8, 4), vtx[at + 12]);
        formats.insert(be(vtx, at, 4), format);
        at += 16;
    }

    let number = |b: &[u8], at: usize, kind: usize, frac: u8| -> f32 {
        let v = match kind {
            0 => f32::from(b[at]),
            1 => f32::from(b[at] as i8),
            2 => be(b, at, 2) as f32,
            3 => f32::from(be(b, at, 2) as u16 as i16),
            _ => return f32::from_bits(be(b, at, 4) as u32),
        };
        v / 2f32.powi(frac.into())
    };
    let widen = |v: usize, bits: usize| {
        let v = v & ((1 << bits) - 1);
        let mut wide = v;
        let mut have = bits;
        while have < 8 {
            wide = wide << bits | v;
            have += bits;
        }
        (wide >> (have - 8)) as u8
    };

    let table = |field: usize| be(shp, field, 4);
    let mut shapes = Vec::new();
    for n in 0..be(shp, 8, 2) {
        let init = table(0x0C) + be(shp, table(0x10) + n * 2, 2) * 0x28;
        let mut attributes = std::collections::BTreeMap::new();
        let mut at = table(0x18) + be(shp, init + 4, 2);
        while be(shp, at, 4) != 0xFF {
            let attr = be(shp, at, 4);
            if be(shp, at + 4, 4) != 0 {
                // The normal with tangents comes where the normal does.
                let order = if attr == 25 { 10 } else { attr };
                attributes.insert(order, (attr, be(shp, at + 4, 4)));
            }
            at += 8;
        }
        let mut slots = [0xFFFF; 10];
        let mut triangles = Vec::new();
        for g in 0..be(shp, init + 2, 2) {
            let m = table(0x24) + (be(shp, init + 6, 2) + g) * 8;
            if shp[init] == 3 {
                for (i, slot) in slots.iter_mut().enumerate().take(be(shp, m + 2, 2)) {
                    let v = be(shp, table(0x1C) + (be(shp, m + 4, 4) + i) * 2, 2);
                    if v != 0xFFFF {
                        *slot = v;
                    }
                }
            } else {
                slots[0] = be(shp, m, 2);
            }
            let d = table(0x28) + (be(shp, init + 8, 2) + g) * 8;
            let mut p = table(0x20) + be(shp, d + 4, 4);
            let end = p + be(shp, d, 4);
            while p < end && shp[p] != 0 {
                let command = shp[p];
                let count = be(shp, p + 1, 2);
                p += 3;
                let mut corners = Vec::new();
                for _ in 0..count {
                    let mut seen = Seen {
                        matrix: slots[0] as u16,
                        ..Seen::default()
                    };
                    let mut left_out = false;
                    for (attr, access) in attributes.values() {
                        if *attr < 9 {
                            if *attr == 0 {
                                seen.matrix = slots[usize::from(shp[p]) / 3] as u16;
                            }
                            p += 1;
                            continue;
                        }
                        if *attr == 9 && *access > 1 {
                            let size = access - 1;
                            left_out = shp[p..p + size].iter().all(|b| *b == 0xFF);
                            if left_out {
                                p += size;
                                continue;
                            }
                        }
                        let listed = if *attr == 25 { 10 } else { *attr };
                        let (parts, kind, frac) = formats[&listed];
                        let float = if kind == 4 { 4 } else { 2 };
                        let field = 0x0C
                            + 4 * match attr {
                                9 => 0,
                                10 => 1,
                                25 => 2,
                                n => n - 8,
                            };
                        let base = be(vtx, field, 4);
                        // Where element data comes from: the list, or an array with J3D's stride.
                        let mut take = |bytes: usize, stride: usize| {
                            let direct = *access == 1;
                            let size = if direct { bytes } else { access - 1 };
                            let from = p;
                            p += size;
                            if direct {
                                &shp[from..]
                            } else {
                                &vtx[base + be(shp, from, size) * stride..]
                            }
                        };
                        let size = [1, 1, 2, 2, 4].get(kind).copied().unwrap_or(0);
                        match attr {
                            9 => {
                                let e = take(size * (2 + parts), float * 3);
                                for i in 0..2 + parts {
                                    seen.position[i] = number(e, i * size, kind, frac);
                                }
                            }
                            10 | 25 => {
                                let frac = [0, 6, 0, 14, 0][kind];
                                let vectors = if *attr == 25 { 3 } else { 1 };
                                let mut e = &[][..];
                                for v in 0..vectors {
                                    if v == 0 || (parts == 2 && *access != 1) {
                                        e = take(size * 3 * vectors, float * 3 * vectors);
                                    }
                                    for i in 0..3 {
                                        seen.normals[v][i] =
                                            number(e, (v * 3 + i) * size, kind, frac);
                                    }
                                }
                            }
                            11 | 12 => {
                                let bytes = [2, 3, 4, 2, 3, 4][kind];
                                let e = take(bytes, 4);
                                let v = be(e, 0, bytes);
                                let mut c = match kind {
                                    0 => [widen(v >> 11, 5), widen(v >> 5, 6), widen(v, 5), 255],
                                    1 | 2 => [e[0], e[1], e[2], 255],
                                    3 => [12, 8, 4, 0].map(|s| widen(v >> s, 4)),
                                    4 => [18, 12, 6, 0].map(|s| widen(v >> s, 6)),
                                    _ => [e[0], e[1], e[2], e[3]],
                                };
                                if parts == 0 {
                                    c[3] = 255;
                                }
                                seen.colors[attr - 11] = c;
                            }
                            _ => {
                                let e = take(size * (1 + parts), float * 2);
                                for i in 0..1 + parts {
                                    seen.tex[attr - 13][i] = number(e, i * size, kind, frac);
                                }
                            }
                        }
                    }
                    if !left_out {
                        corners.push(seen);
                    }
                }
                for i in 2..corners.len() {
                    let t = match command {
                        0x90 if i % 3 == 2 => [i - 2, i - 1, i],
                        0x98 if i % 2 == 0 => [i - 2, i - 1, i],
                        0x98 => [i - 1, i - 2, i],
                        0xA0 => [0, i - 1, i],
                        0x80 if i % 4 == 2 && i + 1 < corners.len() => [i - 2, i - 1, i],
                        0x80 if i % 4 == 3 => [i - 3, i - 1, i],
                        _ => continue,
                    };
                    triangles.push(t.map(|i| corners[i]));
                }
            }
        }
        triangles.retain(visible);
        shapes.push(triangles);
    }
    shapes
}

fn le(b: &[u8], at: usize, size: usize) -> usize {
    b[at..at + size]
        .iter()
        .rev()
        .fold(0, |v, b| v << 8 | usize::from(*b))
}

/// The triangles of each shape as the NV2A draws them.
pub fn decode_mesh(m: &Mesh) -> Vec<Vec<Triangle>> {
    let cpu = &m.cpu;
    let mut shapes = Vec::new();
    for s in 0..le(cpu, 44, 2) {
        let shape = le(cpu, 24, 4) + s * 40;
        let layout = le(cpu, 28, 4) + le(cpu, shape + 10, 2) * 48;
        let mut triangles = Vec::new();
        for b in 0..le(cpu, shape + 14, 2) {
            let batch = le(cpu, 32, 4) + (le(cpu, shape + 12, 2) + b) * 20;
            let palette = le(cpu, 36, 4) + le(cpu, batch + 8, 4) * 2;
            let corner = |index: usize| {
                let v = le(cpu, shape, 4) + index * usize::from(cpu[layout]);
                let at = |slot: usize| v + usize::from(cpu[layout + 20 + slot]);
                let format = |slot: usize| cpu[layout + 4 + slot];
                let float = |at: usize| f32::from_bits(le(&m.gpu, at, 4) as u32);
                let short = |at: usize, frac: u8| {
                    f32::from(le(&m.gpu, at, 2) as u16 as i16) / 2f32.powi(frac.into())
                };
                let mut seen = Seen::default();
                let mut row = 0.0;
                for i in 0..3 {
                    seen.position[i] = match format(0) {
                        0x45 => short(at(0) + i * 2, cpu[layout + 36]),
                        _ => float(at(0) + i * 4),
                    };
                }
                if format(0) == 0x45 {
                    row = short(at(0) + 6, 0);
                } else if format(0) == 0x42 {
                    row = float(at(0) + 12);
                }
                seen.matrix = le(cpu, palette + row as usize / 3 * 2, 2) as u16;
                for (part, slot) in [2, 5, 6].into_iter().enumerate() {
                    seen.normals[part] = match format(slot) {
                        0x16 => {
                            let w = le(&m.gpu, at(slot), 4) as u32;
                            let part = |shift: u32, bits: u32, max: f32| {
                                ((w << (32 - shift - bits)) as i32 >> (32 - bits)) as f32 / max
                            };
                            [
                                part(0, 11, 1023.0),
                                part(11, 11, 1023.0),
                                part(22, 10, 511.0),
                            ]
                        }
                        0x32 => std::array::from_fn(|i| float(at(slot) + i * 4)),
                        _ => continue,
                    };
                }
                for n in 0..2 {
                    if format(3 + n) != 2 {
                        seen.colors[n] = std::array::from_fn(|i| m.gpu[at(3 + n) + i]);
                    }
                }
                for n in 0..8 {
                    let slot = if n < 7 { 9 + n } else { 8 };
                    seen.tex[n] = match format(slot) {
                        0x25 => {
                            let frac = cpu[layout + 37 + n];
                            std::array::from_fn(|i| short(at(slot) + i * 2, frac))
                        }
                        0x22 => std::array::from_fn(|i| float(at(slot) + i * 4)),
                        _ => continue,
                    };
                }
                seen
            };
            // The words as the hardware takes them.
            let mut w = le(cpu, batch, 4);
            let mut indices = Vec::new();
            let mut word = || {
                w += 4;
                le(&m.cmd, w - 4, 4)
            };
            assert_eq!(word(), 0x417FC);
            let primitive = word();
            loop {
                match word() {
                    0x417FC => break,
                    0x41808 => indices.push(word()),
                    head => {
                        assert_eq!(head & 0xE003_FFFF, 0x4000_1800);
                        for _ in 0..head >> 18 & 0x7FF {
                            let pair = word();
                            indices.extend([pair & 0xFFFF, pair >> 16]);
                        }
                    }
                }
            }
            assert_eq!([word(), word()], [0, 0x20000]);
            assert_eq!(indices.len(), le(cpu, batch + 4, 4));
            for i in 2..indices.len() {
                let t = match primitive {
                    5 if i % 3 == 2 => [i - 2, i - 1, i],
                    6 if i % 2 == 0 => [i - 2, i - 1, i],
                    6 => [i - 1, i - 2, i],
                    _ => continue,
                };
                triangles.push(t.map(|i| corner(indices[i])));
            }
        }
        triangles.retain(visible);
        shapes.push(triangles);
    }
    shapes
}

/// Whether a converted corner is as close to the original as the format doc promises.
pub fn close(source: &Seen, got: &Seen) -> bool {
    let normal = |a: &[f32; 3], b: &[f32; 3]| {
        let length = a
            .map(|c| f64::from(c) * f64::from(c))
            .iter()
            .sum::<f64>()
            .sqrt();
        let near = |scale: f64| {
            let pairs = a.iter().zip(b);
            pairs
                .into_iter()
                .all(|(a, b)| (f64::from(*a) / scale - f64::from(*b)).abs() < 0.00105)
        };
        a.map(f32::to_bits) == b.map(f32::to_bits) || length == 0.0 && near(1.0) || near(length)
    };
    let tex = |a: &[f32; 2], b: &[f32; 2]| {
        a.iter()
            .zip(b)
            .all(|(a, b)| a.to_bits() == b.to_bits() || (a - b).abs() <= 1.0 / 8192.0)
    };
    source.matrix == got.matrix
        && source.position == got.position
        && source.colors == got.colors
        && source
            .normals
            .iter()
            .zip(&got.normals)
            .all(|(a, b)| normal(a, b))
        && source.tex.iter().zip(&got.tex).all(|(a, b)| tex(a, b))
}
