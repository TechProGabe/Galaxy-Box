//! Collision: KCL, which the game reads with `KCollisionServer`.
//!
//! Four parts after a header: corners, normals, triangles, and an octree of 32-bit nodes whose leaves are lists of
//! 16-bit triangle numbers. The lists have no table of their own, so the tree has to be walked to find them.

use super::lyt::Swap;
use super::{ConvertError, Converter, Emit, Input, Output};
use crate::pack::format::Kind;

const HEADER: usize = 0x38;
const TRIANGLE: usize = 16;

pub struct Collision;

impl Converter for Collision {
    fn name(&self) -> &'static str {
        "kcl"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["kcl"])
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let data = to_little_endian(input.data).map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::COLLISION,
            flags: 0,
            data,
        })
    }
}

/// Same layout. The first offset gets bit 0 set, which means "offsets, not pointers yet": everything in the file is on
/// a multiple of 4, so neither an offset nor a pointer has that bit. `docs/prep-tool.md` has the patch that uses it.
pub fn to_little_endian(data: &[u8]) -> Result<Vec<u8>, String> {
    let mut s = Swap::new(data);
    let mut head = [0; HEADER / 4];
    for (i, h) in head.iter_mut().enumerate() {
        *h = s.u32(i * 4)?;
    }
    let [corners, normals, triangles, tree] = [0, 1, 2, 3].map(|i| head[i] as usize);
    // Triangles count from 1: the offset is one triangle too low and may point into the normals.
    let first = triangles.saturating_add(TRIANGLE);
    if [corners, normals, triangles, tree]
        .iter()
        .any(|o| o % 4 != 0)
        || corners < HEADER
        || normals < corners
        || first < normals
        || tree < first
        || tree >= data.len()
    {
        return s.fail("the parts are out of order or outside the file");
    }
    s.unread_is_zero(HEADER, corners)?;
    if (tree - first) % TRIANGLE != 0 {
        return s.fail("the triangles don't fill their part");
    }

    s.enter("corners", corners, normals);
    s.u32s(corners, (normals - corners) / 4)?;
    s.enter("normals", normals, first);
    s.u32s(normals, (first - normals) / 4)?;

    let corner_count = (normals - corners) / 12;
    let normal_count = (first - normals) / 12;
    let count = (tree - first) / TRIANGLE;
    for i in 0..count {
        let at = first + i * TRIANGLE;
        s.enter(format!("triangle {}", i + 1), at, at + TRIANGLE);
        s.u32(at)?;
        let corner = s.u16(at + 4)? as usize;
        if corner >= corner_count {
            return s.fail(format!("corner {corner} of {corner_count}"));
        }
        for n in 0..4 {
            let normal = s.u16(at + 6 + n * 2)? as usize;
            if normal >= normal_count {
                return s.fail(format!("normal {normal} of {normal_count}"));
            }
        }
        s.u16(at + 14)?; // row in the .pa table
    }

    s.enter("octree", tree, data.len());
    octree(&mut s, tree, count, &head[8..14])?;
    let used = s.used();
    let mut new = s.finish();
    // Padding after the last list.
    new.truncate(used);
    super::lyt::put_u32(&mut new, 0, corners as u32 | 1);
    Ok(new)
}

/// Follows every way `searchBlock` can take. `head`: three masks and three shifts.
fn octree(s: &mut Swap, tree: usize, triangles: usize, head: &[u32]) -> Result<(), String> {
    let [mask_x, mask_y, mask_z, shift, shift_x, shift_xy] = [0, 1, 2, 3, 4, 5].map(|i| head[i]);
    if shift > 31 {
        return s.fail(format!("cells of 2^{shift}"));
    }
    let mut children = Vec::new();
    if (shift_x, shift_xy) == (u32::MAX, u32::MAX) {
        node(s, tree, tree, triangles, &mut children)?;
    } else {
        // Cells along each axis. A mask has the bits that a coordinate inside can't have.
        let mut last = [0; 3];
        for (last, mask) in last.iter_mut().zip([mask_x, mask_y, mask_z]) {
            let size = u64::from(!mask) + 1;
            if !size.is_power_of_two() {
                return s.fail(format!("bad mask {mask:#x}"));
            }
            *last = u64::from(!mask) >> shift;
        }
        let [x, y, z] = last;
        let fits = shift_x <= 31
            && shift_xy <= 31
            && x >> shift_x == 0
            && (y << shift_x | x) >> shift_xy == 0
            && (z << shift_xy | y << shift_x | x) < (1 << 28);
        if !fits {
            return s.fail(format!("bad shifts {shift_x} and {shift_xy}"));
        }
        s.need(tree, (z << shift_xy | y << shift_x | x) as usize + 1, 4)?;
        for z in 0..=z {
            for y in 0..=y {
                for x in 0..=x {
                    let i = (z << shift_xy | y << shift_x | x) as usize;
                    node(s, tree, tree + i * 4, triangles, &mut children)?;
                }
            }
        }
    }
    for _ in 0..shift {
        // Trees may share branches. One that turns up again on a deeper level is looked at again, for its depth.
        children.sort_unstable();
        children.dedup();
        for block in std::mem::take(&mut children) {
            s.need(block, 8, 4)?;
            // The first reader finds nothing read, so blocks never overlap and there can't be too many.
            let new = s.mark(block);
            for i in 0..8 {
                if s.first_u32(block + i * 4)?.1 != new {
                    return s.fail(format!("blocks overlap at {block:#x}"));
                }
                node(s, block, block + i * 4, triangles, &mut children)?;
            }
        }
    }
    if !children.is_empty() {
        return s.fail("deeper than its cells are big");
    }
    Ok(())
}

/// `block` is what the offset in the node counts from.
fn node(
    s: &mut Swap,
    block: usize,
    at: usize,
    triangles: usize,
    children: &mut Vec<usize>,
) -> Result<(), String> {
    let value = s.u32(at)?;
    let to = block.saturating_add((value & 0x7FFF_FFFF) as usize);
    if value >> 31 == 0 {
        if to % 4 != 0 {
            return s.fail(format!("node {at:#x} points to {to:#x}"));
        }
        children.push(to);
        return Ok(());
    }
    // A leaf points one entry before its list. The game never reads that entry, and it can be part of something else.
    for entry in (to.saturating_add(2)..).step_by(2) {
        let (triangle, first) = s.first_u16(entry)?;
        if triangle as usize > triangles {
            return s.fail(format!("triangle {triangle} of {triangles} at {entry:#x}"));
        }
        // Seen before: another list that ends the same way.
        if triangle == 0 || !first {
            break;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::super::bcsv::tests::Random;
    use super::super::convert;
    use super::super::lyt::tests::{check, error, Big, Reader};
    use super::*;

    /// One cell of the octree: triangle numbers, or eight smaller cells.
    #[derive(Clone)]
    enum Cell {
        List(Vec<u16>),
        Split(Vec<Cell>),
    }

    impl Cell {
        fn random(random: &mut Random, triangles: u32, depth: u32) -> Cell {
            if depth > 0 && random.next(3) == 0 {
                return Cell::Split(
                    (0..8)
                        .map(|_| Cell::random(random, triangles, depth - 1))
                        .collect(),
                );
            }
            let count = random.next(4);
            Cell::List(
                (0..count)
                    .map(|_| 1 + random.next(triangles) as u16)
                    .collect(),
            )
        }

        /// The list at a place inside the cell of size `1 << shift`.
        fn at(&self, shift: u32, [x, y, z]: [u32; 3]) -> &[u16] {
            match self {
                Cell::List(l) => l,
                Cell::Split(cells) => {
                    let s = shift - 1;
                    let i = (z >> s & 1) << 2 | (y >> s & 1) << 1 | (x >> s & 1);
                    cells[i as usize].at(s, [x, y, z])
                }
            }
        }
    }

    /// Writes nodes, then all lists. Offsets count from the start of the block that holds the node.
    fn write_tree(b: &mut Big, roots: &[Cell]) {
        let start = b.len();
        let mut lists = Vec::new();
        let mut blocks = vec![(start, roots.to_vec())];
        b.zeros(roots.len() * 4);
        while let Some((block, cells)) = blocks.pop() {
            for (i, c) in cells.iter().enumerate() {
                match c {
                    Cell::List(l) => lists.push((block, block + i * 4, l.clone())),
                    Cell::Split(inner) => {
                        let to = b.len();
                        b.set(block + i * 4, (to - block) as u32).zeros(32);
                        blocks.push((to, inner.clone()));
                    }
                }
            }
        }
        // The first list's unread entry is the end of the last node.
        for (block, node, list) in lists {
            let to = b.len() - 2;
            b.set(node, (to - block) as u32 | 1 << 31);
            b.u16s(&list).u16(0);
        }
        b.align(4).zeros(8);
    }

    /// 64 units along each axis, in cells of 32.
    const MASK: u32 = !63;

    fn sample(roots: &[Cell], triangles: u16) -> Vec<u8> {
        let mut b = Big::default();
        let normals = HEADER + 4 * 12;
        let first = normals + 6 * 12;
        // The triangle that doesn't exist lies over the last normals.
        let tree = first + triangles as usize * TRIANGLE;
        b.u32s(&[HEADER, normals, first - TRIANGLE, tree].map(|v| v as u32));
        b.f32s(&[40.0, -10.0, -20.0, -30.0]);
        if roots.len() == 1 {
            b.u32s(&[MASK, MASK, MASK, 6, u32::MAX, u32::MAX]);
        } else {
            b.u32s(&[MASK, MASK, MASK, 5, 1, 2]);
        }
        b.floats(4 * 3 + 6 * 3);
        for i in 0..triangles {
            b.f32s(&[i as f32 + 0.5]);
            b.u16s(&[i % 4, i % 6, 1, 2, 5, 0x100 + i]);
        }
        assert_eq!(b.len(), tree);
        write_tree(&mut b, roots);
        b.0
    }

    /// `KCollisionServer::setData` with the patch from the doc, and `searchBlock`.
    struct Server<'a> {
        r: Reader<'a>,
        parts: [usize; 4],
    }

    impl<'a> Server<'a> {
        fn new(data: &'a [u8], little: bool) -> Self {
            let r = Reader::new(data, little);
            let mut parts = [0, 4, 8, 12].map(|at| r.u32(at));
            if little {
                assert_eq!(parts[0] & 1, 1);
                parts[0] -= 1;
            }
            Server { r, parts }
        }

        fn list(&self, [x, y, z]: [u32; 3]) -> Vec<u16> {
            let head = |i: usize| self.r.u32(0x2C + i * 4) as u32;
            let (mut shift, shift_x, shift_xy) = (head(0), head(1), head(2));
            let mut block = self.parts[3];
            let mut offset = 0;
            if (shift_x, shift_xy) != (u32::MAX, u32::MAX) {
                let [x, y, z] = [x, y, z].map(|v| (v >> shift) as usize);
                offset = (z << shift_xy | y << shift_x | x) * 4;
            }
            loop {
                let node = self.r.u32(block + offset);
                if node >> 31 == 1 {
                    let mut at = block + (node & 0x7FFF_FFFF);
                    let mut list = Vec::new();
                    loop {
                        at += 2;
                        match self.r.u16(at) {
                            0 => return list,
                            t => list.push(t as u16),
                        }
                    }
                }
                block += node;
                shift = shift.checked_sub(1).unwrap();
                let i = (z >> shift & 1) << 2 | (y >> shift & 1) << 1 | (x >> shift & 1);
                offset = i as usize * 4;
            }
        }
    }

    fn see(data: &[u8], little: bool) -> Vec<u32> {
        let mut s = Server::new(data, little);
        let [corners, normals, triangles, tree] = s.parts;
        s.r.see_u32s(16, 10);
        // `getTriangleNum` and what every test on a triangle reads.
        let count = (tree - (triangles + TRIANGLE)) / TRIANGLE;
        for i in 1..=count {
            let t = triangles + i * TRIANGLE;
            s.r.see_u32s(t, 1);
            s.r.see_u16s(t + 4, 6);
            s.r.see_u32s(corners + s.r.u16(t + 4) * 12, 3);
            for n in 0..4 {
                s.r.see_u32s(normals + s.r.u16(t + 6 + n * 2) * 12, 3);
            }
        }
        // Eight places along each axis, of all that the masks let through.
        let places = |mask: usize| {
            let last = !(s.r.u32(mask) as u32);
            [0, 1, 2, 3, 4, 5, 6, 7].map(|i| last / 8 * i + last % 8)
        };
        let axes = [0x20, 0x24, 0x28].map(places);
        let mut lists = Vec::new();
        for x in axes[0] {
            for y in axes[1] {
                for z in axes[2] {
                    lists.push(s.list([x, y, z]));
                }
            }
        }
        for l in lists {
            s.r.see(l.len());
            l.iter().for_each(|t| s.r.see(*t as usize));
        }
        s.r.seen
    }

    fn split(lists: [&[u16]; 8]) -> Cell {
        Cell::Split(lists.map(|l| Cell::List(l.to_vec())).to_vec())
    }

    #[test]
    fn collision_reads_the_same() {
        let inner = split([&[1], &[2], &[], &[3, 1], &[1], &[], &[2], &[3]]);
        let old = sample(&[inner], 3);
        let new = check(&old, to_little_endian, see);
        assert_eq!(new[..8], [0x39, 0, 0, 0, 0x68, 0, 0, 0]);
        assert_eq!(new[0x20..0x24], [0xC0, 0xFF, 0xFF, 0xFF]);
        // Only the padding went.
        assert!(old.len() - new.len() >= 8 && old[new.len()..].iter().all(|b| *b == 0));
        let first = 0x38 + 48 + 72;
        assert_eq!(new[first..first + 6], [0, 0, 0, 0x3F, 0, 0]);
        assert_eq!(new[first + 14..first + 16], [0, 1]);
    }

    #[test]
    fn every_cell_finds_its_triangles() {
        let mut random = Random(3);
        for n in 0..60 {
            let roots = if n % 3 == 0 { 1 } else { 8 };
            let cells: Vec<_> = (0..roots)
                .map(|_| Cell::random(&mut random, 9, 4))
                .collect();
            let old = sample(&cells, 9);
            let new = to_little_endian(&old).unwrap();
            let [big, little] = [Server::new(&old, false), Server::new(&new, true)];
            for i in 0..16 * 16 * 16u32 {
                let place = [i & 15, i >> 4 & 15, i >> 8].map(|v| v * 4);
                let want = if roots == 1 {
                    cells[0].at(6, place)
                } else {
                    let [x, y, z] = place.map(|v| (v >> 5) as usize);
                    cells[z << 2 | y << 1 | x].at(5, place)
                };
                assert_eq!(little.list(place), want);
                assert_eq!(big.list(place), want);
            }
        }
    }

    #[test]
    fn lists_can_share_their_end() {
        let mut old = sample(&[split([&[1, 2], &[2], &[], &[], &[], &[], &[], &[]])], 2);
        let tree = Reader::new(&old, false).u32(12);
        let block = tree + 4;
        // The second list becomes the tail of the first.
        let node = Reader::new(&old, false).u32(block) as u32;
        old[block + 4..block + 8].copy_from_slice(&(node + 2).to_be_bytes());
        let new = check(&old, to_little_endian, see);
        assert_eq!(Server::new(&new, true).list([32, 0, 0]), [2]);
    }

    #[test]
    fn mistakes_are_named() {
        let old = sample(&[split([&[1], &[], &[], &[], &[], &[], &[], &[]])], 2);
        let grid = sample(&vec![Cell::List(vec![1]); 8], 2);
        let change = |old: &[u8], at: usize, value: u32| {
            let mut bad = Big(old.to_vec());
            bad.set(at, value);
            to_little_endian(&bad.0)
        };
        let with = |at, value| change(&old, at, value);
        let tree = Reader::new(&old, false).u32(12);
        error(with(0, 0x34), "out of order");
        error(with(12, tree as u32 + 4), "don't fill");
        error(change(&grid, 0x20, 5), "bad mask");
        error(with(0x2C, 32), "cells of 2^32");
        error(change(&grid, 0x30, 0), "bad shifts");
        // A node that leads to itself.
        error(with(tree + 4, 0), "octree: deeper");
        error(with(tree + 4, 2), "points to");
        error(with(tree + 4, 0x7FFF_FFF0), "outside");
        let first = tree - 2 * TRIANGLE;
        error(with(first + 4, 0x0004_0000), "triangle 1: corner 4 of 4");
        error(with(first + 4, 0x0000_0006), "triangle 1: normal 6 of 6");
        error(with(tree + 36, 0x0003_0000), "triangle 3 of 2");
    }

    #[test]
    fn known_by_name() {
        let old = sample(&[Cell::List(vec![1])], 1);
        let mut kinds = Vec::new();
        let emit = &mut |o: Output| {
            kinds.push(o.kind);
            Ok(())
        };
        convert(&Input::new("o/a.arc/A.KCL", &old), emit).unwrap();
        assert_eq!(kinds, [Kind::COLLISION]);
    }
}
