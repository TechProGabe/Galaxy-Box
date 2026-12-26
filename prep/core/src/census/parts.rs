//! What the files inside each archive take, and what is there more than once (M11): each file for the CPU with its size when packed, and
//! the pictures, shapes and draws by what they hold. `tools/stage_parts.py` adds it up for every stage.
//!
//! Equal contents have equal numbers, counted from 1 in the order they were found. The numbers say nothing about the contents.

use std::collections::{BTreeMap, HashMap, HashSet};
use std::fmt::Write;

use super::less::{self, Less, Normals};
use super::{block, le16, le32};
use crate::conv::tex::record::{Record, MAGIC as TEXTURE_MAGIC, RECORD_SIZE};
use crate::conv::Output;
use crate::pack::format::{Kind, FLAG_GPU};
use crate::pack::sha1::{sha1, Digest};
use crate::squeeze;

/// Places in a model's or picture file's parts for the GPU, which come right after it.
#[derive(Default)]
struct Waiting {
    path: String,
    pixels: Vec<(usize, usize)>,
    shapes: Vec<(usize, usize)>,
    draws: Vec<(usize, usize)>,
}

#[derive(Default)]
pub(super) struct Parts {
    numbers: HashMap<Digest, usize>,
    /// Packed sizes by the content's number.
    packed: BTreeMap<usize, [usize; 3]>,
    waiting: Waiting,
    list: String,
    unread: u64,
    /// Of all files: collision, joint animations, tables. How many, and the sums.
    pub less: [(usize, Less); 3],
    pub normals: Normals,
}

impl Parts {
    /// The next file of the disc.
    pub fn begin(&mut self, path: &str) {
        let _ = writeln!(self.list, "in {path}");
    }

    fn number(&mut self, data: &[u8]) -> usize {
        let next = self.numbers.len() + 1;
        *self.numbers.entry(sha1(data)).or_insert(next)
    }

    /// A converted file. `whole` is the disc's file that it is in.
    pub fn add(&mut self, whole: &str, o: &Output) {
        if matches!(o.kind, Kind::MOVIE | Kind::STREAM) {
            return;
        }
        let name = o.path.strip_prefix(whole).unwrap_or(&o.path);
        let name = name.strip_prefix('/').unwrap_or(name).to_string();
        let name = if name.is_empty() { "." } else { &name };
        let number = self.number(&o.data);
        if o.flags & FLAG_GPU != 0 {
            let _ = writeln!(self.list, "gpu {} {number} {name}", o.data.len());
            return self.of_the_gpu(o, name);
        }
        let [lz4, deflate, yaz0] = *self.packed.entry(number).or_insert_with(|| {
            let (lz4, zlib) = (squeeze::lz4(&o.data), squeeze::deflate(&o.data));
            [lz4.len(), zlib, squeeze::yaz0(&o.data).len()]
        });
        let _ = writeln!(
            self.list,
            "cpu {} {lz4} {deflate} {yaz0} {number} {name}",
            o.data.len()
        );
        self.could_be_less(o, name);
        self.waiting = Waiting {
            path: o.path.clone(),
            pixels: pixels(&o.data),
            ..Waiting::default()
        };
        match o.kind {
            Kind::MODEL => {
                if let Some(mesh) = block(&o.data, b"MSH1").and_then(|b| b.get(32..)) {
                    match runs(mesh) {
                        Some((shapes, draws)) => {
                            self.waiting.shapes = shapes;
                            self.waiting.draws = draws;
                        }
                        None => self.unread += 1,
                    }
                }
            }
            Kind::COLLISION if name.to_ascii_lowercase().ends_with(".kcl") => {
                match collision(&o.data) {
                    Some(line) => {
                        let _ = writeln!(self.list, "kcl {line} {name}");
                    }
                    None => self.unread += 1,
                }
            }
            _ => {}
        }
    }

    /// Files of the kinds that less.rs counts.
    fn could_be_less(&mut self, o: &Output, name: &str) {
        let end = name.to_ascii_lowercase();
        let (kind, what, found) = match o.kind {
            Kind::COLLISION if end.ends_with(".kcl") => {
                let (less, normals) = less::normals(&o.data).unzip();
                self.normals.add(normals.unwrap_or_default());
                (0, "normals", less)
            }
            Kind::ANIMATION if end.ends_with(".bck") => (1, "keys", less::keys(&o.data)),
            Kind::TABLE => (2, "columns", less::columns(&o.data)),
            _ => return,
        };
        // Tables without rows and animations without keys have nothing to count
        let Some(less) = found else {
            return;
        };
        let (count, all) = &mut self.less[kind];
        *count += 1;
        all.now += less.now;
        all.first += less.first;
        all.second += less.second;
        let _ = writeln!(
            self.list,
            "less {what} {} {} {} {name}",
            less.now, less.first, less.second
        );
    }

    fn of_the_gpu(&mut self, o: &Output, name: &str) {
        let Some(part) = o.path.strip_prefix(&self.waiting.path) else {
            return;
        };
        let (what, places) = match part {
            "/pixels" => ("picture", &mut self.waiting.pixels),
            "/vertices" => ("shape", &mut self.waiting.shapes),
            "/commands" => ("draw", &mut self.waiting.draws),
            _ => return,
        };
        for (at, size) in std::mem::take(places) {
            match o.data.get(at..at.saturating_add(size)) {
                Some(data) => {
                    let number = self.number(data);
                    let _ = writeln!(self.list, "{what} {size} {number} {name}");
                }
                None => self.unread += 1,
            }
        }
    }

    pub fn list(&self) -> String {
        format!(
            "# From gxprep census, for tools/stage_parts.py. Bytes, and numbers that are equal where the contents are\n\
             # in: a file of the disc; what follows is inside it (. is the file itself)\n\
             # cpu: bytes, as LZ4, as zlib, as Yaz0, number, name\n\
             # gpu: bytes, number, name\n\
             # picture, shape (its vertices), draw (its commands): bytes, number, the part they are in\n\
             # kcl: bytes of corners, of different ones, of normals, of different ones, of those that 16 bits hold exactly, of triangles, of\n\
             #      the tree with its lists, name\n\
             # less: what it is about, bytes, bytes in the first way of census/less.rs, in the second, name\n\
             # {} parts could not be read\n{}",
            self.unread, self.list
        )
    }
}

/// Offset and size of each picture that the records in a file name, once each.
fn pixels(data: &[u8]) -> Vec<(usize, usize)> {
    let mut out = Vec::new();
    let mut at = 0;
    while at + RECORD_SIZE <= data.len() {
        let record = (data[at..at + 4] == TEXTURE_MAGIC).then(|| Record::parse(&data[at..]));
        if let Some(Ok(r)) = record {
            out.push((r.pixel_offset as usize, r.pixel_size as usize));
            at += RECORD_SIZE;
        } else {
            at += 4;
        }
    }
    out.sort_unstable();
    out.dedup();
    out
}

type Runs = Vec<(usize, usize)>;

/// Offset and size of each shape's vertices and of each draw's commands (`include/gxb/mesh.h`).
fn runs(mesh: &[u8]) -> Option<(Runs, Runs)> {
    let (shapes_at, layouts_at) = (le32(mesh, 24)? as usize, le32(mesh, 28)? as usize);
    let mut shapes = Vec::new();
    for i in 0..usize::from(le16(mesh, 44)?) {
        let shape = shapes_at + i * 40;
        let layout = layouts_at + usize::from(le16(mesh, shape + 10)?) * 48;
        let size = usize::from(le16(mesh, shape + 8)?) * usize::from(*mesh.get(layout)?);
        if size > 0 {
            shapes.push((le32(mesh, shape)? as usize, size));
        }
    }
    let batches_at = le32(mesh, 32)? as usize;
    let mut starts = Vec::new();
    for i in 0..usize::from(le16(mesh, 48)?) {
        starts.push(le32(mesh, batches_at + i * 20)? as usize);
    }
    starts.sort_unstable();
    starts.dedup();
    let ends = starts
        .iter()
        .skip(1)
        .copied()
        .chain([le32(mesh, 20)? as usize]);
    let draws = starts.iter().zip(ends);
    let draws = draws.map(|(from, to)| (*from, to.saturating_sub(*from)));
    Some((shapes, draws.collect()))
}

/// The parts of a converted KCL file (`conv/kcl.rs`).
fn collision(data: &[u8]) -> Option<String> {
    let at = |i: usize| Some(le32(data, i * 4)? as usize & !1);
    let (corners, normals, triangles, tree) = (at(0)?, at(1)?, at(2)? + 16, at(3)?);
    let different = |part: &[u8]| 12 * part.chunks_exact(12).collect::<HashSet<_>>().len();
    let (c, n) = (data.get(corners..normals)?, data.get(normals..triangles)?);
    let exact = |v: &[u8]| {
        let numbers = v
            .chunks_exact(4)
            .map(|b| f32::from_le_bytes([b[0], b[1], b[2], b[3]]));
        let numbers: Vec<f32> = numbers.collect();
        [32767.0, 32768.0, 16384.0]
            .iter()
            .any(|one: &f32| numbers.iter().all(|x| (x * one).round() / one == *x))
    };
    let short = 12 * n.chunks_exact(12).filter(|v| exact(v)).count();
    Some(format!(
        "{} {} {} {} {short} {} {}",
        c.len(),
        different(c),
        n.len(),
        different(n),
        tree.checked_sub(triangles)?,
        data.len().checked_sub(tree)?
    ))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn output(path: &str, kind: Kind, flags: u8, data: Vec<u8>) -> Output {
        Output {
            path: path.into(),
            kind,
            flags,
            data,
        }
    }

    fn lines(parts: &Parts) -> Vec<String> {
        let list = parts.list();
        let lines = list.lines().filter(|l| !l.starts_with('#'));
        lines.map(str::to_string).collect()
    }

    #[test]
    fn equal_files_have_one_number() {
        let mut parts = Parts::default();
        for archive in ["A.arc", "B.arc"] {
            parts.begin(archive);
            let path = format!("{archive}/Run.bck");
            parts.add(archive, &output(&path, Kind::ANIMATION, 0, vec![9; 1000]));
        }
        let lines = lines(&parts);
        assert_eq!(lines[0], "in A.arc");
        assert!(lines[1].starts_with("cpu 1000 ") && lines[1].ends_with(" 1 Run.bck"));
        assert_eq!(lines[1], lines[3]);
    }

    #[test]
    fn shapes_and_draws() {
        // Two shapes of three vertices with 8 bytes, and three draws in 96 bytes of commands
        let mut mesh = vec![0u8; 96 + 2 * 40 + 48 + 3 * 20];
        let mut put = |at: usize, v: u32| mesh[at..at + 4].copy_from_slice(&v.to_le_bytes());
        for (at, v) in [
            (20, 96),
            (24, 96),
            (28, 176),
            (32, 224),
            (44, 2 | 1 << 16),
            (48, 3),
        ] {
            put(at, v);
        }
        for (at, v) in [
            (96 + 8, 3),
            (136, 32),
            (136 + 8, 3),
            (176, 8),
            (244, 32),
            (264, 64),
        ] {
            put(at, v);
        }
        let mut block = b"1HSM".to_vec();
        block.extend(((32 + mesh.len()) as u32).to_le_bytes());
        block.resize(32, 0);
        block.extend(&mesh);
        let mut model = vec![0; 32];
        model[12] = 1;
        model.extend(block);
        let mut parts = Parts::default();
        let mut commands = vec![1; 96];
        commands[64] = 2;
        parts.add("m.arc", &output("m.arc/m.bdl", Kind::MODEL, 0, model));
        let vertices = output("m.arc/m.bdl/vertices", Kind::MODEL, FLAG_GPU, vec![5; 64]);
        parts.add("m.arc", &vertices);
        let commands = output("m.arc/m.bdl/commands", Kind::MODEL, FLAG_GPU, commands);
        parts.add("m.arc", &commands);
        assert_eq!(
            lines(&parts)[1..],
            [
                "gpu 64 2 m.bdl/vertices",
                "shape 24 3 m.bdl/vertices",
                "shape 24 3 m.bdl/vertices",
                "gpu 96 4 m.bdl/commands",
                "draw 32 5 m.bdl/commands",
                "draw 32 5 m.bdl/commands",
                "draw 32 6 m.bdl/commands",
            ]
        );
        assert_eq!(parts.unread, 0);
        // Damaged ones are counted and don't stop anything
        assert_eq!(runs(&mesh[..200]), None);
    }

    #[test]
    fn a_collision() {
        let mut data = vec![0; 56];
        for (i, at) in [56u32 | 1, 56 + 36, 56 + 60 - 16, 56 + 60 + 16]
            .iter()
            .enumerate()
        {
            data[i * 4..i * 4 + 4].copy_from_slice(&at.to_le_bytes());
        }
        let corners = [1f32, 2.0, 3.0, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0];
        let normals = [0f32, 1.0, 0.0, 0.123_456_79, 0.2, 0.3];
        data.extend(corners.iter().chain(&normals).flat_map(|v| v.to_le_bytes()));
        data.extend([0; 16 + 30]);
        assert_eq!(collision(&data).as_deref(), Some("36 24 24 24 12 16 30"));
        assert_eq!(collision(&data[..100]), None);
    }
}
