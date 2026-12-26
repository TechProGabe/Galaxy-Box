//! Shapes to a GXBM mesh. The rules are in `docs/mesh-format.md`; this file follows its order.

use std::collections::HashMap;

use super::vertex::{Corner, Number, Primitive, Shape, Shapes, Vertices};
use super::vertex::{AT_NRM, AT_POS, AT_TEX, NBT, NRM, PNMTXIDX, POS, SLOTS};

// `include/gxb/mesh.h`
pub const MAGIC: u32 = 0x4D42_5847;
pub const VERSION: u16 = 1;
pub const HEADER: usize = 96;
pub const LAYOUT: usize = 48;
pub const SHAPE: usize = 40;
pub const BATCH: usize = 20;
pub const HAS_SRC_POS: u32 = 1;
pub const ALIGN: usize = 32;
pub const PALETTE_MAX: usize = 16;
pub const MAX_VERTICES: usize = 0xFFFF;
pub const MAX_INDICES: usize = 0x1FFFE;
pub const OFF: u8 = 0x02;
pub const S16X4: u8 = 0x45;
pub const F32X3: u8 = 0x32;
pub const F32X4: u8 = 0x42;
pub const CMP: u8 = 0x16;
pub const RGBA8: u8 = 0x44;
pub const S16X2: u8 = 0x25;
pub const F32X2: u8 = 0x22;
pub const TRIANGLES: u8 = 5;
pub const STRIP: u8 = 6;
pub const CMD_BEGIN_END: u32 = 0x0004_17FC;
pub const CMD_ELEMENT16: u32 = 0x4000_1800;
pub const CMD_ELEMENT32: u32 = 0x0004_1808;
pub const CMD_RETURN: u32 = 0x0002_0000;
pub const CMD_MAX_WORDS: usize = 2047;
/// `GXB_GX_NBT`. The other bits of `gx_attrs` are GXAttr numbers, but the header has NBT here and not at its 25.
const NBT_BIT: u32 = 21;
/// Attribute slots in the order they have in a vertex.
pub const ORDER: [usize; 14] = [0, 2, 5, 6, 3, 4, 9, 10, 11, 12, 13, 14, 15, 8];

/// All vertices of one model. The console has 64 MB for everything.
const MAX_GPU: usize = 64 << 20;

const UNSET: u16 = 0xFFFF;

/// The three sections.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Mesh {
    pub cpu: Vec<u8>,
    pub gpu: Vec<u8>,
    pub cmd: Vec<u8>,
}

/// What the rest of the model says about it.
pub struct Facts {
    /// Entries of `DRW1` without the envelopes' duplicates.
    pub draw_matrices: u16,
    /// `INF1`'s.
    pub vertex_count: u32,
    /// Whether to store each vertex's source position index.
    pub source_positions: bool,
}

/// One layout, as the bytes of `GxbMeshLayout`.
#[derive(Clone, PartialEq, Eq)]
struct Layout([u8; LAYOUT]);

impl Layout {
    fn format(&self, slot: usize) -> u8 {
        self.0[4 + slot]
    }

    fn tex_frac(&self, n: usize) -> u8 {
        self.0[37 + n]
    }

    fn stride(&self) -> usize {
        self.0[0].into()
    }

    /// The format rules, for the values these corners use.
    fn choose(shape: &Shape, vertices: &Vertices, corners: &[Corner]) -> Self {
        let mut formats = [OFF; 16];
        let mut l = [0; LAYOUT];
        formats[0] = match shape.position.number {
            Number::U8 | Number::S8 | Number::S16 => {
                l[36] = shape.position.frac;
                S16X4
            }
            // An unsigned 16-bit position goes past s16, and all shapes have to agree.
            Number::U16 | Number::F32 if shape.has(PNMTXIDX) => F32X4,
            Number::U16 | Number::F32 => F32X3,
        };
        if let Some(values) = shape.normal {
            let slots: &[usize] = if shape.has(NBT) { &[2, 5, 6] } else { &[2] };
            let short = corners.iter().all(|c| {
                (0..slots.len()).all(|part| {
                    let length = length(vertices.read(&values, c.at[AT_NRM + part] as usize));
                    length == 0.0 || (length - 1.0).abs() <= 1.0 / 32.0
                })
            });
            for s in slots {
                formats[*s] = if short { CMP } else { F32X3 };
            }
        }
        for (n, color) in shape.colors.iter().enumerate() {
            if color.is_some() {
                formats[3 + n] = RGBA8;
            }
        }
        for (n, values) in shape.tex.iter().enumerate() {
            let Some(values) = values else { continue };
            let used = || corners.iter().map(|c| c.at[AT_TEX + n] as usize);
            let frac = match values.number {
                Number::U8 | Number::S8 | Number::S16 => Some(values.frac),
                Number::U16 => used()
                    .all(|at| vertices.raw(values, at).iter().all(|v| *v <= 0x7FFF))
                    .then_some(values.frac),
                Number::F32 => (12..=15).rev().find(|frac| {
                    used().all(|at| {
                        let v = vertices.read(values, at);
                        v[..2].iter().all(|v| fixed(*v, *frac).is_some())
                    })
                }),
            };
            let slot = tex_slot(n);
            match frac {
                Some(frac) => {
                    formats[slot] = S16X2;
                    l[37 + n] = frac;
                }
                None => formats[slot] = F32X2,
            }
        }

        let (mut offset, mut count, mut mask) = (0, 0, 0u16);
        for slot in ORDER {
            if formats[slot] != OFF {
                l[20 + slot] = offset;
                offset += format_bytes(formats[slot]) as u8;
                count += 1;
                mask |= 1 << slot;
            }
        }
        l[0] = offset;
        l[1] = count;
        l[2..4].copy_from_slice(&mask.to_le_bytes());
        l[4..20].copy_from_slice(&formats);
        Layout(l)
    }
}

pub fn tex_slot(n: usize) -> usize {
    if n < 7 {
        9 + n
    } else {
        8
    }
}

/// 0 for a format that meshes don't use.
pub fn format_bytes(format: u8) -> usize {
    match format {
        CMP | RGBA8 | S16X2 => 4,
        S16X4 | F32X2 => 8,
        F32X3 => 12,
        F32X4 => 16,
        _ => 0,
    }
}

// Below, `f64` is only used for steps that every machine rounds the same way: + - * / sqrt floor.

fn length(v: [f32; 3]) -> f64 {
    let [x, y, z] = v.map(f64::from);
    (x * x + y * y + z * z).sqrt()
}

/// To s16 with `frac` fraction bits, if it fits.
fn fixed(v: f32, frac: u8) -> Option<i16> {
    let v = (f64::from(v) * f64::from(1u32 << frac) + 0.5).floor();
    (-32768.0..=32767.0).contains(&v).then_some(v as i16)
}

fn pack_normal(v: [f32; 3]) -> u32 {
    let length = length(v);
    let part = |c: f32, max: f64, mask: i32| {
        let c = if length > 0.0 {
            f64::from(c) / length
        } else {
            0.0
        };
        ((c * max + 0.5).floor() as i32 & mask) as u32
    };
    part(v[0], 1023.0, 0x7FF) | part(v[1], 1023.0, 0x7FF) << 11 | part(v[2], 511.0, 0x3FF) << 22
}

/// A vertex without its matrix row, whose place holds zeros.
fn put_vertex(layout: &Layout, shape: &Shape, vertices: &Vertices, c: &Corner, out: &mut Vec<u8>) {
    let position = &shape.position;
    let at = c.at[AT_POS] as usize;
    match layout.format(0) {
        S16X4 => {
            for v in vertices.raw(position, at) {
                out.extend((v as i16).to_le_bytes());
            }
            out.extend([0; 2]);
        }
        format => {
            put_floats(out, &vertices.read(position, at));
            if format == F32X4 {
                out.extend([0; 4]);
            }
        }
    }
    if let Some(values) = &shape.normal {
        for (part, slot) in [2, 5, 6].into_iter().enumerate() {
            let read = || vertices.read(values, c.at[AT_NRM + part] as usize);
            match layout.format(slot) {
                CMP => out.extend(pack_normal(read()).to_le_bytes()),
                F32X3 => put_floats(out, &read()),
                _ => {}
            }
        }
    }
    for n in 0..2 {
        if shape.colors[n].is_some() {
            out.extend(shape.color(vertices, n, c));
        }
    }
    for (n, values) in shape.tex.iter().enumerate() {
        let Some(values) = values else { continue };
        let at = c.at[AT_TEX + n] as usize;
        match layout.format(tex_slot(n)) {
            S16X2 if values.number == Number::F32 => {
                for v in &vertices.read(values, at)[..2] {
                    let v = fixed(*v, layout.tex_frac(n)).unwrap_or(0);
                    out.extend(v.to_le_bytes());
                }
            }
            S16X2 => {
                for v in &vertices.raw(values, at)[..2] {
                    out.extend((*v as i16).to_le_bytes());
                }
            }
            _ => put_floats(out, &vertices.read(values, at)[..2]),
        }
    }
}

fn put_floats(out: &mut Vec<u8>, values: &[f32]) {
    values.iter().for_each(|v| out.extend(v.to_le_bytes()));
}

/// Triangles of a primitive with `count` vertices, by place. An odd strip triangle has its first two turned round.
fn triangles(primitive: Primitive, count: usize) -> impl Iterator<Item = [usize; 3]> {
    let n = match primitive {
        Primitive::Triangles => count / 3,
        Primitive::Quads => count / 4 * 2,
        Primitive::Strip | Primitive::Fan => count.saturating_sub(2),
    };
    (0..n).map(move |i| match primitive {
        Primitive::Triangles => [i * 3, i * 3 + 1, i * 3 + 2],
        Primitive::Quads if i % 2 == 0 => [i * 2, i * 2 + 1, i * 2 + 2],
        Primitive::Quads => [i * 2 - 2, i * 2, i * 2 + 1],
        Primitive::Strip => [i + i % 2, i + 1 - i % 2, i + 2],
        Primitive::Fan => [0, i + 1, i + 2],
    })
}

fn degenerate<T: PartialEq>(t: &[T; 3]) -> bool {
    t[0] == t[1] || t[1] == t[2] || t[0] == t[2]
}

#[derive(Default)]
struct Batch {
    palette: Vec<u16>,
    list: Vec<u16>,
    strip: Vec<u16>,
    first_group: usize,
    groups: usize,
}

impl Batch {
    fn add_run(&mut self, run: &[u16]) {
        if let Some(last) = self.strip.last().copied() {
            let odd = self.strip.len() % 2 != 0;
            self.strip.extend([last, run[0]]);
            if odd {
                self.strip.push(run[0]);
            }
        }
        self.strip.extend(run);
    }

    fn add(&mut self, primitive: Primitive, vertices: &[u16]) {
        for t in triangles(primitive, vertices.len()) {
            let t = t.map(|i| vertices[i]);
            if !degenerate(&t) {
                self.list.extend(t);
                if primitive != Primitive::Strip {
                    self.add_run(&t);
                }
            }
        }
        if primitive == Primitive::Strip && vertices.len() >= 3 {
            self.add_run(vertices);
        }
    }

    /// What to draw: the primitive and its indices.
    fn choose(&self) -> (u8, &[u16]) {
        if 4 * self.strip.len() <= 3 * self.list.len() {
            (STRIP, &self.strip)
        } else {
            (TRIANGLES, &self.list)
        }
    }
}

/// A shape on its way out.
struct Built {
    layout: Layout,
    vertices: Vec<u8>,
    source_positions: Vec<u16>,
    batches: Vec<Batch>,
}

fn build(shape: &Shape, vertices: &Vertices, facts: &Facts) -> Result<Built, String> {
    let skinned = shape.has(PNMTXIDX);
    if shape.position.number == Number::F32 {
        let bad = |c: &Corner| {
            let v = vertices.read(&shape.position, c.at[AT_POS] as usize);
            v.iter().any(|v| !v.is_finite())
        };
        if shape.corners.iter().any(bad) {
            return Err("a position is not a number".into());
        }
    }
    let layout = Layout::choose(shape, vertices, &shape.corners);
    let stride = layout.stride();

    // Corners with the same bytes, matrix aside, get the same number. Looked up only, never listed.
    let mut bodies: Vec<u8> = Vec::new();
    let mut known: HashMap<Vec<u8>, u32> = HashMap::new();
    let mut by_source: HashMap<[u32; 14], u32> = HashMap::new();
    let mut body_of = Vec::with_capacity(shape.corners.len());
    let mut bytes = Vec::with_capacity(stride);
    for c in &shape.corners {
        let n = match by_source.get(&c.at) {
            Some(n) => *n,
            None => {
                bytes.clear();
                put_vertex(&layout, shape, vertices, c, &mut bytes);
                let next = known.len() as u32;
                let n = *known.entry(bytes.clone()).or_insert(next);
                if n == next {
                    bodies.extend(&bytes);
                }
                by_source.insert(c.at, n);
                n
            }
        };
        body_of.push(n);
    }
    drop((known, by_source));

    let mut slots = [UNSET; SLOTS];
    let mut batches: Vec<Batch> = Vec::new();
    let mut numbers: HashMap<(u32, u16), u16> = HashMap::new();
    let mut out = Built {
        layout,
        vertices: Vec::new(),
        source_positions: Vec::new(),
        batches: Vec::new(),
    };
    for (g, group) in shape.groups.iter().enumerate() {
        let failed = |e: &str| format!("matrix group {g}: {e}");
        let corners = &shape.corners[group.corners.clone()];
        let mut wanted = [false; SLOTS];
        for (i, m) in group.matrices.iter().enumerate() {
            if *m != UNSET {
                if *m >= facts.draw_matrices {
                    return Err(failed(&format!("matrix {m} doesn't exist")));
                }
                slots[i] = *m;
                wanted[i] = skinned;
            }
        }
        for c in corners {
            wanted[usize::from(c.slot)] = true;
        }
        let mut list = Vec::new();
        for (slot, wanted) in slots.iter().zip(wanted) {
            if wanted && *slot == UNSET {
                return Err(failed("a vertex uses a matrix that was never loaded"));
            }
            if wanted && !list.contains(slot) {
                list.push(*slot);
            }
        }
        if !skinned && slots[0] != UNSET {
            list = vec![slots[0]];
        }

        // The same corners are equal whatever the palette, so the size of the list is known beforehand.
        let key = |i: usize| (body_of[i], slots[usize::from(shape.corners[i].slot)]);
        let runs = &shape.runs[group.runs.clone()];
        let indices: usize = runs
            .iter()
            .map(|r| {
                let real = triangles(r.primitive, r.count)
                    .filter(|t| !degenerate(&t.map(|i| key(r.first + i))));
                real.count() * 3
            })
            .sum();
        let most = if skinned { PALETTE_MAX } else { 1 };
        let merged = batches.last().and_then(|b| {
            let mut palette = b.palette.clone();
            for m in &list {
                if !palette.contains(m) {
                    palette.push(*m);
                }
            }
            (palette.len() <= most && b.list.len() + indices <= MAX_INDICES).then_some(palette)
        });
        match (batches.last_mut(), merged) {
            (Some(b), Some(palette)) => b.palette = palette,
            _ => batches.push(Batch {
                palette: list,
                first_group: g,
                ..Batch::default()
            }),
        }
        let Some(batch) = batches.last_mut() else {
            continue;
        };
        batch.groups += 1;

        let mut own = Vec::with_capacity(corners.len());
        for (i, c) in group.corners.clone().zip(corners) {
            let matrix = slots[usize::from(c.slot)];
            let place = batch.palette.iter().position(|m| *m == matrix);
            let row = place.map_or(0, |p| p as u16 * 3);
            let next = numbers.len();
            let n = *numbers
                .entry((body_of[i], row))
                .or_insert(next.min(MAX_VERTICES) as u16);
            if numbers.len() > next {
                if next >= MAX_VERTICES {
                    return Err("over 65,535 different vertices".into());
                }
                let body = body_of[i] as usize * stride;
                let at = out.vertices.len();
                out.vertices.extend(&bodies[body..body + stride]);
                match out.layout.format(0) {
                    S16X4 => out.vertices[at + 6..at + 8].copy_from_slice(&row.to_le_bytes()),
                    F32X4 => {
                        let row = f32::from(row).to_le_bytes();
                        out.vertices[at + 12..at + 16].copy_from_slice(&row);
                    }
                    _ => {}
                }
                out.source_positions.push(c.position);
            }
            own.push(n);
        }
        for r in runs {
            let from = r.first - group.corners.start;
            batch.add(r.primitive, &own[from..from + r.count]);
        }
    }

    batches.retain(|b| !b.list.is_empty());
    if batches.iter().any(|b| b.choose().1.len() > MAX_INDICES) {
        return Err("a matrix group has over 43,690 triangles".into());
    }
    if batches.is_empty() {
        out.layout = Layout::choose(shape, vertices, &[]);
        out.vertices.clear();
        out.source_positions.clear();
    }
    out.batches = batches;
    Ok(out)
}

/// Center and radius. A radius of -1 means "never cull".
fn sphere(shape: &Shape, vertices: &Vertices, built: &Built) -> [f32; 4] {
    const NEVER: [f32; 4] = [0.0, 0.0, 0.0, -1.0];
    let Some(first) = built.batches.first() else {
        return NEVER;
    };
    let one = |b: &Batch| b.palette.len() == 1 && b.palette == first.palette;
    if !built.batches.iter().all(one) {
        return NEVER;
    }
    let points = || {
        let place = |c: &Corner| c.at[AT_POS] as usize;
        let points = shape.corners.iter().map(place);
        points.map(|at| vertices.read(&shape.position, at).map(f64::from))
    };
    let mut center = [0f32; 3];
    if shape.mtx_type != 1 && shape.mtx_type != 2 {
        for (i, c) in center.iter_mut().enumerate() {
            let low = points().fold(f64::INFINITY, |m, p| m.min(p[i]));
            let high = points().fold(f64::NEG_INFINITY, |m, p| m.max(p[i]));
            // Adding 0 turns -0 into 0, which min and max may mix up.
            *c = ((low + high) / 2.0 + 0.0) as f32;
        }
    }
    let radius = points().fold(0f64, |m, p| {
        let d: [f64; 3] = std::array::from_fn(|i| p[i] - f64::from(center[i]));
        m.max((d[0] * d[0] + d[1] * d[1] + d[2] * d[2]).sqrt())
    });
    let mut rounded = radius as f32;
    if f64::from(rounded) < radius {
        rounded = f32::from_bits(rounded.to_bits() + 1);
    }
    if rounded.is_finite() && center.iter().all(|c| c.is_finite()) {
        [center[0], center[1], center[2], rounded]
    } else {
        NEVER
    }
}

fn put_segment(primitive: u8, indices: &[u16], out: &mut Vec<u8>) {
    let mut word = |w: u32| out.extend(w.to_le_bytes());
    word(CMD_BEGIN_END);
    word(primitive.into());
    let pairs = indices.chunks_exact(2);
    let odd = pairs.remainder().first();
    let pairs: Vec<u32> = pairs
        .map(|p| u32::from(p[0]) | u32::from(p[1]) << 16)
        .collect();
    for run in pairs.chunks(CMD_MAX_WORDS) {
        word(CMD_ELEMENT16 | (run.len() as u32) << 18);
        run.iter().for_each(|w| word(*w));
    }
    if let Some(i) = odd {
        word(CMD_ELEMENT32);
        word((*i).into());
    }
    word(CMD_BEGIN_END);
    word(0);
    word(CMD_RETURN);
}

fn pad(v: &mut Vec<u8>) {
    v.resize(v.len().next_multiple_of(ALIGN), 0);
}

pub fn convert(vertices: &Vertices, mut shapes: Shapes, facts: &Facts) -> Result<Mesh, String> {
    let mut layouts: Vec<Layout> = Vec::new();
    let mut shape_table: Vec<u8> = Vec::new();
    let mut batch_table: Vec<u8> = Vec::new();
    let mut palette: Vec<u8> = Vec::new();
    let mut source_positions: Vec<u8> = Vec::new();
    let mut gpu = Vec::new();
    let mut cmd = Vec::new();
    let (mut vertex_count, mut batch_count, mut palette_count) = (0u32, 0usize, 0u32);

    for number in 0..shapes.count {
        let failed = |e: String| format!("shape {number}: {e}");
        let shape = shapes.read(number, vertices).map_err(failed)?;
        let built = build(&shape, vertices, facts).map_err(failed)?;
        let layout = match layouts.iter().position(|l| *l == built.layout) {
            Some(n) => n,
            None => {
                layouts.push(built.layout.clone());
                layouts.len() - 1
            }
        };
        if facts.source_positions {
            let bad = |p: &u16| u32::from(*p) >= facts.vertex_count;
            if built.source_positions.iter().any(bad) {
                return Err(failed("it uses positions that INF1 doesn't count".into()));
            }
            let bytes = built.source_positions.iter().flat_map(|p| p.to_le_bytes());
            source_positions.extend(bytes);
        }

        let count = built.vertices.len() / built.layout.stride();
        let attrs = shape.attrs & !(1 << NBT) | u32::from(shape.has(NBT)) << NBT_BIT;
        let mut w32 = |v: u32| shape_table.extend(v.to_le_bytes());
        w32(gpu.len() as u32);
        w32(vertex_count);
        w32(count as u32 | (layout as u32) << 16);
        w32(batch_count as u32 & 0xFFFF | (built.batches.len() as u32) << 16);
        w32(attrs);
        w32(u32::from(shape.mtx_type) | (shape.groups.len() as u32) << 16);
        for v in sphere(&shape, vertices, &built) {
            w32(v.to_bits());
        }

        gpu.extend(&built.vertices);
        pad(&mut gpu);
        vertex_count += count as u32;
        batch_count += built.batches.len();
        // Before any of the 16-bit fields could wrap: each shape's own counts fit.
        if batch_count > 0xFFFF {
            return Err("over 65,535 batches".into());
        }
        for b in &built.batches {
            let (primitive, indices) = b.choose();
            let mut w32 = |v: u32| batch_table.extend(v.to_le_bytes());
            w32(cmd.len() as u32);
            w32(indices.len() as u32);
            w32(palette_count);
            w32(b.first_group as u32 | (b.groups as u32) << 16);
            w32(b.palette.len() as u32 | u32::from(primitive) << 16);
            palette_count += b.palette.len() as u32;
            palette.extend(b.palette.iter().flat_map(|m| m.to_le_bytes()));
            put_segment(primitive, indices, &mut cmd);
        }
        if gpu.len() > MAX_GPU || cmd.len() > MAX_GPU {
            return Err("the model needs over 64 MB".into());
        }
    }
    pad(&mut cmd);

    let layout_table: Vec<u8> = layouts.iter().flat_map(|l| l.0).collect();
    let tables = [
        &shape_table,
        &layout_table,
        &batch_table,
        &palette,
        &source_positions,
    ];
    let mut at = HEADER;
    let mut offsets = Vec::new();
    for t in tables {
        offsets.push(at as u32);
        at += t.len();
    }
    let size = at.next_multiple_of(ALIGN) as u32;

    let mut cpu = Vec::with_capacity(size as usize);
    let mut w32 = |v: u32| cpu.extend(v.to_le_bytes());
    w32(MAGIC);
    w32(u32::from(VERSION) | (HEADER as u32) << 16);
    w32(if facts.source_positions {
        HAS_SRC_POS
    } else {
        0
    });
    w32(size);
    w32(gpu.len() as u32);
    w32(cmd.len() as u32);
    offsets[..4].iter().for_each(|o| w32(*o));
    w32(palette_count);
    w32(shapes.count as u32 | (layouts.len() as u32) << 16);
    w32(batch_count as u32 | u32::from(facts.draw_matrices) << 16);
    w32(if facts.source_positions {
        offsets[4]
    } else {
        0
    });
    w32(vertex_count);
    w32(facts.vertex_count);
    for attr in [POS, NRM] {
        vertices.first(attr).iter().for_each(|v| w32(v.to_bits()));
    }
    w32(0);
    w32(0);
    tables.into_iter().for_each(|t| cpu.extend(t));
    pad(&mut cpu);
    Ok(Mesh { cpu, gpu, cmd })
}
