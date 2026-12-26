//! 2D layouts (BRLYT) and their animations (BRLAN).

use super::{block, nw4r_file, short, Big};

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Kind {
    /// Nothing to see: a place for others.
    Plain,
    Bounds,
    Picture,
    Window,
    Text,
}

#[derive(Clone, Debug)]
pub struct Pane {
    pub name: String,
    pub kind: Kind,
    /// The part of a message's name that goes with this pane, up to 8 characters.
    pub user: String,
    /// Number of the pane it hangs on; the root if none.
    pub parent: Option<usize>,
}

pub struct Layout {
    pub panes: Vec<Pane>,
    pub texture: String,
    pub fonts: Vec<String>,
    /// Name, and names of panes.
    pub groups: Vec<(String, Vec<String>)>,
    /// All panes in the middle, not in rows: for a layout that the game puts where a pane of another one is.
    pub middle: bool,
}

const WHITE: [u8; 4] = [255; 4];

/// File names as `txl1` and `fnl1` have them.
fn file_list(kind: &str, files: &[String]) -> Vec<u8> {
    let mut b = Big::new();
    b.u16s(&[short(files.len()), 0]);
    let mut at = files.len() * 8;
    for f in files {
        b.u32(at as u32).bytes(&[1, 0, 0, 0]);
        at += f.len() + 1;
    }
    files.iter().for_each(|f| {
        b.text(f);
    });
    block(kind, &b)
}

/// White, with the layout's texture or, for text, without.
fn material(name: &str, textured: bool) -> Big {
    let mut b = Big::new();
    b.name(name, 20);
    // Black and white of the picture, a third register, four constants.
    b.u16s(&[0, 0, 0, 0]).u16s(&[255; 8]).bytes(&[255; 16]);
    if textured {
        // One texture, one matrix, one coordinate made with it.
        b.u32(1 | 1 << 4 | 1 << 8);
        b.u16(0).bytes(&[0, 0]);
        b.f32s(&[0.0, 0.0, 0.0, 1.0, 1.0]);
        b.bytes(&[1, 4, 30, 0]);
    } else {
        b.u32(0);
    }
    b
}

impl Layout {
    /// Number of the pane's material, or of the next one.
    fn material_of(&self, pane: usize) -> u16 {
        short(
            self.panes[..pane]
                .iter()
                .filter(|p| p.has_material())
                .count(),
        )
    }

    pub fn write(&self) -> Vec<u8> {
        let mut size = Big::new();
        size.bytes(&[1, 0, 0, 0]).f32s(&[608.0, 456.0]);
        let mut blocks = vec![block("lyt1", &size)];
        if self
            .panes
            .iter()
            .any(|p| p.kind == Kind::Picture || p.kind == Kind::Window)
        {
            blocks.push(file_list("txl1", std::slice::from_ref(&self.texture)));
        }
        if self.panes.iter().any(|p| p.kind == Kind::Text) {
            blocks.push(file_list("fnl1", &self.fonts));
        }
        let with = self.panes.iter().filter(|p| p.has_material());
        let materials: Vec<Big> = with
            .map(|p| material(&p.name, p.kind != Kind::Text))
            .collect();
        if !materials.is_empty() {
            let mut b = Big::new();
            b.u16s(&[short(materials.len()), 0]);
            let mut at = 12 + materials.len() * 4;
            for m in &materials {
                b.u32(at as u32);
                at += m.len();
            }
            materials.iter().for_each(|m| {
                b.bytes(&m.0);
            });
            blocks.push(block("mat1", &b));
        }

        let root = pane("RootPane", "", [0.0, 0.0], [608.0, 456.0]);
        blocks.push(block("pan1", &root));
        self.children(None, &mut blocks);

        let group = |name: &str, panes: &[String]| {
            let mut b = Big::new();
            b.name(name, 16).u16s(&[short(panes.len()), 0]);
            panes.iter().for_each(|p| {
                b.name(p, 16);
            });
            block("grp1", &b)
        };
        blocks.push(group("RootGroup", &[]));
        if !self.groups.is_empty() {
            blocks.push(block("grs1", &Big::new()));
            blocks.extend(self.groups.iter().map(|(name, panes)| group(name, panes)));
            blocks.push(block("gre1", &Big::new()));
        }
        nw4r_file("RLYT", 8, &blocks)
    }

    fn children(&self, parent: Option<usize>, blocks: &mut Vec<Vec<u8>>) {
        let mine: Vec<usize> = (0..self.panes.len())
            .filter(|i| self.panes[*i].parent == parent)
            .collect();
        if mine.is_empty() {
            return;
        }
        blocks.push(block("pas1", &Big::new()));
        for (place, i) in mine.into_iter().enumerate() {
            blocks.push(self.pane(i, place));
            self.children(Some(i), blocks);
        }
        blocks.push(block("pae1", &Big::new()));
    }

    fn pane(&self, i: usize, place: usize) -> Vec<u8> {
        let p = &self.panes[i];
        // In rows of four, so that nothing hides behind something else.
        let at = [
            (place % 4) as f32 * 140.0 - 210.0,
            180.0 - (place / 4 % 8) as f32 * 50.0,
        ];
        let at = if self.middle || p.parent.is_some() {
            [0.0, 0.0]
        } else {
            at
        };
        let mut b = pane(&p.name, &p.user, at, [128.0, 40.0]);
        let material = self.material_of(i);
        let corners = [0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 1.0, 1.0];
        let quad = |b: &mut Big| {
            b.bytes(&WHITE.repeat(4)).u16(material).bytes(&[1, 0]);
            b.f32s(&corners);
        };
        let kind = match p.kind {
            Kind::Plain => "pan1",
            Kind::Bounds => "bnd1",
            Kind::Picture => {
                quad(&mut b);
                "pic1"
            }
            Kind::Window => {
                // No frame: only the middle, right behind this header.
                b.f32s(&[0.0; 4]).bytes(&[0; 4]).u32s(&[0x68, 0]);
                quad(&mut b);
                "wnd1"
            }
            Kind::Text => {
                let text: Vec<u16> = p.name.encode_utf16().chain([0]).collect();
                let bytes = short(text.len() * 2);
                // Room for what the game writes into it.
                b.u16s(&[bytes.max(512), bytes, material, 0]);
                b.bytes(&[4, 0, 0, 0]).u32(0x74);
                b.bytes(&WHITE.repeat(2)).f32s(&[16.0, 20.0, 0.0, 0.0]);
                b.u16s(&text);
                "txt1"
            }
        };
        block(kind, &b)
    }
}

impl Pane {
    fn has_material(&self) -> bool {
        !matches!(self.kind, Kind::Plain | Kind::Bounds)
    }
}

/// What all panes start with.
fn pane(name: &str, user: &str, [x, y]: [f32; 2], [width, height]: [f32; 2]) -> Big {
    let mut b = Big::new();
    // Visible, placed by its middle, opaque.
    b.bytes(&[1, 4, 255, 0]).name(name, 16).name(user, 8);
    b.f32s(&[x, y, 0.0, 0.0, 0.0, 0.0, 1.0, 1.0, width, height]);
    b
}

/// How an animation changes its panes.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Change {
    In,
    Out,
    Pulse,
    /// Every type of track there is, for panes and for materials of the same name.
    Everything,
}

pub fn motion(
    change: Change,
    frames: u16,
    looped: bool,
    panes: &[String],
    textures: &[String],
) -> Vec<u8> {
    let end = f32::from(frames);
    // Kind, number, what it changes, curve.
    let curve = |target: u8, keys: &[f32]| {
        let mut b = Big::new();
        b.bytes(&[0, target, 2, 0])
            .u16s(&[short(keys.len() / 3), 0]);
        b.u32(12).f32s(keys);
        b
    };
    let steps = |keys: &[(f32, u16)]| {
        let mut b = Big::new();
        b.bytes(&[0, 0, 1, 0]).u16s(&[short(keys.len()), 0]).u32(12);
        keys.iter().for_each(|(frame, v)| {
            b.f32s(&[*frame]).u16s(&[*v, 0]);
        });
        b
    };
    let alpha = |from: f32, to: f32| curve(16, &[0.0, from, 0.0, end, to, 0.0]);
    let width = || curve(6, &[0.0, 1.0, 0.0, end / 2.0, 1.1, 0.0, end, 1.0, 0.0]);
    let of_pane: Vec<(&str, Big)> = match change {
        Change::In => vec![("RLVC", alpha(0.0, 255.0))],
        Change::Out => vec![("RLVC", alpha(255.0, 0.0))],
        Change::Pulse => vec![("RLPA", width())],
        Change::Everything => vec![
            ("RLPA", width()),
            ("RLVI", steps(&[(0.0, 1), (end, 1)])),
            ("RLVC", alpha(0.0, 255.0)),
        ],
    };
    let of_material: Vec<(&str, Big)> = match change {
        Change::Everything => vec![
            ("RLMC", curve(4, &[0.0, 0.0, 0.0, end, 255.0, 0.0])),
            ("RLTS", curve(0, &[0.0, 0.0, 0.0, end, 1.0, 0.0])),
            ("RLTP", steps(&[(0.0, 0)])),
            ("RLIM", curve(0, &[0.0, 0.0, 0.0])),
        ],
        _ => Vec::new(),
    };
    let mut contents = Vec::new();
    for (material, infos) in [(0, of_pane), (1, of_material)] {
        for name in panes.iter().filter(|_| !infos.is_empty()) {
            let mut b = Big::new();
            b.name(name, 20).bytes(&[infos.len() as u8, material, 0, 0]);
            let mut at = 24 + infos.len() * 4;
            for (_, target) in &infos {
                b.u32(at as u32);
                at += 12 + target.len();
            }
            for (kind, target) in &infos {
                b.name(kind, 4)
                    .bytes(&[1, 0, 0, 0])
                    .u32(12)
                    .bytes(&target.0);
            }
            contents.push(b);
        }
    }

    let mut b = Big::new();
    b.u16(frames).bytes(&[looped.into(), 0]);
    b.u16s(&[short(textures.len()), short(contents.len())])
        .u32(0);
    let mut at = textures.len() * 4;
    for t in textures {
        b.u32(at as u32);
        at += t.len() + 1;
    }
    textures.iter().for_each(|t| {
        b.text(t);
    });
    b.align(4);
    // Offsets count from the block's header.
    let table = b.len() + 8;
    b.set(8, table as u32);
    let mut at = table + contents.len() * 4;
    for c in &contents {
        b.u32(at as u32);
        at += c.len();
    }
    contents.iter().for_each(|c| {
        b.bytes(&c.0);
    });
    nw4r_file("RLAN", 8, &[block("pai1", &b)])
}
