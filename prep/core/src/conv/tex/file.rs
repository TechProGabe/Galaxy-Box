//! `.bti` files, the `ResTIMG` struct inside them (also in J3D's `TEX1` and in particle files), and `.tpl` files.

use super::exceptions::Rule;
use super::gx::{GxFormat, PaletteFormat};
use super::record::{Sampler, RECORD_SIZE};
use super::{Options, Source, TexError, TextureSet};
use crate::conv::{ConvertError, Converter, Emit, Input, Output};
use crate::pack::format::{Kind, FLAG_GPU};

/// `sizeof(ResTIMG)`.
pub const TIMG_SIZE: usize = 32;
pub const TPL_MAGIC: u32 = 2_142_000;
const TPL_MAX: usize = 4096;

const SHORT: TexError = TexError("file is cut short");

fn bytes<const N: usize>(data: &[u8], at: usize) -> Result<[u8; N], TexError> {
    at.checked_add(N)
        .and_then(|end| data.get(at..end))
        .and_then(|b| b.try_into().ok())
        .ok_or(SHORT)
}

fn be16(data: &[u8], at: usize) -> Result<u16, TexError> {
    bytes(data, at).map(u16::from_be_bytes)
}

fn be32(data: &[u8], at: usize) -> Result<u32, TexError> {
    bytes(data, at).map(u32::from_be_bytes)
}

/// Data from `at` to the end; the converter takes what it needs and checks the length.
fn tail(data: &[u8], at: usize) -> Result<&[u8], TexError> {
    data.get(at..).ok_or(SHORT)
}

fn palette(
    data: &[u8],
    at: usize,
    format: u32,
    entries: u16,
) -> Result<(PaletteFormat, &[u8]), TexError> {
    let format = PaletteFormat::from_code(format).ok_or(TexError("unknown palette format"))?;
    let colors = tail(data, at)?
        .get(..usize::from(entries) * 2)
        .ok_or(SHORT)?;
    Ok((format, colors))
}

/// A `ResTIMG` and what it points to.
#[derive(Clone, Copy, Debug)]
pub struct Bti<'a> {
    pub source: Source<'a>,
    raw: [u8; TIMG_SIZE],
}

impl<'a> Bti<'a> {
    /// Reads the struct at `at`. Its offsets count from itself: `file` is the whole file or block it lies in, as one image can
    /// be shared by several structs.
    pub fn parse(file: &'a [u8], at: usize) -> Result<Self, TexError> {
        let raw: [u8; TIMG_SIZE] = bytes(file, at)?;
        let here = &file[at..];
        let format =
            GxFormat::from_code(raw[0].into()).ok_or(TexError("unknown texture format"))?;
        let image = match be32(&raw, 0x1C)? as usize {
            0 => TIMG_SIZE,
            offset => offset,
        };
        let pal = if format.has_palette() {
            Some(palette(
                here,
                be32(&raw, 0x0C)? as usize,
                raw[9].into(),
                be16(&raw, 0x0A)?,
            )?)
        } else {
            None
        };
        // GX keeps the bias in 1/32, cut towards zero, from -4 to 3.99. The file has 1/100.
        let bias = i32::from(be16(&raw, 0x1A)? as i16) * 32 / 100;
        // The game reads both limits as signed, and GX takes 0 to 10.
        let lod = |v: u8| (v as i8).clamp(0, 80) as u8;
        Ok(Bti {
            source: Source {
                format,
                width: be16(&raw, 2)?.into(),
                height: be16(&raw, 4)?.into(),
                levels: if raw[0x10] == 0 {
                    1
                } else {
                    raw[0x18].max(1).into()
                },
                data: tail(here, image)?,
                palette: pal,
                sampler: Sampler {
                    wrap_s: raw[6],
                    wrap_t: raw[7],
                    min_filter: raw[0x14],
                    mag_filter: raw[0x15],
                    min_lod: lod(raw[0x16]),
                    max_lod: lod(raw[0x17]),
                    lod_bias: bias.clamp(-128, 127) as i8,
                },
                opaque: raw[1] == 0,
            },
            raw,
        })
    }

    /// The struct for the console: little-endian, with `image` as the offset from itself to the texture record.
    /// The palette is gone, as its colors are in the pixels.
    pub fn to_bytes(&self, image: u32) -> [u8; TIMG_SIZE] {
        let mut out = self.raw;
        for at in [0x02, 0x04, 0x1A] {
            out.swap(at, at + 1);
        }
        out[0x08..0x10].fill(0);
        out[0x1C..].copy_from_slice(&image.to_le_bytes());
        out
    }
}

/// A converted file: the part for the CPU, and the pixels for the GPU if it has any.
pub type Split = (Vec<u8>, Option<Vec<u8>>);

pub fn convert_bti(data: &[u8], opt: &Options) -> Result<Split, TexError> {
    let bti = Bti::parse(data, 0)?;
    let src = &bti.source;
    let mut out = bti.to_bytes(TIMG_SIZE as u32).to_vec();
    if opt.rule == Some(Rule::KeepGx) {
        if src.format.has_palette() {
            return Err(TexError(
                "a texture with a palette can't stay in its GX format",
            ));
        }
        let size =
            src.format
                .chain_size(src.width, src.height, src.levels.min(super::gx::MAX_LEVELS));
        out.extend_from_slice(src.data.get(..size).ok_or(SHORT)?);
        return Ok((out, None));
    }
    let mut set = TextureSet::new();
    set.convert(src, opt)?;
    let (records, pixels) = set.finish();
    out.extend(records);
    Ok((out, Some(pixels)))
}

/// One image of a `.tpl` file.
#[derive(Clone, Copy, Debug)]
pub struct TplImage<'a> {
    pub source: Source<'a>,
    bias: u32,
    edge_lod: u8,
    lods: [u8; 2],
}

/// A `.tpl` file, as nw4r layouts use them. An entry can be empty.
#[derive(Clone, Debug)]
pub struct Tpl<'a>(pub Vec<Option<TplImage<'a>>>);

impl<'a> Tpl<'a> {
    pub fn parse(data: &'a [u8]) -> Result<Self, TexError> {
        if be32(data, 0)? != TPL_MAGIC {
            return Err(TexError("not a .tpl file"));
        }
        let count = be32(data, 4)? as usize;
        let table = tail(data, be32(data, 8)? as usize)?;
        if count > TPL_MAX || count * 8 > table.len() {
            return Err(TexError("image count makes no sense"));
        }
        (0..count)
            .map(|i| {
                let (at, clut) = (
                    be32(table, i * 8)? as usize,
                    be32(table, i * 8 + 4)? as usize,
                );
                if at == 0 {
                    return Ok(None);
                }
                TplImage::parse(data, at, clut).map(Some)
            })
            .collect::<Result<_, _>>()
            .map(Tpl)
    }
}

impl<'a> TplImage<'a> {
    fn parse(data: &'a [u8], at: usize, clut: usize) -> Result<Self, TexError> {
        let head: [u8; 36] = bytes(data, at)?;
        let format =
            GxFormat::from_code(be32(&head, 4)?).ok_or(TexError("unknown texture format"))?;
        let pal = if format.has_palette() {
            if clut == 0 {
                return Err(TexError("palette is missing"));
            }
            let colors = be32(data, clut.checked_add(8).ok_or(SHORT)?)? as usize;
            let kind = be32(data, clut.checked_add(4).ok_or(SHORT)?)?;
            Some(palette(data, colors, kind, be16(data, clut)?)?)
        } else {
            None
        };
        let small = |at: usize| be32(&head, at).map(|v| u8::try_from(v).unwrap_or(0xFF));
        let bias = be32(&head, 0x1C)?;
        let lods = [head[0x21], head[0x22]];
        Ok(TplImage {
            source: Source {
                format,
                width: be16(&head, 2)?.into(),
                height: be16(&head, 0)?.into(),
                // As in the SDK: equal limits mean no mipmaps.
                levels: if lods[0] == lods[1] {
                    1
                } else {
                    u32::from(lods[1]) + 1
                },
                data: tail(data, be32(&head, 8)? as usize)?,
                palette: pal,
                sampler: Sampler {
                    wrap_s: small(0x0C)?,
                    wrap_t: small(0x10)?,
                    min_filter: small(0x14)?,
                    mag_filter: small(0x18)?,
                    min_lod: lods[0].min(10) * 8,
                    max_lod: lods[1].min(10) * 8,
                    lod_bias: bias_from_f32(bias),
                },
                // The file doesn't say.
                opaque: false,
            },
            bias,
            edge_lod: head[0x20],
            lods,
        })
    }
}

/// `(int)(bias * 32)` within GX's limits, from the bits of an `f32`. Not-a-number is 0.
fn bias_from_f32(bits: u32) -> i8 {
    let exponent = (bits >> 23 & 0xFF) as i32 - 127;
    let mantissa = bits & 0x7F_FFFF | 0x80_0000;
    if exponent == 128 && bits & 0x7F_FFFF != 0 {
        return 0;
    }
    // mantissa * 2^(exponent - 23) * 2^5
    let size = match 18 - exponent {
        s if s >= 24 => 0,
        s if s <= 16 => 128,
        s => (mantissa >> s) as i32,
    };
    let v = if bits >> 31 != 0 { -size } else { size };
    v.clamp(-128, 127) as i8
}

/// Converts a `.tpl` file: the same structs, little-endian, without palettes. `data` in each header leads to a record.
pub fn convert_tpl(data: &[u8], opt: &Options) -> Result<Split, TexError> {
    const HEAD: usize = 36;
    let tpl = Tpl::parse(data)?;
    let mut set = TextureSet::new();
    let mut images = Vec::new();
    for image in &tpl.0 {
        images.push(match image {
            Some(i) => Some((i, set.convert(&i.source, opt)?)),
            None => None,
        });
    }
    let table = 12 + images.len() * 8;
    let records_at = (table + images.iter().flatten().count() * HEAD).next_multiple_of(32);
    let mut out = Vec::new();
    let mut put = |v: usize| out.extend((v as u32).to_le_bytes());
    put(TPL_MAGIC as usize);
    put(images.len());
    put(12);
    let mut head_at = table;
    for image in &images {
        put(if image.is_some() { head_at } else { 0 });
        put(0);
        head_at += if image.is_some() { HEAD } else { 0 };
    }
    for (image, n) in images.iter().flatten() {
        let (src, s) = (&image.source, &image.source.sampler);
        out.extend((src.height as u16).to_le_bytes());
        out.extend((src.width as u16).to_le_bytes());
        for v in [
            src.format as u32,
            (records_at + n * RECORD_SIZE) as u32,
            s.wrap_s.into(),
            s.wrap_t.into(),
            s.min_filter.into(),
            s.mag_filter.into(),
            image.bias,
        ] {
            out.extend(v.to_le_bytes());
        }
        out.extend([image.edge_lod, image.lods[0], image.lods[1], 0]);
    }
    out.resize(records_at, 0);
    let (records, pixels) = set.finish();
    out.extend(records);
    Ok((out, (!pixels.is_empty()).then_some(pixels)))
}

/// Standalone texture files. The pixels become a part called `pixels`.
pub struct TextureFile;

impl Converter for TextureFile {
    fn name(&self) -> &'static str {
        "texture"
    }

    /// By name: `.bti` has no signature.
    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["bti", "tpl"])
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let result = if input.has_extension(&["bti"]) {
            convert_bti(input.data, &Options::default().named(input.path))
        } else {
            // Layout pictures, drawn at their own size.
            let flat = Options {
                rule: input.moves.then_some(Rule::Offsets),
                ..Options::flat()
            };
            convert_tpl(input.data, &flat.named(input.path))
        };
        let (data, pixels) = result.map_err(|e| input.bad(self.name(), e.0))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::TEXTURE,
            flags: 0,
            data,
        })?;
        match pixels {
            Some(data) => emit(Output {
                path: format!("{}/pixels", input.path),
                kind: Kind::TEXTURE,
                flags: FLAG_GPU,
                data,
            }),
            None => Ok(()),
        }
    }
}
