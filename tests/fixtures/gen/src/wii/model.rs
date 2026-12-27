//! Models and material tables (J3D).
//!
//! A model here is one box for each material, sitting on a joint. All that game code looks up is there (joints,
//! materials, textures by name), and what is drawn shows whether matrices, texture coordinates and colors work.

use super::texture::Picture;
use super::{short, Big};

pub struct Material {
    pub name: String,
    /// Number of its texture, if it has one.
    pub texture: Option<u16>,
    pub tev: Tev,
}

/// What a material's colors are made of. Those after the first have numbers that don't fit in 0 to 255.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Tev {
    /// Texture times vertex color, or vertex color alone.
    Plain,
    /// Texture times a register of 300, of which GX takes the low 8 bits.
    Above,
    /// The same with -50.
    Below,
    /// Texture plus a register of -50. GX adds with the sign, so nothing is cut.
    Added,
    /// A register of 300, less the texture. Not cut either.
    Beyond,
    /// Twice the texture, not clamped. The next stage takes the low 8 bits.
    Stage,
    /// An alpha of 90, and only those up to 20 or from 160 on pass: not to be seen.
    Between,
    /// An alpha of 90 + 90 + 128, not clamped, of which 52 are left; 128 and more pass. Not to be seen either.
    Past,
}

impl Tev {
    pub fn named(name: &str) -> Option<Tev> {
        Some(match name {
            "plain" => Tev::Plain,
            "above" => Tev::Above,
            "below" => Tev::Below,
            "added" => Tev::Added,
            "beyond" => Tev::Beyond,
            "stage" => Tev::Stage,
            "between" => Tev::Between,
            "past" => Tev::Past,
            _ => return None,
        })
    }

    /// Its entries in the stage table, and the one in the register table.
    fn entries(self) -> (&'static [u16], u16) {
        match self {
            Tev::Plain => (&[0], 0),
            Tev::Above => (&[2], 1),
            Tev::Below => (&[2], 2),
            Tev::Added => (&[3], 2),
            Tev::Beyond => (&[4], 1),
            Tev::Stage => (&[5, 6], 0),
            Tev::Between => (&[7], 3),
            Tev::Past => (&[8], 3),
        }
    }

    /// Its entry in the table of alpha compares.
    fn compare(self) -> u16 {
        match self {
            Tev::Between => 1,
            Tev::Past => 2,
            _ => 0,
        }
    }
}

pub struct Model {
    /// `bdl4`, `bdl3`, `bmd3`, `bmd2`, or `bmt3` for materials and textures alone.
    pub kind: String,
    /// Names, and the number of the parent.
    pub joints: Vec<(String, usize)>,
    pub materials: Vec<Material>,
    pub textures: Vec<(String, Picture)>,
    /// Boxes whose corners follow two joints.
    pub skinned: bool,
    /// Half the side of a box.
    pub size: f32,
    /// Boxes to be seen from within, as a sky is.
    pub inside: bool,
    /// Number of the texture that moves the others about, by an indirect stage, by up to one texel.
    pub bends: Option<u16>,
}

pub fn block(tag: &str, header: usize) -> Big {
    let mut b = Big::new();
    b.name(tag, 4).zeros(header - 4);
    b
}

fn finish(mut b: Big) -> Vec<u8> {
    b.align(32);
    let size = b.len() as u32;
    b.set(4, size);
    b.0
}

/// `kind` is the eight letters at the start.
pub fn file(kind: &str, blocks: Vec<Big>) -> Vec<u8> {
    let count = blocks.len() as u32;
    let blocks: Vec<u8> = blocks.into_iter().flat_map(finish).collect();
    let mut b = Big::new();
    b.name(kind, 8).u32s(&[32 + blocks.len() as u32, count]);
    b.bytes(&[0xFF; 16]).bytes(&blocks);
    b.0
}

pub fn names<S: AsRef<str>>(names: &[S]) -> Big {
    let mut b = Big::new();
    b.u16s(&[short(names.len()), 0xFFFF]);
    let mut at = 4 + names.len() * 4;
    for n in names {
        let step = |h: u16, b: u8| h.wrapping_mul(3).wrapping_add(b.into());
        b.u16s(&[n.as_ref().bytes().fold(0, step), short(at)]);
        at += n.as_ref().len() + 1;
    }
    names.iter().for_each(|n| {
        b.text(n.as_ref());
    });
    b
}

fn index(count: usize) -> Big {
    let mut b = Big::new();
    (0..count).for_each(|i| {
        b.u16(short(i));
    });
    b
}

/// Corners of the six sides, and which way each looks.
const SIDES: [([f32; 3], [[f32; 3]; 4]); 6] = {
    const A: f32 = -1.0;
    const B: f32 = 1.0;
    [
        ([0., 0., B], [[A, A, B], [A, B, B], [B, B, B], [B, A, B]]),
        ([0., 0., A], [[B, A, A], [B, B, A], [A, B, A], [A, A, A]]),
        ([B, 0., 0.], [[B, A, B], [B, B, B], [B, B, A], [B, A, A]]),
        ([A, 0., 0.], [[A, A, A], [A, B, A], [A, B, B], [A, A, B]]),
        ([0., B, 0.], [[A, B, B], [A, B, A], [B, B, A], [B, B, B]]),
        ([0., A, 0.], [[A, A, A], [A, A, B], [B, A, B], [B, A, A]]),
    ]
};
const CORNERS: usize = 24;

impl Model {
    pub fn write(&self) -> Vec<u8> {
        let mut blocks = Vec::new();
        if self.kind != "bmt3" {
            // Each corner in the opposite place: that turns the sides around.
            let half = if self.inside { -self.size } else { self.size };
            blocks.extend([self.info(), vertices(half), self.envelopes()]);
            blocks.extend([self.draws(), self.joints(), self.shapes()]);
        }
        blocks.push(self.materials());
        if self.kind.starts_with("bdl") {
            // Display lists of the materials, which the converter drops: one with nothing in it.
            let mut b = block("MDL3", 0x20);
            b.table(0x0C, Big::new().zeros(32));
            blocks.push(b);
        }
        blocks.push(self.textures());
        file(&format!("J3D2{}", self.kind), blocks)
    }

    /// The joint that a material's box sits on.
    fn joint_of(&self, material: usize) -> usize {
        material % self.joints.len()
    }

    fn info(&self) -> Big {
        let mut nodes = Big::new();
        self.node(0, &mut nodes);
        nodes.u16s(&[0, 0]);
        let mut b = block("INF1", 0x18);
        b.set16(8, 0).set(0x0C, self.materials.len() as u32);
        b.set(0x10, CORNERS as u32).table(0x14, &nodes);
        b
    }

    /// A joint, and one level down its boxes and its children.
    fn node(&self, joint: usize, out: &mut Big) {
        out.u16s(&[0x10, short(joint), 1, 0]);
        for m in (0..self.materials.len()).filter(|m| self.joint_of(*m) == joint) {
            out.u16s(&[0x11, short(m), 1, 0, 0x12, short(m), 2, 0]);
        }
        for (child, (name, parent)) in self.joints.iter().enumerate().skip(joint + 1) {
            assert!(*parent < child, "{name} comes before its parent");
            if *parent == joint {
                self.node(child, out);
            }
        }
        out.u16s(&[2, 0]);
    }

    fn joints(&self) -> Big {
        let mut joints = Big::new();
        for (i, _) in self.joints.iter().enumerate() {
            joints.u16(0).bytes(&[0, 0xFF]).f32s(&[1.0; 3]);
            joints.u16s(&[0, 0, 0, 0xFFFF]);
            // Each one above its parent.
            let up = if i == 0 { 0.0 } else { self.size * 2.5 };
            let s = self.size;
            joints.f32s(&[0.0, up, 0.0, s * 1.75, -s, -s, -s, s, s, s]);
        }
        let list: Vec<&str> = self.joints.iter().map(|j| j.0.as_str()).collect();
        let mut b = block("JNT1", 0x18);
        b.set16(8, short(list.len())).table(0x0C, &joints);
        b.table(0x10, &index(list.len())).table(0x14, &names(&list));
        b
    }

    /// Between a joint and its parent, half and half.
    fn envelopes(&self) -> Big {
        let mut b = block("EVP1", 0x1C);
        if !self.skinned {
            return b;
        }
        let count = self.joints.len();
        let (mut sizes, mut joints, mut weights) = (Big::new(), Big::new(), Big::new());
        let mut inverse = Big::new();
        for (i, (_, parent)) in self.joints.iter().enumerate() {
            sizes.bytes(&[2]);
            joints.u16s(&[short(i), short(*parent)]);
            weights.f32s(&[0.5, 0.5]);
            // Corners are relative to their joint and not to the model, so nothing has to be undone.
            inverse.f32s(&[1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1., 0.]);
        }
        b.set16(8, short(count)).table(0x0C, &sizes);
        b.table(0x10, &joints).table(0x14, &weights);
        b.table(0x18, &inverse);
        b
    }

    /// The joints, then the envelopes twice, which is how the original tools wrote them.
    fn draws(&self) -> Big {
        let joints = self.joints.len();
        let envelopes = if self.skinned { joints } else { 0 };
        let mut flags = Big::new();
        flags.zeros(joints).bytes(&vec![1; envelopes * 2]);
        let mut numbers = index(joints);
        (0..envelopes * 2).for_each(|i| {
            numbers.u16(short(i % envelopes));
        });
        let mut b = block("DRW1", 0x14);
        b.set16(8, short(flags.len())).table(0x0C, &flags);
        b.table(0x10, &numbers);
        b
    }

    fn shapes(&self) -> Big {
        let count = self.materials.len();
        let mut init = Big::new();
        let (mut matrices, mut lists) = (Big::new(), Big::new());
        let (mut groups, mut draws) = (Big::new(), Big::new());
        for i in 0..count {
            let joint = short(self.joint_of(i));
            let kind = if self.skinned { 3 } else { 0 };
            init.bytes(&[kind, 0xFF]);
            init.u16s(&[1, 0, short(i), short(i), 0xFFFF]);
            let s = self.size;
            init.f32s(&[s * 1.75, -s, -s, -s, s, s, s]);

            groups.u16(joint).u16(if self.skinned { 2 } else { 1 });
            groups.u32(matrices.len() as u32 / 2);
            matrices.u16(joint);
            if self.skinned {
                matrices.u16(joint + short(self.joints.len()));
            }
            let start = lists.len();
            lists.bytes(&[0x80]).u16(CORNERS as u16);
            for n in 0..CORNERS {
                if self.skinned {
                    // The upper corners follow the envelope.
                    let [_, y, _] = SIDES[n / 4].1[n % 4];
                    lists.bytes(&[if y > 0.0 { 3 } else { 0 }]);
                }
                lists.u16s(&[short(n), short(n / 4), short(n % 4), short(n % 4)]);
            }
            lists.align(32);
            draws.u32s(&[(lists.len() - start) as u32, start as u32]);
        }
        let mut attributes = Big::new();
        if self.skinned {
            attributes.u32s(&[0, 1]);
        }
        // Position, normal, color, texture coordinate; all with 16-bit indices.
        attributes.u32s(&[9, 3, 10, 3, 11, 3, 13, 3, 0xFF, 0]);
        let mut b = block("SHP1", 0x2C);
        b.set16(8, short(count));
        b.table(0x0C, &init).table(0x10, &index(count));
        b.table(0x18, &attributes).table(0x1C, &matrices);
        b.align(32).table(0x20, &lists);
        b.table(0x24, &groups).table(0x28, &draws);
        b
    }

    fn materials(&self) -> Big {
        let old = self.kind == "bmd2";
        let count = self.materials.len();
        let mut b = block(
            if old { "MAT2" } else { "MAT3" },
            if old { 0x78 } else { 0x84 },
        );
        b.set16(8, short(count));
        let mut init = Big::new();
        for (i, m) in self.materials.iter().enumerate() {
            let bends = self.bends.map(|_| short(count));
            init.bytes(&init_data(old, short(i), m, bends));
        }
        let list: Vec<&str> = self.materials.iter().map(|m| m.name.as_str()).collect();
        b.table(0x0C, &init).table(0x10, &index(count));
        b.table(0x14, &names(&list));
        if self.bends.is_some() {
            assert!(!old, "no indirect stages in a bmd2");
            b.align(4)
                .table(0x18, Big::new().bytes(&indirect().repeat(count)));
        }

        let mut table = |new: usize, before: usize, data: &mut Big| {
            // An offset right behind the name table means that there is no indirect data, so none is written but above.
            let field = if old { before } else { new };
            if field != 0 {
                b.table(field, data);
            }
        };
        table(0x1C, 0x18, Big::new().u32(2)); // back sides aren't drawn
        table(0x20, 0x1C, Big::new().bytes(&[255; 4])); // material color
        table(0x24, 0x20, Big::new().bytes(&[1])); // color channels
                                                   // Light off, vertex color for color and alpha.
        table(0x28, 0x24, Big::new().bytes(&[0, 1, 0, 0, 2, 0, 255, 255]));
        table(0x2C, 0, Big::new().bytes(&[50, 50, 50, 255])); // ambient color
                                                              // Texture coordinates. Of two maps that share one, the game's code sets its scale by the larger.
        table(
            0x34,
            0x28,
            Big::new().bytes(&[0, 1, 2][..2 + usize::from(self.bends.is_some())]),
        );
        table(0x38, 0x2C, Big::new().bytes(&[1, 4, 30, 255])); // from coordinate 0 through matrix 0
        let mut matrix = Big::new();
        matrix.bytes(&[1, 0, 255, 255]).f32s(&[0.5, 0.5, 0.5]);
        matrix.f32s(&[1.0, 1.0]).u16s(&[0, 0xFFFF]).f32s(&[0.0; 2]);
        for i in 0..16 {
            matrix.f32s(&[if i % 5 == 0 { 1.0 } else { 0.0 }]);
        }
        table(0x40, 0x34, &mut matrix);
        let mut textures = Big::new();
        for m in &self.materials {
            textures.u16(m.texture.unwrap_or(0));
        }
        self.bends.map(|t| textures.u16(t));
        table(0x48, 0x3C, &mut textures);
        // Stage inputs: with a texture, and without.
        table(
            0x4C,
            0x40,
            Big::new().bytes(&[0, 0, 4, 255, 255, 255, 4, 255]),
        );
        let odd = self.materials.iter().any(|m| m.tev != Tev::Plain);
        let mut registers = Big::new();
        registers.u16s(&[255; 4]);
        if odd {
            registers.u16s(&[300, 300, 300, 255]);
            registers.u16s(&[-50i16 as u16; 3]).u16(255);
            registers.u16s(&[255, 255, 255, 90]);
        }
        table(0x50, 0x44, &mut registers);
        table(0x54, 0x48, Big::new().bytes(&[255; 4])); // constants
        let numbers: &[u8] = if odd { &[1, 2] } else { &[1] };
        table(0x58, 0x4C, Big::new().bytes(numbers)); // stages
                                                      // Texture times vertex color, or vertex color alone.
        let mut stages = Big::new();
        stages.bytes(&[
            255, 15, 8, 10, 15, 0, 0, 0, 1, 0, 7, 4, 5, 7, 0, 0, 0, 1, 0, 255,
        ]);
        stages.bytes(&[
            255, 15, 15, 15, 10, 0, 0, 0, 1, 0, 7, 7, 7, 5, 0, 0, 0, 1, 0, 255,
        ]);
        if odd {
            // Color: a, b, c, d, operator, bias, scale, clamp, register. The alpha is always 255.
            for color in [
                [15, 2, 8, 15, 0, 0, 0, 1, 0],
                [15, 8, 12, 2, 0, 0, 0, 1, 0],
                [15, 8, 12, 2, 1, 0, 0, 1, 0],
                [15, 8, 12, 8, 0, 0, 0, 0, 2],
                [15, 4, 12, 15, 0, 0, 0, 1, 0],
            ] {
                stages.bytes(&[255]).bytes(&color);
                stages.bytes(&[7, 7, 7, 1, 0, 0, 0, 1, 0, 255]);
            }
            stages.bytes(&[255, 15, 15, 15, 8, 0, 0, 0, 1, 0]);
            stages.bytes(&[7, 7, 7, 1, 0, 0, 0, 1, 0, 255]);
            stages.bytes(&[255, 15, 15, 15, 8, 0, 0, 0, 1, 0]);
            stages.bytes(&[7, 1, 4, 1, 0, 1, 0, 0, 0, 255]);
        }
        table(0x5C, 0x50, &mut stages);
        table(0x60, 0x54, Big::new().bytes(&[0, 0, 255, 255])); // swap mode
        table(0x64, 0x58, Big::new().bytes(&[0, 1, 2, 3])); // swap table
        let mut fog = Big::new();
        fog.bytes(&[0, 0]).u16(320).f32s(&[0.0, 0.0, 0.1, 10000.0]);
        fog.bytes(&[255, 255, 255, 0]).u16s(&[256; 10]);
        table(0x68, 0x5C, &mut fog);
        // Always and always; no blending; closer or the same.
        let mut compares = Big::new();
        compares.bytes(&[7, 0, 0, 7, 0, 255, 255, 255]);
        if odd {
            compares.bytes(&[3, 20, 1, 6, 160, 255, 255, 255]);
            compares.bytes(&[6, 128, 0, 3, 255, 255, 255, 255]);
        }
        table(0x6C, 0x60, &mut compares);
        table(0x70, 0x64, Big::new().bytes(&[0, 1, 0, 3]));
        table(0x74, 0x68, Big::new().bytes(&[1, 3, 1, 255]));
        table(0x78, 0x6C, Big::new().bytes(&[1]));
        table(0x7C, 0x70, Big::new().bytes(&[1]));
        table(
            0x80,
            0x74,
            Big::new().bytes(&[0, 255, 255, 255]).f32s(&[1.0; 3]),
        );
        b
    }

    fn textures(&self) -> Big {
        let mut b = block("TEX1", 0x20);
        b.set16(8, short(self.textures.len()));
        let mut data = Big::new();
        let mut places = Vec::new();
        for (_, p) in &self.textures {
            let palette = data.len();
            data.bytes(&p.palette()).align(32);
            places.push((palette, data.len()));
            data.bytes(&p.texels()).align(32);
        }
        let headers = self.textures.len() * 32;
        let mut structs = Big::new();
        for (i, ((_, p), (palette, image))) in self.textures.iter().zip(places).enumerate() {
            let from_here = |at: usize| (headers - i * 32 + at) as u32;
            structs.bytes(&p.header(from_here(palette), from_here(image)));
        }
        let list: Vec<&str> = self.textures.iter().map(|t| t.0.as_str()).collect();
        structs.bytes(&data.0);
        b.table(0x0C, &structs).table(0x10, &names(&list));
        b
    }
}

/// Corners of a box of the given size, with colors that differ from corner to corner.
fn vertices(size: f32) -> Big {
    let mut formats = Big::new();
    for (attribute, count, kind, frac) in
        [(9, 1, 4, 0), (10, 0, 3, 14), (11, 1, 5, 0), (13, 1, 3, 8)]
    {
        formats.u32s(&[attribute, count, kind]);
        formats.bytes(&[frac, 0xFF, 0xFF, 0xFF]);
    }
    formats.u32(0xFF).zeros(12);
    let (mut places, mut normals) = (Big::new(), Big::new());
    for (normal, corners) in SIDES {
        normals.u16s(&normal.map(|v| (v * 16384.0) as i16 as u16));
        corners.iter().for_each(|c| {
            places.f32s(&c.map(|v| v * size));
        });
    }
    let mut colors = Big::new();
    for shade in [
        [255, 255, 255, 255],
        [255, 224, 224, 255],
        [224, 255, 224, 255],
        [224, 224, 255, 255],
    ] {
        colors.bytes(&shade);
    }
    let mut coordinates = Big::new();
    coordinates.u16s(&[0, 256, 0, 0, 256, 0, 256, 256]);
    let mut b = block("VTX1", 0x40);
    b.table(0x08, &formats);
    for (field, data) in [
        (0x0C, places),
        (0x10, normals),
        (0x18, colors),
        (0x20, coordinates),
    ] {
        b.align(32).table(field, &data);
    }
    b
}

/// `J3DIndInitData`: map 1 moves map 0, through coordinate 1, which is the same as 0, and the first matrix.
fn indirect() -> Vec<u8> {
    let mut b = Big::new();
    b.bytes(&[1, 1, 0, 0, 1, 1, 0, 0]).zeros(12);
    for _ in 0..3 {
        // GX's numbers from -127 to 127, less than a texel at most
        b.f32s(&[0.5, 0.0, 0.0, 0.0, 0.5, 0.0])
            .bytes(&[0xFA, 255, 255, 255]);
    }
    b.zeros(0x78 - 0x68);
    // Of 16 stages: which indirect stage, format, bias of all three, matrix.
    b.bytes(&[0, 0, 7, 1]).zeros(0x138 - 0x7C);
    b.0
}

/// `J3DMaterialInitData`: which entry of every table a material uses. `bends`: of the textures' table, for map 1.
fn init_data(old: bool, number: u16, material: &Material, bends: Option<u16>) -> Vec<u8> {
    let textured = material.texture.is_some();
    let (stages, registers) = material.tev.entries();
    let v = usize::from(old);
    let mut b = Big(vec![0xFF; if old { 0x138 } else { 0x14C }]);
    // Opaque; cull mode, color channels, texture coordinates, stages, depth first, depth mode, dither.
    let coordinates = u8::from(textured) + u8::from(bends.is_some());
    b.0[..8].copy_from_slice(&[1, 0, 0, coordinates, stages.len() as u8 - 1, 0, 0, 0]);
    let mut set = |at: [usize; 2], value: u16| {
        if at[v] != 0 {
            b.set16(at[v], value);
        }
    };
    set([0x08, 0x08], 0);
    set([0x0C, 0x0C], 0);
    set([0x0E, 0x0E], 0);
    set([0x14, 0], 0);
    if textured {
        set([0x28, 0x14], 0);
        set([0x48, 0x34], 0);
        set([0x84, 0x70], number);
    }
    if let Some(bends) = bends {
        set([0x86, 0x72], bends);
        set([0x2A, 0x16], 0);
    }
    let bare = u16::from(!textured);
    for (i, stage) in stages.iter().enumerate() {
        set([0xBC + i * 2, 0xA8 + i * 2], bare);
        set([0xE4 + i * 2, 0xD0 + i * 2], stage + bare);
        set([0x104 + i * 2, 0xF0 + i * 2], 0);
    }
    for i in 0..4 {
        set([0x94 + i * 2, 0x80 + i * 2], 0);
        set([0xDC + i * 2, 0xC8 + i * 2], registers);
        set([0x124 + i * 2, 0x110 + i * 2], 0);
    }
    for (at, before) in [
        (0x144, 0x130),
        (0x146, 0x132),
        (0x148, 0x134),
        (0x14A, 0x136),
    ] {
        set([at, before], 0);
    }
    set([0x146, 0x132], material.tev.compare());
    b.0
}
