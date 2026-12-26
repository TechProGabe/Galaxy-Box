//! Pictures in all of GX's texture formats, and the files that hold them: `.bti` and `.tpl`.

use super::{hash31, short, Big};

/// GX's numbers of the formats, by the names used here.
pub const FORMATS: [(&str, u8); 11] = [
    ("i4", 0),
    ("i8", 1),
    ("ia4", 2),
    ("ia8", 3),
    ("rgb565", 4),
    ("rgb5a3", 5),
    ("rgba8", 6),
    ("c4", 8),
    ("c8", 9),
    ("c14x2", 10),
    ("cmpr", 14),
];

/// Two colors in squares. Every name has its own colors, so that a picture on a screen can be told from another.
#[derive(Clone)]
pub struct Picture {
    pub format: u8,
    pub width: u16,
    pub height: u16,
    pub levels: u8,
    /// Many shades in every block of texels, so that the PC tool can't compress it without a loss.
    pub shaded: bool,
    colors: [[u8; 4]; 2],
}

const PALETTE: u16 = 16;

fn rgb565([r, g, b, _]: [u8; 4]) -> u16 {
    u16::from(r >> 3) << 11 | u16::from(g >> 2) << 5 | u16::from(b >> 3)
}

fn rgb5a3([r, g, b, a]: [u8; 4]) -> u16 {
    if a == 255 {
        return 0x8000 | u16::from(r >> 3) << 10 | u16::from(g >> 3) << 5 | u16::from(b >> 3);
    }
    let four = |v: u8| u16::from(v >> 4);
    u16::from(a >> 5) << 12 | four(r) << 8 | four(g) << 4 | four(b)
}

impl Picture {
    pub fn new(name: &str, format: &str, width: u16, height: u16) -> Self {
        let known = FORMATS.iter().find(|f| f.0 == format);
        let format = known
            .unwrap_or_else(|| panic!("no texture format {format}"))
            .1;
        let hash = hash31(name);
        let bright = [hash >> 16, hash >> 8, hash].map(|v| 0x80 | v as u8);
        let dark = bright.map(|v| v / 4);
        let color = |[r, g, b]: [u8; 3]| [r, g, b, 255];
        Picture {
            format,
            width,
            height,
            levels: 1,
            shaded: false,
            colors: [color(bright), color(dark)],
        }
    }

    pub fn with_levels(mut self, levels: u8) -> Self {
        self.levels = levels;
        self
    }

    fn palette_format(&self) -> Option<u8> {
        // One palette format each: IA8, RGB565, RGB5A3.
        match self.format {
            8 => Some(0),
            9 => Some(1),
            10 => Some(2),
            _ => None,
        }
    }

    pub fn palette(&self) -> Vec<u8> {
        let mut b = Big::new();
        for i in 0..PALETTE {
            let c = self.colors[usize::from(i % 2)];
            match self.palette_format() {
                Some(0) => b.bytes(&[c[3], c[0]]),
                Some(1) => b.u16(rgb565(c)),
                Some(_) => b.u16(rgb5a3(c)),
                None => return Vec::new(),
            };
        }
        b.0
    }

    /// Which of the two colors: squares, eight along the longer side.
    fn pick(&self, level: u8, x: usize, y: usize) -> usize {
        let side = usize::from(self.width.max(self.height) >> level).div_ceil(8);
        (x / side.max(1) + y / side.max(1)) % 2
    }

    pub fn texels(&self) -> Vec<u8> {
        let mut out = Big::new();
        let (tile_w, tile_h) = match self.format {
            0 | 8 | 14 => (8, 8),
            1 | 2 | 9 => (8, 4),
            _ => (4, 4),
        };
        for level in 0..self.levels {
            let size = |v: u16| usize::from(v >> level).max(1);
            let (w, h) = (size(self.width), size(self.height));
            for y in (0..h).step_by(tile_h) {
                for x in (0..w).step_by(tile_w) {
                    self.tile(level, [x, y], [tile_w, tile_h], &mut out);
                }
            }
        }
        out.0
    }

    fn tile(&self, level: u8, [x, y]: [usize; 2], [w, h]: [usize; 2], out: &mut Big) {
        let places = (0..h).flat_map(|dy| (0..w).map(move |dx| (x + dx, y + dy)));
        let picks: Vec<usize> = places
            .clone()
            .map(|(x, y)| self.pick(level, x, y))
            .collect();
        let mut colors: Vec<[u8; 4]> = picks.iter().map(|p| self.colors[*p]).collect();
        if self.shaded {
            for (c, (x, y)) in colors.iter_mut().zip(places) {
                // Each channel in its own way.
                let part = |i: usize| 8 + (x * (3 + 2 * i) + y * (5 + i)) % 8;
                *c = [0, 1, 2, 3].map(|i| (usize::from(c[i]) * part(i) / 15) as u8);
            }
        }
        match self.format {
            0 => colors.chunks(2).for_each(|c| {
                out.bytes(&[c[0][0] & 0xF0 | c[1][0] >> 4]);
            }),
            1 => colors.iter().for_each(|c| {
                out.bytes(&[c[0]]);
            }),
            2 => colors.iter().for_each(|c| {
                out.bytes(&[c[3] & 0xF0 | c[0] >> 4]);
            }),
            3 => colors.iter().for_each(|c| {
                out.bytes(&[c[3], c[0]]);
            }),
            4 => colors.iter().for_each(|c| {
                out.u16(rgb565(*c));
            }),
            5 => colors.iter().for_each(|c| {
                out.u16(rgb5a3(*c));
            }),
            6 => {
                colors.iter().for_each(|c| {
                    out.bytes(&[c[3], c[0]]);
                });
                colors.iter().for_each(|c| {
                    out.bytes(&[c[1], c[2]]);
                });
            }
            8 => picks.chunks(2).for_each(|p| {
                out.bytes(&[(p[0] << 4 | p[1]) as u8]);
            }),
            9 => picks.iter().for_each(|p| {
                out.bytes(&[*p as u8]);
            }),
            10 => picks.iter().for_each(|p| {
                out.u16(*p as u16);
            }),
            _ => {
                // Four blocks of 4x4: two colors, then 2 bits for each texel.
                for (bx, by) in [(0, 0), (4, 0), (0, 4), (4, 4)] {
                    out.u16s(&self.colors.map(rgb565));
                    for row in 0..4 {
                        let row = &picks[(by + row) * 8 + bx..][..4];
                        out.bytes(&[row.iter().fold(0, |v, p| v << 2 | *p as u8)]);
                    }
                }
            }
        }
    }

    /// The struct in front of the texels (`ResTIMG`). Offsets count from its start.
    pub fn header(&self, palette: u32, image: u32) -> Vec<u8> {
        let mut b = Big::new();
        let format = self.palette_format();
        b.bytes(&[self.format, 0]).u16s(&[self.width, self.height]);
        b.bytes(&[1, 1, format.is_some().into(), format.unwrap_or(0)]);
        b.u16(if format.is_some() { PALETTE } else { 0 });
        b.u32(if format.is_some() { palette } else { 0 });
        let mipmaps = self.levels > 1;
        // Linear, between levels too if there are any.
        b.bytes(&[mipmaps.into(), 0, 0, 0, if mipmaps { 5 } else { 1 }, 1]);
        b.bytes(&[0, (self.levels - 1) * 8, self.levels, 0]);
        b.u16(0).u32(image);
        b.0
    }

    pub fn bti(&self) -> Vec<u8> {
        let palette = self.palette();
        let mut b = Big(self.header(32, 32 + palette.len() as u32));
        b.bytes(&palette).bytes(&self.texels());
        b.0
    }
}

pub fn tpl(pictures: &[Picture]) -> Vec<u8> {
    let mut b = Big::new();
    b.u32s(&[2_142_000, pictures.len() as u32, 12]);
    b.zeros(pictures.len() * 8);
    for (i, p) in pictures.iter().enumerate() {
        let palette = p.palette();
        if !palette.is_empty() {
            let at = b.len();
            b.set(12 + i * 8 + 4, at as u32);
            b.u16s(&[short(palette.len() / 2), 0]);
            b.u32(p.palette_format().unwrap_or(0).into()).u32(0);
            b.align(32);
            let data = b.len() as u32;
            b.set(at + 8, data).bytes(&palette);
        }
        let at = b.len();
        b.set(12 + i * 8, at as u32);
        b.u16s(&[p.height, p.width]).u32s(&[p.format.into(), 0]);
        b.u32s(&[0, 0, 1, 1]).f32s(&[0.0]);
        b.bytes(&[0, 0, p.levels - 1, 0]).align(32);
        let data = b.len() as u32;
        b.set(at + 8, data).bytes(&p.texels());
    }
    b.0
}
