//! Fonts: BRFNT, which `nw4r::ut::ResFont` uses in place. Its `Rebuild` turns the offsets into pointers and marks the
//! file as done with another signature, so that part works on the Xbox unchanged.

use super::lyt::{emit_split, open, put_u16, put_u32, Swap, FILE_HEADER};
use super::tex::file::Split;
use super::tex::gx::GxFormat;
use super::tex::record::{Sampler, RECORD_SIZE};
use super::tex::{self, Options, Source, TextureSet};
use super::{ConvertError, Converter, Emit, Input};
use crate::pack::format::Kind;

pub struct Font;

impl Converter for Font {
    fn name(&self) -> &'static str {
        "brfnt"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["brfnt"])
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let new =
            to_little_endian(input.path, input.data).map_err(|e| input.bad(self.name(), e))?;
        emit_split(input, emit, Kind::FONT, new)
    }
}

/// Header and `FontTextureGlyph` of a `TGLP` block, without its texels.
const GLYPHS: usize = 0x20;

/// Same layout, but `sheetImage` leads to a list of texture records at the end of the file, one for each sheet, and
/// `sheetSize` is the size of a record. So `sheetImage + sheet * sheetSize`, as the game computes it, is the sheet's
/// record. The pixels are a part of their own. `GLGR`, which `Rebuild` skips, is left out.
fn to_little_endian(path: &str, data: &[u8]) -> Result<Split, String> {
    let mut s = Swap::new(data);
    let blocks = open(&mut s, b"RFNT", &[0x102, 0x104])?;
    // Offsets point behind the header of a block and count from the start of the file. For each block that stays:
    // kind, that offset, the new one, and the next block in its list.
    let mut places: Vec<([u8; 4], usize, usize, usize)> = Vec::new();
    // Where in the new file each offset is, and where it pointed.
    let mut offsets: Vec<(usize, usize)> = Vec::new();
    let mut info = None;
    let mut sheets = None;
    let mut set = TextureSet::new();
    let mut end = FILE_HEADER;
    for b in &blocks {
        b.enter(&mut s);
        let body = b.at + 8;
        let new_body = end + 8;
        let mut next = 0;
        let mut size = b.size;
        match &b.kind {
            b"FINF" if info.is_none() => {
                s.bytes(body, 2)?;
                s.u16(body + 2)?;
                let encoding = s.bytes(body + 4, 4)?[3];
                if encoding > 3 {
                    return s.fail(format!("unknown encoding {encoding}"));
                }
                let mut to = [0; 3];
                for (i, to) in to.iter_mut().enumerate() {
                    *to = s.u32(body + 8 + i * 4)? as usize;
                    offsets.push((new_body + 8 + i * 4, *to));
                }
                s.bytes(body + 20, 4)?;
                info = Some(to);
            }
            b"TGLP" if sheets.is_none() => {
                glyphs(&mut s, data, path, body, &mut set)?;
                sheets = Some(new_body);
                size = GLYPHS;
            }
            b"CWDH" => {
                let (first, last) = (s.u16(body)? as usize, s.u16(body + 2)? as usize);
                next = s.u32(body + 4)? as usize;
                offsets.push((new_body + 4, next));
                if last < first {
                    return s.fail(format!("glyphs {first} to {last}"));
                }
                s.bytes(body + 8, (last - first + 1) * 3)?;
            }
            b"CMAP" => {
                let (first, last) = (s.u16(body)? as usize, s.u16(body + 2)? as usize);
                let method = s.u16(body + 4)?;
                s.u16(body + 6)?;
                next = s.u32(body + 8)? as usize;
                offsets.push((new_body + 8, next));
                if last < first {
                    return s.fail(format!("characters {first:#x} to {last:#x}"));
                }
                let count = match method {
                    0 => 1,
                    1 => last - first + 1,
                    2 => 1 + s.u16(body + 12)? as usize * 2,
                    _ => return s.fail(format!("unknown mapping method {method}")),
                };
                s.u16s(body + 12, count)?;
            }
            b"GLGR" => continue,
            b"FINF" | b"TGLP" => return s.fail("a second one"),
            _ => return s.fail("unknown section"),
        }
        places.push((b.kind, body, new_body, next));
        end += size;
    }
    let (Some(info), Some(sheets_at)) = (info, sheets) else {
        return Err("no FINF or no TGLP section".into());
    };

    // The three lists must be made of the right blocks and end.
    for (first, kind) in info.into_iter().zip([b"TGLP", b"CWDH", b"CMAP"]) {
        let name = kind.escape_ascii();
        let mut at = first;
        let mut left = places.len();
        while at != 0 {
            let Ok(i) = places.binary_search_by_key(&at, |p| p.1) else {
                return Err(format!(
                    "an offset to {name} leads to {at:#x}, where none is"
                ));
            };
            if &places[i].0 != kind || left == 0 {
                return Err(format!("the list of {name} sections is broken at {at:#x}"));
            }
            left -= 1;
            at = places[i].3;
        }
    }
    if info[0] == 0 {
        return Err("no glyphs".into());
    }

    let old = s.finish();
    let mut new = old[..FILE_HEADER].to_vec();
    for (kind, body, new_body, _) in &places {
        let i = blocks.partition_point(|b| b.at < *body);
        let size = match kind {
            b"TGLP" => GLYPHS,
            _ => blocks[i - 1].size,
        };
        new.extend(&old[body - 8..body - 8 + size]);
        put_u32(&mut new, new_body - 4, size as u32);
    }
    for (at, to) in offsets {
        // Blocks outside the lists get their offset resolved as well, so it has to lead somewhere.
        let to = match places.binary_search_by_key(&to, |p| p.1) {
            _ if to == 0 => 0,
            Ok(i) => places[i].2,
            Err(_) => return Err(format!("an offset leads to {to:#x}, where no section is")),
        };
        put_u32(&mut new, at, to as u32);
    }
    // 32 for no other reason than that `.tpl` does the same.
    new.resize(new.len().next_multiple_of(32), 0);
    put_u32(&mut new, sheets_at + 4, RECORD_SIZE as u32);
    let records_at = new.len() as u32;
    put_u32(&mut new, sheets_at + 20, records_at);
    let (records, pixels) = set.finish();
    new.extend(records);
    let size = new.len() as u32;
    put_u32(&mut new, 8, size);
    put_u16(&mut new, 14, places.len() as u16);
    Ok((new, Some(pixels)))
}

/// Converts the sheets: record `n` in the set is sheet `n`.
fn glyphs(
    s: &mut Swap,
    data: &[u8],
    path: &str,
    at: usize,
    set: &mut TextureSet,
) -> Result<(), String> {
    s.bytes(at, 4)?;
    let size = s.u32(at + 4)? as usize;
    let count = s.u16(at + 8)? as usize;
    let format = s.u16(at + 10)?;
    // Glyphs per row and column: the game divides by both.
    let (across, down) = (s.u16(at + 12)?, s.u16(at + 14)?);
    let (width, height) = (s.u16(at + 16)?, s.u16(at + 18)?);
    let texels = s.u32(at + 20)? as usize;
    let Some(gx) = GxFormat::from_code(format.into()).filter(|f| !f.has_palette()) else {
        return s.fail(format!("sheets in texture format {format}"));
    };
    if size == 0
        || size != gx.level_size(width.into(), height.into())
        || count == 0
        || across == 0
        || down == 0
    {
        return s.fail(format!(
            "{count} sheets of {size} bytes, {width}x{height} in format {format}, {across}x{down} glyphs"
        ));
    }
    s.need(texels, count, size)?;
    if texels < at + GLYPHS - 8 {
        return s.fail("the sheets start inside the header");
    }
    let mut sheets = Vec::with_capacity(count);
    let mut by_rule = false;
    for (i, sheet) in data[texels..].chunks_exact(size).take(count).enumerate() {
        let source = Source {
            format: gx,
            width: width.into(),
            height: height.into(),
            levels: 1,
            data: sheet,
            palette: None,
            // Clamped, as `CharWriter` sets it up. It also sets a filter.
            sampler: Sampler::default(),
            opaque: false,
        };
        let options = Options::flat().named(&format!("{path}:{i}"));
        by_rule |= options.rule.is_some();
        sheets.push(tex::convert(&source, &options).or_else(|e| s.fail(e))?);
    }
    if !by_rule {
        tex::halve_sheets(&mut sheets);
    }
    for (i, sheet) in sheets.into_iter().enumerate() {
        let record = set.add(sheet).or_else(|e| s.fail(e))?;
        debug_assert_eq!(record, i);
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::super::convert;
    use super::super::lyt::tests::{block, check, error, file, glue, unglue, Big, Reader};
    use super::super::tex::nv::{NvFormat, Palette};
    use super::super::tex::record::Record;
    use super::super::Output;
    use super::*;

    /// Two sheets of 16x8 in I4, widths in two blocks, and all three ways to map characters.
    fn sample() -> Vec<u8> {
        let mut info = Big::default();
        info.bytes(&[1, 20]).u16(3).bytes(&[1, 9, 10, 1]);
        info.u32s(&[0, 0, 0]).bytes(&[18, 12, 15, 0]);
        let mut extra = Big::default();
        extra.u32s(&[1, 2, 3]);
        let mut sheets = Big::default();
        sheets
            .bytes(&[7, 7, 6, 8])
            .u32(64)
            .u16s(&[2, 0, 2, 1, 16, 8]);
        sheets.u32(0).zeros(16);
        sheets.bytes(&(0..128).collect::<Vec<u8>>());
        let widths = |first: u16, last: u16| {
            let mut b = Big::default();
            b.u16s(&[first, last]).u32(0);
            (first..=last).for_each(|i| {
                b.bytes(&[0xFF, i as u8 + 1, i as u8 + 2]);
            });
            b
        };
        let map = |first: u16, last: u16, method: u16, table: &[u16]| {
            let mut b = Big::default();
            b.u16s(&[first, last, method, 0]).u32(0).u16s(table);
            b
        };
        let mut b = Big(file(
            "RFNT",
            0x104,
            &[
                block("FINF", &info),
                block("GLGR", &extra),
                block("TGLP", &sheets),
                block("CWDH", &widths(0, 1)),
                block("CWDH", &widths(2, 3)),
                block("CMAP", &map(0x41, 0x42, 0, &[0])),
                block("CMAP", &map(0x61, 0x63, 1, &[2, 0xFFFF, 1])),
                block("CMAP", &map(0, 0xFFFF, 2, &[2, 0x3042, 3, 0x4E00, 0])),
            ],
        ));
        // Connect the blocks.
        let mut at = 16;
        let mut bodies = Vec::new();
        while at < b.len() {
            bodies.push(at as u32 + 8);
            at += Reader::new(&b.0, false).u32(at + 4);
        }
        let [info, _, sheets, width, width2, map, map2, map3] = bodies[..] else {
            panic!()
        };
        b.set(info as usize + 8, sheets);
        b.set(info as usize + 12, width);
        b.set(info as usize + 16, map);
        b.set(sheets as usize + 20, sheets + 40);
        b.set(width as usize + 4, width2);
        b.set(map as usize + 8, map2);
        b.set(map2 as usize + 8, map3);
        b.0
    }

    /// `ResFont::Rebuild`, then every glyph the way `ResFontBase` finds it.
    fn see(data: &[u8], little: bool) -> Vec<u32> {
        let (main, pixels) = if little {
            unglue(data)
        } else {
            (data, &[][..])
        };
        let mut r = Reader::new(main, little);
        assert!(r.is(0, "RFNT"));
        let mut at = r.u16(12);
        let mut info = 0;
        for _ in 0..r.u16(14) {
            let known = ["FINF", "TGLP", "CWDH", "CMAP", "GLGR"];
            assert!(known.iter().any(|k| r.is(at, k)));
            if r.is(at, "FINF") {
                info = at + 8;
            }
            at += r.u32(at + 4);
        }
        r.see_u8s(info, 2);
        r.see_u16s(info + 2, 1);
        r.see_u8s(info + 4, 4);
        r.see_u8s(info + 20, 3);

        let glyph = r.u32(info + 8);
        r.see_u8s(glyph, 4);
        r.see_u16s(glyph + 8, 6);
        for i in 0..r.u16(glyph + 8) {
            // `GetGlyphFromIndex`
            let sheet = r.u32(glyph + 20) + i * r.u32(glyph + 4);
            // The colors, not the bytes: sheets may share theirs.
            let texture = if little {
                let r = Record::parse(&main[sheet..]).unwrap();
                r.decode(&pixels[r.pixel_offset as usize..], 0)
            } else {
                let source = Source {
                    format: GxFormat::from_code(r.u16(glyph + 10) as u32).unwrap(),
                    width: r.u16(glyph + 16) as u32,
                    height: r.u16(glyph + 18) as u32,
                    levels: 1,
                    data: &main[sheet..sheet + r.u32(glyph + 4)],
                    palette: None,
                    sampler: Sampler::default(),
                    opaque: false,
                };
                let new = tex::convert(&source, &Options::flat()).unwrap();
                new.record.decode(&new.pixels, 0)
            };
            let colors = texture.unwrap().into_iter().map(u32::from_le_bytes);
            r.seen.extend(colors);
        }
        let mut width = r.u32(info + 12);
        while width != 0 {
            r.see_u16s(width, 2);
            r.see_u8s(width + 8, (r.u16(width + 2) - r.u16(width) + 1) * 3);
            width = r.u32(width + 4);
        }
        let mut map = r.u32(info + 16);
        while map != 0 {
            r.see_u16s(map, 3);
            let count = match r.u16(map + 4) {
                0 => 1,
                1 => r.u16(map + 2) - r.u16(map) + 1,
                _ => 1 + r.u16(map + 12) * 2,
            };
            r.see_u16s(map + 12, count);
            map = r.u32(map + 8);
        }
        r.seen
    }

    #[test]
    fn fonts_read_the_same() {
        let old = sample();
        let new = check(&old, |d| to_little_endian("x", d).map(glue), see);
        let (main, pixels) = unglue(&new);
        assert_eq!(main[..8], [b'T', b'N', b'F', b'R', 0xFF, 0xFE, 4, 1]);
        // By hand: the sheets went out, the extra block too, and two records came.
        let body = 16 + 32;
        assert_eq!(main[body..body + 4], *b"PLGT");
        assert_eq!(main[body + 12..body + 16], [64, 0, 0, 0]);
        let records = main.len() - 128;
        assert_eq!(main[body + 28..body + 32], (records as u32).to_le_bytes());
        assert_eq!(&main[records + 64..][..4], b"GXBT");
        assert!(!pixels.is_empty() && pixels.len() % 128 == 0);
    }

    /// Sheets of 64x32 with texels that no block format takes, and what the console's texture unit makes of them.
    #[test]
    fn sheets_take_half_the_room_and_keep_every_texel() {
        let sheets = |format: GxFormat, count: u32| {
            let size = format.level_size(64, 32);
            let data: Vec<Vec<u8>> = (0..count)
                .map(|n| {
                    let mut v = 0x9E37_79B9 ^ n;
                    let next = |_| {
                        v = v.wrapping_mul(0x0019_660D).wrapping_add(0x3C6E_F35F);
                        (v >> 24) as u8
                    };
                    (0..size).map(next).collect()
                })
                .collect();
            let textures = data.iter().map(|data| {
                let source = Source {
                    format,
                    width: 64,
                    height: 32,
                    levels: 1,
                    data,
                    palette: None,
                    sampler: Sampler::default(),
                    opaque: false,
                };
                tex::convert(&source, &Options::flat()).unwrap()
            });
            let before: Vec<tex::Texture> = textures.collect();
            let mut after = before.clone();
            tex::halve_sheets(&mut after);
            let mut set = TextureSet::new();
            for (old, new) in before.iter().zip(&after) {
                let new_texels = new.record.decode(&new.pixels, 0).unwrap();
                assert_eq!(old.record.decode(&old.pixels, 0).unwrap(), new_texels);
                set.add(new.clone()).unwrap();
            }
            let kinds: Vec<_> = after
                .iter()
                .map(|t| (t.record.format, t.record.palette))
                .collect();
            let (records, pixels) = set.finish();
            for record in records.chunks_exact(RECORD_SIZE) {
                Record::parse(record).unwrap();
            }
            (kinds, pixels.len())
        };
        let p8 = |p: Palette| (NvFormat::P8, Some(p));
        let texels = 64 * 32;
        assert_eq!(
            sheets(GxFormat::Ia4, 2),
            (vec![p8(Palette::Ia4); 2], 2 * texels)
        );
        // Two share, and the third stays as it was.
        let (low, high) = (p8(Palette::I4Low), p8(Palette::I4High));
        let kinds = vec![low, high, (NvFormat::Ay8, None)];
        assert_eq!(sheets(GxFormat::I4, 3), (kinds, 2 * texels));
        let other = vec![(NvFormat::Ay8, None); 2];
        assert_eq!(sheets(GxFormat::I8, 2), (other, 2 * texels));
    }

    #[test]
    fn mistakes_are_named() {
        let old = sample();
        let find = |name: &[u8]| old.windows(4).position(|w| w == name).unwrap();
        let with = |at: usize, new: &[u8]| {
            let mut bad = old.clone();
            bad[at..at + new.len()].copy_from_slice(new);
            to_little_endian("x", &bad).map(drop)
        };
        error(with(find(b"CMAP"), b"CMAX"), "section CMAX at");
        error(with(6, &[1, 3]), "unknown version 0x103");
        error(with(find(b"CMAP") + 13, &[3]), "mapping method 3");
        error(with(find(b"TGLP") + 19, &[9]), "texture format 9");
        error(with(find(b"TGLP") + 15, &[32]), "sheets of 32 bytes");
        // Lists: to the wrong kind, in a circle, to nowhere.
        let widths = find(b"CWDH");
        let to = |at: usize| (at as u32 + 8).to_be_bytes();
        error(with(24 + 12, &to(find(b"CMAP"))), "list of CWDH");
        error(with(widths + 8 + 4, &to(widths)), "list of CWDH");
        error(with(widths + 8 + 4, &to(widths + 4)), "where none is");
    }

    #[test]
    fn known_by_name() {
        let mut kinds = Vec::new();
        let emit = &mut |o: Output| {
            kinds.push((o.path, o.kind));
            Ok(())
        };
        convert(&Input::new("f/F.arc/m.brfnt", &sample()), emit).unwrap();
        let file = ("f/F.arc/m.brfnt".to_string(), Kind::FONT);
        let part = ("f/F.arc/m.brfnt/pixels".to_string(), Kind::TEXTURE);
        assert_eq!(kinds, [file, part]);
    }
}
