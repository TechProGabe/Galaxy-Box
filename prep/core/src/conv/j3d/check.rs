//! `gxb_mesh_validate` and `gxb_mesh_validate_deep` from `include/gxb/mesh.h`, in Rust. Every mesh goes through this
//! before it is written, so a mistake in the converter stops the pack and not the console.

use super::mesh::{self, Mesh};

struct Bytes<'a>(&'a [u8]);

impl Bytes<'_> {
    fn u8(&self, at: usize) -> Option<usize> {
        self.0.get(at).map(|b| usize::from(*b))
    }

    fn u16(&self, at: usize) -> Option<usize> {
        let b = self.0.get(at..at.checked_add(2)?)?;
        Some(u16::from_le_bytes([b[0], b[1]]).into())
    }

    fn u32(&self, at: usize) -> Option<usize> {
        let b = self.0.get(at..at.checked_add(4)?)?;
        Some(u32::from_le_bytes([b[0], b[1], b[2], b[3]]) as usize)
    }

    fn finite(&self, at: usize, n: usize) -> bool {
        (0..n).all(|i| {
            self.u32(at + i * 4)
                .is_some_and(|v| f32::from_bits(v as u32).is_finite())
        })
    }
}

/// What the mesh has wrong, or how many triangles it draws.
pub fn check(m: &Mesh) -> Result<usize, &'static str> {
    walk(m).unwrap_or(Err("a table leaves its section"))
}

fn walk(m: &Mesh) -> Option<Result<usize, &'static str>> {
    macro_rules! ensure {
        ($ok:expr, $what:expr) => {
            if !$ok {
                return Some(Err($what));
            }
        };
    }
    let (cpu, gpu, cmd) = (Bytes(&m.cpu), Bytes(&m.gpu), Bytes(&m.cmd));
    ensure!(
        cpu.u32(0)? == mesh::MAGIC as usize
            && cpu.u16(4)? == usize::from(mesh::VERSION)
            && cpu.u16(6)? == mesh::HEADER,
        "header"
    );
    let flags = cpu.u32(8)?;
    let sizes = [m.cpu.len(), m.gpu.len(), m.cmd.len()];
    for (i, size) in sizes.iter().enumerate() {
        ensure!(
            cpu.u32(12 + i * 4)? == *size && size % mesh::ALIGN == 0,
            "section sizes"
        );
    }
    let [shapes, layouts, batches, palette] =
        [cpu.u32(24)?, cpu.u32(28)?, cpu.u32(32)?, cpu.u32(36)?];
    let palette_count = cpu.u32(40)?;
    let [shape_count, layout_count, batch_count, matrices] =
        [cpu.u16(44)?, cpu.u16(46)?, cpu.u16(48)?, cpu.u16(50)?];
    let (source, vertex_count, source_count) = (cpu.u32(52)?, cpu.u32(56)?, cpu.u32(60)?);
    let has_source = flags == mesh::HAS_SRC_POS as usize;
    ensure!(flags == 0 || has_source, "flags");
    let fits = |at: usize, n: usize, size: usize, align: usize| {
        at >= mesh::HEADER && at % align == 0 && at <= m.cpu.len() && n <= (m.cpu.len() - at) / size
    };
    ensure!(
        fits(shapes, shape_count, mesh::SHAPE, 4)
            && fits(layouts, layout_count, mesh::LAYOUT, 4)
            && fits(batches, batch_count, mesh::BATCH, 4)
            && fits(palette, palette_count, 2, 2)
            && cpu.finite(64, 6)
            && if has_source {
                fits(source, vertex_count, 2, 2)
            } else {
                source == 0
            },
        "tables"
    );

    let format = |layout: usize, slot: usize| cpu.u8(layouts + layout * mesh::LAYOUT + 4 + slot);
    for l in 0..layout_count {
        let at = layouts + l * mesh::LAYOUT;
        let mask = cpu.u16(at + 2)?;
        let (mut offset, mut count) = (0, 0);
        for slot in 0..16 {
            if !mesh::ORDER.contains(&slot) {
                ensure!(mask >> slot & 1 == 0, "layout slots");
            }
            if mask >> slot & 1 == 0 {
                let off =
                    format(l, slot)? == usize::from(mesh::OFF) && cpu.u8(at + 20 + slot)? == 0;
                ensure!(off, "layout of an absent attribute");
            }
        }
        for slot in mesh::ORDER {
            if mask >> slot & 1 == 0 {
                continue;
            }
            let f = format(l, slot)? as u8;
            let known: &[u8] = match slot {
                0 => &[mesh::S16X4, mesh::F32X3, mesh::F32X4],
                2 | 5 | 6 => &[mesh::CMP, mesh::F32X3],
                3 | 4 => &[mesh::RGBA8],
                _ => &[mesh::S16X2, mesh::F32X2],
            };
            ensure!(
                known.contains(&f) && cpu.u8(at + 20 + slot)? == offset,
                "layout"
            );
            offset += mesh::format_bytes(f);
            count += 1;
        }
        ensure!(
            mask & 1 != 0 && cpu.u8(at)? == offset && cpu.u8(at + 1)? == count,
            "layout stride"
        );
        let limit = |fixed: bool| if fixed { 31 } else { 0 };
        let s16 = format(l, 0)? == usize::from(mesh::S16X4);
        ensure!(cpu.u8(at + 36)? <= limit(s16), "position scale");
        for n in 0..8 {
            let s16 = format(l, mesh::tex_slot(n))? == usize::from(mesh::S16X2);
            ensure!(cpu.u8(at + 37 + n)? <= limit(s16), "coordinate scale");
        }
    }
    for i in 0..palette_count {
        ensure!(cpu.u16(palette + i * 2)? < matrices, "palette");
    }

    let (mut next_vertex, mut next_batch, mut drawn) = (0, 0, 0);
    for s in 0..shape_count {
        let at = shapes + s * mesh::SHAPE;
        let [vertices, first_vertex, attrs] = [cpu.u32(at)?, cpu.u32(at + 4)?, cpu.u32(at + 16)?];
        let [count, layout, first_batch, batches_here] = [
            cpu.u16(at + 8)?,
            cpu.u16(at + 10)?,
            cpu.u16(at + 12)?,
            cpu.u16(at + 14)?,
        ];
        ensure!(
            layout < layout_count
                && cpu.u8(at + 20)? <= 3
                && first_vertex == next_vertex
                && first_batch == next_batch
                && batches_here <= batch_count - next_batch
                && (batches_here != 0) == (count != 0)
                && cpu.finite(at + 24, 4),
            "shape"
        );
        let l = layouts + layout * mesh::LAYOUT;
        let position = format(layout, 0)? as u8;
        let skinned = attrs & 1 != 0;
        let wrong = if skinned { mesh::F32X3 } else { mesh::F32X4 };
        ensure!(
            slots_of(attrs) == cpu.u16(l + 2)? && position != wrong,
            "layout doesn't fit the shape"
        );
        let stride = cpu.u8(l)?;
        ensure!(
            vertices % mesh::ALIGN == 0
                && vertices <= m.gpu.len()
                && count <= (m.gpu.len() - vertices) / stride,
            "vertices"
        );
        for b in next_batch..next_batch + batches_here {
            let at = batches + b * mesh::BATCH;
            let [mut w, indices, first] = [cpu.u32(at)?, cpu.u32(at + 4)?, cpu.u32(at + 8)?];
            let [group, groups, entries] =
                [cpu.u16(at + 12)?, cpu.u16(at + 14)?, cpu.u16(at + 16)?];
            let primitive = cpu.u8(at + 18)? as u8;
            ensure!(
                (3..=mesh::MAX_INDICES).contains(&indices)
                    && (primitive == mesh::STRIP
                        || (primitive == mesh::TRIANGLES && indices % 3 == 0))
                    && groups != 0
                    && group + groups <= cpu.u16(shapes + s * mesh::SHAPE + 22)?,
                "batch"
            );
            let most = if skinned { mesh::PALETTE_MAX } else { 1 };
            ensure!(
                (1..=most).contains(&entries)
                    && first <= palette_count
                    && entries <= palette_count - first,
                "batch palette"
            );
            ensure!(w % 4 == 0, "command offset");
            let mut word = || {
                let v = cmd.u32(w);
                w += 4;
                v
            };
            let bad = "command words";
            ensure!(
                word()? == mesh::CMD_BEGIN_END as usize && word()? == usize::from(primitive),
                bad
            );
            let mut left = indices;
            while left > 0 {
                let pairs = (left / 2).min(mesh::CMD_MAX_WORDS);
                let head = match pairs {
                    0 => mesh::CMD_ELEMENT32 as usize,
                    n => mesh::CMD_ELEMENT16 as usize | n << 18,
                };
                ensure!(word()? == head, bad);
                for _ in 0..pairs.max(1) {
                    let w = word()?;
                    let both = [w & 0xFFFF, w >> 16];
                    ensure!(pairs != 0 || both[1] == 0, bad);
                    for v in &both[..if pairs == 0 { 1 } else { 2 }] {
                        ensure!(*v < count, "an index is past the vertices");
                        let vertex = vertices + v * stride;
                        let row = match position {
                            mesh::S16X4 => gpu.u16(vertex + 6)?,
                            mesh::F32X4 => {
                                let row = f32::from_bits(gpu.u32(vertex + 12)? as u32);
                                let whole = (0.0..64.0).contains(&row) && row.fract() == 0.0;
                                ensure!(whole, "matrix row");
                                row as usize
                            }
                            _ => 0,
                        };
                        ensure!(row % 3 == 0 && row / 3 < entries, "matrix row");
                    }
                }
                left -= if pairs == 0 { 1 } else { pairs * 2 };
            }
            let end = [mesh::CMD_BEGIN_END, 0, mesh::CMD_RETURN];
            for e in end {
                ensure!(word()? == e as usize, bad);
            }
            drawn += if primitive == mesh::STRIP {
                indices - 2
            } else {
                indices / 3
            };
        }
        if has_source {
            for v in first_vertex..first_vertex + count {
                ensure!(cpu.u16(source + v * 2)? < source_count, "source position");
            }
        }
        next_vertex += count;
        next_batch += batches_here;
    }
    ensure!(
        next_vertex == vertex_count && next_batch == batch_count,
        "counts don't add up"
    );
    Some(Ok(drawn))
}

fn slots_of(attrs: usize) -> usize {
    let has = |bit: usize| attrs >> bit & 1 != 0;
    let mut mask = 0;
    let mut put = |yes: bool, slot: usize| mask |= usize::from(yes) << slot;
    put(has(9), 0);
    put(has(10) || has(21), 2);
    put(has(21), 5);
    put(has(21), 6);
    put(has(11), 3);
    put(has(12), 4);
    (0..8).for_each(|n| put(has(13 + n), mesh::tex_slot(n)));
    mask
}
