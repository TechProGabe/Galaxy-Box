//! Textures: every GX format to an NV2A format the console uses in place.
//!
//! [`convert`] does one texture from any container. [`TextureSet`] collects the textures of a model, layout, font or
//! particle file, stores equal pixels once, and gives back the records and the pixel section. [`file`] handles
//! standalone `.bti` and `.tpl` files and the `ResTIMG` struct that models and particles share with `.bti`.
//!
//! The rules and the output format are in `docs/texture-format.md`. Integer math only: the same texture gives the same
//! bytes on every machine.

mod dxt;
pub mod exceptions;
pub mod file;
pub mod gx;
pub mod nv;
pub mod record;
pub mod resize;
pub mod score;
mod tally;

#[cfg(test)]
mod reference;
#[cfg(test)]
mod tests;

use std::collections::BTreeMap;
use std::fmt;

use crate::pack::sha1::sha1;
use exceptions::Rule;
use gx::{level_side, GxFormat, PaletteFormat, MAX_SIDE};
use nv::{NvFormat, Palette, ALIGN};
use record::{Record, Sampler, RECORD_SIZE};
use resize::Image;
use score::{Meter, Score, EXACT};

pub use file::{Bti, Tpl};
pub use tally::Tally;

/// What is wrong with a texture. Has no names in it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct TexError(pub &'static str);

impl fmt::Display for TexError {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        f.write_str(self.0)
    }
}

impl std::error::Error for TexError {}

/// A texture as the disc has it.
#[derive(Clone, Copy, Debug)]
pub struct Source<'a> {
    pub format: GxFormat,
    pub width: u32,
    pub height: u32,
    /// Mip levels in `data`, one after another, largest first.
    pub levels: u32,
    pub data: &'a [u8],
    pub palette: Option<(PaletteFormat, &'a [u8])>,
    pub sampler: Sampler,
    /// The container says the texture has no transparency, so its materials probably never look at alpha.
    pub opaque: bool,
}

impl Source<'_> {
    fn same(&self, other: &Source) -> bool {
        let key = |s: &Source| (s.format, s.width, s.height, s.levels, s.sampler, s.opaque);
        key(self) == key(other)
            && std::ptr::eq(self.data, other.data)
            && match (self.palette, other.palette) {
                (None, None) => true,
                (Some((f, p)), Some((g, q))) => f == g && std::ptr::eq(p, q),
                _ => false,
            }
    }
}

/// What to do with a size that isn't a power of two.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum OddSize {
    /// For 3D: scale to powers of two. The renderer needs to know nothing.
    Resize,
    /// For 2D drawn at its own size: keep every texel, as a linear or a padded texture. The renderer has to scale the
    /// texture coordinates (see the format doc).
    Keep,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Options {
    pub odd_size: OddSize,
    pub rule: Option<Rule>,
    /// A lossy format is taken only if color and alpha both reach this PSNR, in hundredths of a dB...
    pub min_psnr: u16,
    /// ...and no 4x4 block is below this one.
    pub min_block_psnr: u16,
    /// Leave out this many top mip levels (memory lever 8). Stops before a side goes under 8.
    pub drop_top: u32,
    /// Add a full mip chain to textures that have none. Changes how they look from afar.
    pub make_mips: bool,
}

impl Default for Options {
    fn default() -> Self {
        Options {
            odd_size: OddSize::Resize,
            rule: None,
            min_psnr: 3300,
            min_block_psnr: 2200,
            drop_top: 0,
            make_mips: false,
        }
    }
}

impl Options {
    /// For layouts and fonts.
    pub fn flat() -> Self {
        Options {
            odd_size: OddSize::Keep,
            ..Self::default()
        }
    }

    /// With the exception list applied. A texture inside a model is called `<model path>:<texture name>`.
    pub fn named(self, name: &str) -> Self {
        Options {
            // The list may know that it moves another, and the file that it is drawn as well.
            rule: match exceptions::rule_for(name) {
                Some(Rule::Offsets) if self.rule == Some(Rule::Both) => self.rule,
                listed => listed.or(self.rule),
            },
            ..self
        }
    }
}

/// A converted texture.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Texture {
    /// `pixel_offset` is 0 until the texture is in a [`TextureSet`].
    pub record: Record,
    /// Padded to a multiple of 128 bytes.
    pub pixels: Vec<u8>,
    pub score: Score,
    /// Texels that pointed past the palette and became transparent black. Not 0 means a damaged or odd file.
    pub bad_indices: u32,
    /// Bytes the kept levels, or for a texture with dropped levels all used ones, took on the Wii, with the palette.
    pub source_size: usize,
}

/// One level on its way through.
struct Level<'a> {
    image: Image,
    /// Untouched CMPR blocks of this level, if it still is one.
    cmpr: Option<&'a [u8]>,
}

/// Converts one texture. It must be a real picture: [`Rule::KeepGx`] is for whole files and is an error here. Of [`Rule::Both`] this is
/// the picture; [`TextureSet::convert`] adds the other.
pub fn convert(src: &Source, opt: &Options) -> Result<Texture, TexError> {
    if src.width == 0 || src.height == 0 || src.width > MAX_SIDE || src.height > MAX_SIDE {
        return Err(TexError("size is not 1 to 1024"));
    }
    if src.levels == 0 {
        return Err(TexError("no mip levels"));
    }
    if opt.rule == Some(Rule::KeepGx) {
        return Err(TexError("only a .bti file can stay in its GX format"));
    }
    src.sampler.check()?;

    // Levels the sampler can reach. The others only take memory.
    let chain = src.width.max(src.height).ilog2() + 1;
    let reach = if src.sampler.uses_mips() {
        u32::from(src.sampler.max_lod).div_ceil(8) + 1
    } else {
        1
    };
    let used = src.levels.min(chain).min(reach);
    let source_size = src.format.chain_size(src.width, src.height, used);
    if src.data.len() < source_size {
        return Err(TexError("pixel data is cut short"));
    }
    let palette = match (src.format.has_palette(), src.palette) {
        (false, _) => Vec::new(),
        (true, None) => return Err(TexError("palette is missing")),
        (true, Some((_, p))) if p.len() > 2 << 14 => return Err(TexError("palette is too big")),
        (true, Some((f, p))) => gx::decode_palette(f, p),
    };

    let smallest = |l: u32| level_side(src.width, l).min(level_side(src.height, l));
    let dropped = (0..opt.drop_top)
        .take_while(|d| smallest(d + 1) >= 8)
        .count() as u32;
    let first = dropped.min(used - 1);
    let mut bad_indices = 0;
    let mut levels = Vec::new();
    for l in first..used {
        let (w, h) = (level_side(src.width, l), level_side(src.height, l));
        let data = &src.data[src.format.chain_size(src.width, src.height, l)..]
            [..src.format.level_size(w, h)];
        let (texels, bad) = gx::decode_level(src.format, data, &palette, w, h)?;
        bad_indices += bad;
        levels.push(Level {
            image: Image { w, h, texels },
            cmpr: (src.format == GxFormat::Cmpr).then_some(data),
        });
    }
    if dropped > first {
        // There was no smaller level to start from.
        let mut image = levels.remove(0).image;
        for _ in first..dropped {
            image = resize::halve(&image);
        }
        levels.push(Level { image, cmpr: None });
    }

    let mut flags = 0;
    let mut resize_loss = EXACT;
    let (w, h) = (levels[0].image.w, levels[0].image.h);
    let odd = !(w.is_power_of_two() && h.is_power_of_two());
    let keep = odd && levels.len() == 1 && opt.odd_size == OddSize::Keep;
    if odd && !keep {
        flags |= record::RESIZED;
        let (pw, ph) = (resize::power_of_two(w), resize::power_of_two(h));
        let before = levels[0].image.clone();
        for (l, level) in levels.iter_mut().enumerate() {
            let l = l as u32;
            level.image = resize::resize(&level.image, level_side(pw, l), level_side(ph, l));
            level.cmpr = None;
        }
        let back = resize::resize(&levels[0].image, w, h);
        let mut meter = Meter::default();
        meter.add(&before.texels, w, &back.texels, w, w, h);
        resize_loss = meter.score().worst();
    }
    if opt.make_mips && !keep && levels.len() == 1 {
        while levels.last().is_some_and(|l| l.image.w.max(l.image.h) > 1) {
            let image = resize::halve(&levels[levels.len() - 1].image);
            levels.push(Level { image, cmpr: None });
        }
        if levels.len() > 1 {
            flags |= record::MIPS_MADE;
        }
    }

    let content = Content::of(&levels);
    if !content.opaque {
        flags |= record::HAS_ALPHA;
    }
    if content.binary {
        flags |= record::BINARY_ALPHA;
    }
    if opt.rule.is_some_and(Rule::offsets) {
        flags |= record::OFFSETS;
    }
    if opt.rule == Some(Rule::Both) {
        flags |= record::BOTH;
    }
    let best = choose(src, opt, &levels, &content, keep)?;
    if opt.rule == Some(Rule::OnlyOffsets) && best.shape.format.bends_one_way() {
        flags |= record::ONE_WAY;
    }
    let (top, _) = best.shape.top(&levels);
    let mut pixels = best.pixels;
    pixels.resize(pixels.len().next_multiple_of(ALIGN), 0);
    let mut score = best.score;
    score.resize = resize_loss;
    Ok(Texture {
        record: Record {
            format: best.shape.format,
            flags: flags | best.flags,
            levels: levels.len() as u8,
            dropped: dropped as u8,
            src_width: src.width as u16,
            src_height: src.height as u16,
            width: top.0 as u16,
            height: top.1 as u16,
            gx_format: src.format,
            palette_format: src
                .palette
                .map(|p| p.0)
                .filter(|_| src.format.has_palette()),
            palette: None,
            sampler: src.sampler,
            pixel_offset: 0,
            pixel_size: pixels.len() as u32,
        },
        pixels,
        score,
        bad_indices,
        source_size: source_size + palette.len() * 2,
    })
}

/// What the texels allow.
struct Content {
    opaque: bool,
    /// Alpha is 0 or 255.
    binary: bool,
    /// Uncompressed formats that hold every texel exactly.
    exact: Vec<NvFormat>,
}

impl Content {
    fn of(levels: &[Level]) -> Self {
        // One bit per property, for all texels at once. For single values: survives 4, 5 or 6 bits, or is 0 or 255.
        const FOUR: u8 = 1;
        const FIVE: u8 = 2;
        const SIX: u8 = 4;
        const ENDS: u8 = 8;
        let kept: [u8; 256] = std::array::from_fn(|v| {
            let v = v as u8;
            let bit = |yes: bool, bit: u8| if yes { bit } else { 0 };
            bit(v % 17 == 0, FOUR)
                | bit(gx::x5(u16::from(v >> 3)) == v, FIVE)
                | bit(gx::x6(u16::from(v >> 2)) == v, SIX)
                | bit(v == 0 || v == 255, ENDS)
        });
        let (mut red_blue, mut green, mut alpha) = (0xFF, 0xFF, 0xFF);
        // Bits that differ: between channels, from white, from solid.
        let (mut color, mut to_alpha, mut to_white, mut to_solid) = (0, 0, 0, 0);
        for [r, g, b, a] in levels.iter().flat_map(|l| &l.image.texels) {
            red_blue &= kept[usize::from(*r)] & kept[usize::from(*b)];
            green &= kept[usize::from(*g)];
            alpha &= kept[usize::from(*a)];
            color |= (r ^ g) | (r ^ b);
            to_alpha |= r ^ a;
            to_white |= !(r & g & b);
            to_solid |= !a;
        }
        let (grey, opaque, binary) = (color == 0, to_solid == 0, alpha & ENDS != 0);
        let holds = |f: &NvFormat| match f {
            NvFormat::Y8 => grey && opaque,
            NvFormat::Ay8 => grey && to_alpha == 0,
            NvFormat::A8 => to_white == 0,
            NvFormat::A8y8 => grey,
            NvFormat::R5g6b5 => opaque && red_blue & FIVE != 0 && green & SIX != 0,
            NvFormat::A1r5g5b5 => binary && red_blue & green & FIVE != 0,
            NvFormat::A4r4g4b4 => red_blue & green & alpha & FOUR != 0,
            NvFormat::A8r8g8b8 => true,
            NvFormat::Dxt1 | NvFormat::Dxt5 | NvFormat::G8b8 | NvFormat::P8 => false,
        };
        Content {
            opaque,
            binary,
            exact: NvFormat::ALL.into_iter().filter(holds).collect(),
        }
    }

    /// All four channels are equal everywhere, as in GX's I4 and I8.
    fn intensity(&self) -> bool {
        self.exact.contains(&NvFormat::Ay8)
    }
}

/// A format and a way to lay it out.
#[derive(Clone, Copy, PartialEq, Eq)]
struct Shape {
    format: NvFormat,
    linear: bool,
    padded: bool,
}

impl Shape {
    /// Stored size of level 0, and bytes of all levels.
    fn top(&self, levels: &[Level]) -> ((u32, u32), usize) {
        let (w, h) = (levels[0].image.w, levels[0].image.h);
        if self.linear {
            let bytes = self.format.pitch(w) as usize * h as usize;
            return ((w, h), bytes.next_multiple_of(ALIGN));
        }
        let (w, h) = if self.padded {
            (w.next_power_of_two(), h.next_power_of_two())
        } else {
            (w, h)
        };
        let bytes = self.format.chain_size(w, h, levels.len() as u32);
        ((w, h), bytes.next_multiple_of(ALIGN))
    }
}

struct Encoded {
    shape: Shape,
    flags: u32,
    pixels: Vec<u8>,
    score: Score,
}

/// The smallest layout of a format; the one with fast swizzled access on a tie.
fn shape(format: NvFormat, keep: bool, levels: &[Level]) -> Shape {
    let swizzled = Shape {
        format,
        linear: false,
        padded: keep,
    };
    let linear = Shape {
        format,
        linear: true,
        padded: false,
    };
    if keep && !format.is_dxt() && linear.top(levels).1 < swizzled.top(levels).1 {
        linear
    } else {
        swizzled
    }
}

fn choose(
    src: &Source,
    opt: &Options,
    levels: &[Level],
    content: &Content,
    keep: bool,
) -> Result<Encoded, TexError> {
    let go = |format: NvFormat| encode(shape(format, keep, levels), levels, content);
    if let Some(Rule::Format(format)) = opt.rule {
        return Ok(go(format));
    }
    let offsets = opt.rule.is_some_and(Rule::offsets);
    let exact_only = offsets || opt.rule == Some(Rule::Exact);
    // Copied blocks lose nothing, so there is nothing to compare: only transparent texels can force a bigger format.
    // Scaled ones came from 4 bits a texel and don't deserve more than DXT either.
    if src.format == GxFormat::Cmpr && !offsets {
        let copied = levels.iter().all(|l| l.cmpr.is_some());
        let holes = loses_hole_colors(src, levels);
        if !holes && (copied || !exact_only) {
            return Ok(go(NvFormat::Dxt1));
        } else if !exact_only {
            return Ok(go(NvFormat::Dxt5));
        }
    }

    // Smallest first; exact before lossy on a tie.
    let mut order: Vec<(usize, bool, NvFormat)> = Vec::new();
    let mut add = |format: NvFormat, lossy: bool| {
        order.push((shape(format, keep, levels).top(levels).1, lossy, format));
    };
    for f in content
        .exact
        .iter()
        .filter(|f| !offsets || f.holds_offsets())
    {
        add(*f, false);
    }
    // S is alpha, T blue and U green
    if opt.rule == Some(Rule::OnlyOffsets) && content.opaque {
        add(NvFormat::G8b8, false);
    }
    if !exact_only {
        let lossy: &[NvFormat] = if content.opaque {
            &[NvFormat::Dxt1, NvFormat::R5g6b5]
        } else if content.intensity() {
            &[NvFormat::Dxt1]
        } else if content.binary {
            &[NvFormat::Dxt5, NvFormat::A1r5g5b5]
        } else {
            &[NvFormat::Dxt5, NvFormat::A4r4g4b4]
        };
        for f in lossy.iter().filter(|f| !content.exact.contains(f)) {
            add(*f, true);
        }
    }
    order.sort_unstable();
    for (_, lossy, format) in order {
        if lossy && hopeless(format, &levels[0].image, content, opt) {
            continue;
        }
        let e = go(format);
        if !lossy || (e.score.worst() >= opt.min_psnr && e.score.block >= opt.min_block_psnr) {
            return Ok(e);
        }
    }
    Err(TexError("no format fits")) // A8R8G8B8 always does
}

/// Whether DXT1's black transparent texels would show. They do next to a visible texel, where the filter mixes them in,
/// and anywhere if the texture is meant to be drawn without alpha.
fn loses_hole_colors(src: &Source, levels: &[Level]) -> bool {
    levels.iter().any(|level| {
        let Some(data) = level.cmpr else {
            return level.image.texels.iter().any(|p| p[3] != 255);
        };
        if !dxt::has_colored_holes(data) {
            return false;
        }
        let Image { w, h, texels } = &level.image;
        let near = |at: u32, step: i32, side: u32, wrap: u8| {
            let n = at as i32 + step;
            if wrap == 1 {
                n.rem_euclid(side as i32) as u32
            } else {
                n.clamp(0, side as i32 - 1) as u32
            }
        };
        (0..*h).any(|y| {
            (0..*w).any(|x| {
                let p = texels[(y * w + x) as usize];
                p[3] == 0
                    && !dxt::is_dark(p)
                    && (src.opaque
                        || (-1..=1).any(|dy| {
                            let row = near(y, dy, *h, src.sampler.wrap_t) * w;
                            (-1..=1).any(|dx| {
                                let at = row + near(x, dx, *w, src.sampler.wrap_s);
                                texels[at as usize][3] != 0
                            })
                        }))
            })
        })
    })
}

/// Tries some blocks of the picture. If one of them is already under the limit, so is the whole. This only saves time:
/// the outcome is the same without it.
fn hopeless(format: NvFormat, image: &Image, content: &Content, opt: &Options) -> bool {
    const TRIES: u32 = 64;
    let (across, down) = (image.w / 4, image.h / 4);
    let blocks = across * down;
    if blocks < 4 * TRIES {
        return false;
    }
    (0..TRIES).any(|i| {
        // Spread over the picture without lining up with its columns.
        let n = (i * (blocks / TRIES) + i * 7 % (blocks / TRIES)).min(blocks - 1);
        let at = (n / across * 4 * image.w + n % across * 4) as usize;
        let rows = image.texels[at..].chunks(image.w as usize).take(4);
        let block: Vec<_> = rows.flat_map(|r| &r[..4]).copied().collect();
        let mut out = Vec::with_capacity(64);
        nv::encode_level(format, &block, 4, 4, false, &mut out);
        let mut got = nv::decode_level(format, &out, 4, 4, false);
        if format == NvFormat::Dxt1 && content.intensity() && !content.opaque {
            got.iter_mut().for_each(|p| p[3] = p[2]);
        }
        let mut meter = Meter::default();
        meter.add(&block, 4, &got, 4, 4, 4);
        meter.score().block < opt.min_block_psnr
    })
}

fn encode(shape: Shape, levels: &[Level], content: &Content) -> Encoded {
    let format = shape.format;
    let ((top_w, top_h), bytes) = shape.top(levels);
    let mut pixels = Vec::with_capacity(bytes);
    let mut flags = 0;
    if shape.linear {
        flags |= record::LINEAR;
    }
    if shape.padded {
        flags |= record::PADDED;
    }
    if format == NvFormat::Dxt1 && content.intensity() && !content.opaque {
        flags |= record::ALPHA_FROM_BLUE;
    }
    let mut meter = Meter::default();
    for (l, level) in levels.iter().enumerate() {
        let image = &level.image;
        let l = l as u32;
        let (w, h) = (level_side(top_w, l), level_side(top_h, l));
        let padded = shape.padded.then(|| resize::pad(image, w, h));
        let texels = &padded.as_ref().unwrap_or(image).texels;
        let start = pixels.len();
        match level.cmpr {
            Some(data) if format.is_dxt() => dxt::encode_cmpr(
                &dxt::CmprLevel {
                    data,
                    w: image.w,
                    h: image.h,
                    texels,
                    pw: w,
                    ph: h,
                },
                format,
                &mut pixels,
            ),
            _ => nv::encode_level(format, texels, w, h, shape.linear, &mut pixels),
        }
        let mut got = nv::decode_level(format, &pixels[start..], w, h, shape.linear);
        if flags & record::ALPHA_FROM_BLUE != 0 {
            got.iter_mut().for_each(|p| p[3] = p[2]);
        }
        if format == NvFormat::G8b8 {
            got.iter_mut()
                .zip(texels)
                .for_each(|(p, from)| (p[0], p[3]) = (from[0], from[3])); // left out on purpose
        }
        if format == NvFormat::Dxt1 && level.cmpr.is_some_and(dxt::has_colored_holes) {
            flags |= record::BLACK_HOLES;
        }
        meter.add(&image.texels, image.w, &got, w, image.w, image.h);
    }
    Encoded {
        shape,
        flags,
        pixels,
        score: meter.score(),
    }
}

/// Stores the sheets of a font in half the room without changing a texel, where they were kept exactly: IA4 has 8 bits and I4 has 4, but
/// the NV2A's own formats for them take 16 and 8. IA4 becomes a number into a palette, and two I4 sheets share the bytes of one.
pub fn halve_sheets(sheets: &mut [Texture]) {
    let nibbles = |t: &Texture| -> Option<Vec<u8>> {
        let r = &t.record;
        let want = match r.gx_format {
            GxFormat::I4 => NvFormat::Ay8,
            GxFormat::Ia4 => NvFormat::A8y8,
            _ => return None,
        };
        let plain = r.flags & (record::LINEAR | record::PADDED | record::RESIZED) == 0;
        if r.format != want || !plain || r.levels != 1 {
            return None;
        }
        let texels = r.decode(&t.pixels, 0).ok()?;
        let byte = |p: &gx::Rgba| ((p[3] / 17) << 4) | (p[0] / 17);
        Some(texels.iter().map(byte).collect())
    };
    let store = |t: &mut Texture, bytes: &[u8], palette: Palette| {
        let r = &mut t.record;
        (r.format, r.palette) = (NvFormat::P8, Some(palette));
        let texels: Vec<gx::Rgba> = bytes.iter().map(|b| [*b; 4]).collect();
        let (w, h) = (r.width.into(), r.height.into());
        t.pixels.clear();
        // The bytes as they are, in the order of the chip.
        nv::encode_level(NvFormat::Ay8, &texels, w, h, false, &mut t.pixels);
        t.pixels.resize(t.pixels.len().next_multiple_of(ALIGN), 0);
        r.pixel_size = t.pixels.len() as u32;
    };
    // An I4 sheet that waits for a second one of its size.
    let mut waiting: Option<(usize, Vec<u8>)> = None;
    for i in 0..sheets.len() {
        let Some(bytes) = nibbles(&sheets[i]) else {
            continue;
        };
        if sheets[i].record.gx_format == GxFormat::Ia4 {
            store(&mut sheets[i], &bytes, Palette::Ia4);
            continue;
        }
        let size = |t: &Texture| (t.record.width, t.record.height);
        match waiting.take() {
            Some((first, low)) if size(&sheets[first]) == size(&sheets[i]) => {
                let both: Vec<u8> = low
                    .iter()
                    .zip(&bytes)
                    .map(|(l, h)| l & 15 | h << 4)
                    .collect();
                store(&mut sheets[first], &both, Palette::I4Low);
                store(&mut sheets[i], &both, Palette::I4High);
            }
            _ => waiting = Some((i, bytes)),
        }
    }
}

/// The textures of one file. Pixels that are the same are stored once, but offsets, which the console changes, never with a picture, nor
/// with those that it changes in another way.
#[derive(Default)]
pub struct TextureSet<'a> {
    records: Vec<Record>,
    pixels: Vec<u8>,
    by_hash: BTreeMap<([u8; 20], u32), u32>,
    done: Vec<(Source<'a>, Options, usize)>,
}

impl<'a> TextureSet<'a> {
    pub fn new() -> Self {
        Self::default()
    }

    /// Converts a texture and returns its number in the set. The same source with the same options isn't converted
    /// again, as models often list one image under several names. [`Rule::Both`] makes two records, and the number is the first one's.
    pub fn convert(&mut self, src: &Source<'a>, opt: &Options) -> Result<usize, TexError> {
        if let Some((_, _, n)) = self.done.iter().find(|(s, o, _)| o == opt && s.same(src)) {
            return Ok(*n);
        }
        let n = self.add(convert(src, opt)?)?;
        if opt.rule == Some(Rule::Both) {
            let rule = Some(Rule::OnlyOffsets);
            self.add(convert(src, &Options { rule, ..*opt })?)?;
        }
        self.done.push((*src, *opt, n));
        Ok(n)
    }

    pub fn add(&mut self, texture: Texture) -> Result<usize, TexError> {
        let changes = texture.record.flags & (record::OFFSETS | record::ONE_WAY);
        let key = (sha1(&texture.pixels), changes);
        let offset = match self.by_hash.get(&key) {
            Some(at) => *at,
            None => {
                let at = u32::try_from(self.pixels.len())
                    .ok()
                    .filter(|at| at.checked_add(texture.record.pixel_size).is_some())
                    .ok_or(TexError("too many textures in one file"))?;
                self.by_hash.insert(key, at);
                self.pixels.extend_from_slice(&texture.pixels);
                at
            }
        };
        self.records.push(Record {
            pixel_offset: offset,
            ..texture.record
        });
        Ok(self.records.len() - 1)
    }

    pub fn len(&self) -> usize {
        self.records.len()
    }

    pub fn is_empty(&self) -> bool {
        self.records.is_empty()
    }

    /// Bytes of all records together. Each takes [`RECORD_SIZE`], in the order added.
    pub fn records_size(&self) -> usize {
        self.records.len() * RECORD_SIZE
    }

    /// The records in the order added, and the pixel section their offsets count from.
    pub fn finish(self) -> (Vec<u8>, Vec<u8>) {
        let records = self.records.iter().flat_map(Record::to_bytes).collect();
        (records, self.pixels)
    }
}
