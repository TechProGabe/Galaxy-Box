//! How many shapes have one color for all their vertices, and what those colors take: four bytes in every vertex that could be one
//! constant for the whole shape. Only counts them.

use std::collections::BTreeMap;
use std::fmt::Write;

use super::report::table;
use super::{le16, le32};

/// The slots of the two colors in a layout (`include/gxb/mesh.h`).
const SLOTS: [usize; 2] = [3, 4];

struct Colors {
    first: usize,
    vertices: usize,
    stride: usize,
    /// Where the colors are in a vertex.
    offsets: Vec<usize>,
}

#[derive(Default, Clone, Copy)]
struct Sum {
    colors: u64,
    vertices: u64,
}

#[derive(Default)]
pub(super) struct Shapes {
    /// Of models whose vertices haven't come yet: they are the next part of the same file.
    waiting: BTreeMap<String, Vec<Colors>>,
    white: Sum,
    one: Sum,
    many: Sum,
    /// Bytes that one color for each shape would save, and the file.
    list: String,
    unread: u64,
}

impl Shapes {
    pub fn model(&mut self, path: &str, mesh: &[u8]) {
        match shapes(mesh) {
            Some(s) if s.is_empty() => {}
            Some(s) => {
                self.waiting.insert(path.into(), s);
            }
            None => self.unread += 1,
        }
    }

    pub fn vertices(&mut self, path: &str, data: &[u8]) {
        let Some(shapes) = path
            .strip_suffix("/vertices")
            .and_then(|p| self.waiting.remove(p))
        else {
            return;
        };
        let mut saved = 0;
        for s in shapes {
            for offset in &s.offsets {
                let color = |v: usize| data.get(s.first + v * s.stride + offset..)?.get(..4);
                let Some(first) = color(0) else {
                    self.unread += 1;
                    continue;
                };
                let same = (1..s.vertices).all(|v| color(v) == Some(first));
                let sum = match same {
                    true if first == [255; 4] => &mut self.white,
                    true => &mut self.one,
                    false => &mut self.many,
                };
                sum.colors += 1;
                sum.vertices += s.vertices as u64;
                if same {
                    saved += 4 * s.vertices;
                }
            }
        }
        if saved > 0 {
            let _ = writeln!(self.list, "{saved} {path}");
        }
    }

    pub fn list(&self) -> String {
        format!(
            "# bytes that one color for each shape would save, and where\n{}",
            self.list
        )
    }

    pub fn report(&self, out: &mut String) {
        let rows = [
            ("white, all of them", self.white),
            ("another color, all of them", self.one),
            ("more than one", self.many),
        ];
        let rows = rows.map(|(what, s)| {
            let bytes = 4 * s.vertices;
            [
                what.into(),
                s.colors.to_string(),
                s.vertices.to_string(),
                bytes.to_string(),
            ]
            .to_vec()
        });
        table(
            out,
            &[
                "colors of a shape's vertices",
                "shapes",
                "vertices",
                "bytes",
            ],
            rows,
        );
        if self.unread + self.waiting.len() as u64 > 0 {
            let _ = writeln!(
                out,
                "Shapes whose colors could not be read: {}\n",
                self.unread + self.waiting.len() as u64
            );
        }
    }
}

/// The shapes with vertices and colors.
fn shapes(mesh: &[u8]) -> Option<Vec<Colors>> {
    let count = usize::from(le16(mesh, 44)?);
    let (shapes_at, layouts_at) = (le32(mesh, 24)? as usize, le32(mesh, 28)? as usize);
    let mut out = Vec::new();
    for i in 0..count {
        let shape = shapes_at + i * 40;
        let layout = layouts_at + usize::from(le16(mesh, shape + 10)?) * 48;
        let present = le16(mesh, layout + 2)?;
        let byte = |at: usize| mesh.get(at).copied().map(usize::from);
        let mut offsets = Vec::new();
        for slot in SLOTS {
            if present >> slot & 1 == 1 {
                offsets.push(byte(layout + 4 + 16 + slot)?);
            }
        }
        let vertices = usize::from(le16(mesh, shape + 8)?);
        if vertices > 0 && !offsets.is_empty() {
            out.push(Colors {
                first: le32(mesh, shape)? as usize,
                vertices,
                stride: byte(layout)?,
                offsets,
            });
        }
    }
    Some(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Two shapes of three vertices, 8 bytes each: a position that nobody reads, then the color.
    fn mesh() -> Vec<u8> {
        let mut m = vec![0; 60 + 2 * 40 + 48];
        m[24] = 60;
        m[28] = 140;
        m[44] = 2;
        for (i, first) in [0u8, 32].into_iter().enumerate() {
            m[60 + i * 40] = first;
            m[60 + i * 40 + 8] = 3;
        }
        m[140] = 8;
        m[142] = 1 | 1 << 3;
        m[140 + 4 + 16 + 3] = 4;
        m
    }

    #[test]
    fn one_color_or_more() {
        let mut data = vec![0; 64];
        for v in 0..3 {
            data[v * 8] = v as u8; // the positions differ
            data[v * 8 + 4..v * 8 + 8].fill(255);
            data[32 + v * 8 + 4] = 7;
        }
        let mut s = Shapes::default();
        s.model("a", &mesh());
        s.vertices("a/vertices", &data);
        data[32 + 2 * 8 + 7] = 1;
        s.model("b", &mesh());
        s.vertices("b/vertices", &data);
        assert_eq!((s.white.colors, s.one.colors, s.many.colors), (2, 1, 1));
        assert_eq!(s.white.vertices, 6);
        assert!(s.list().ends_with("\n24 a/vertices\n12 b/vertices\n"));
        // Vertices that aren't all there are reported and don't stop anything.
        s.model("c", &mesh());
        s.vertices("c/vertices", &data[..32]);
        assert_eq!(s.unread, 1);
        s.model("d", &[0; 10]);
        assert_eq!(s.unread, 2);
    }
}
