//! Particles: JPC, which the Wii turned into objects that keep pointers to every block in the file. The file is always loaded, and few
//! of its effects are used at once, so they are packed in groups. The console makes one when an emitter needs it
//! (`src/sdk/particle/pool.cpp`; `packed.h` there is the other side of [`packed`]).

use super::lyt::{emit_split, put_u32, Swap};
use super::tex::exceptions::Rule;
use super::tex::file::{Bti, Split};
use super::tex::record::RECORD_SIZE;
use super::tex::{Options, TextureSet};
use super::{yaz0, ConvertError, Converter, Emit, Input};
use crate::pack::format::Kind;
use crate::squeeze;

pub struct Particles;

impl Converter for Particles {
    fn name(&self) -> &'static str {
        "jpc"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["jpc"])
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let ((data, pixels), effects) =
            to_little_endian(input.path, input.data).map_err(|e| input.bad(self.name(), e))?;
        let data = packed(&data, &effects).map_err(|e| input.bad(self.name(), e))?;
        emit_split(input, emit, Kind::PARTICLES, (data, pixels))
    }
}

const HEADER: usize = 16;
/// A `TEX1` block up to its texels: signature, size, name, `ResTIMG`.
const TEXTURE: usize = 0x40;
const TIMG: usize = 0x20;

/// A group has as many effects as fit into this. More gains nothing, as Yaz0 looks back 4 KB, and all of it is unpacked for one effect.
const GROUP: usize = 8 << 10;
/// The console's room for one group, for an effect that is bigger than [`GROUP`].
const ROOM: usize = 12 << 10;

/// Takes a file in the game's layout, and where each of its effects starts, with the last one's end.
fn packed(data: &[u8], effects: &[usize]) -> Result<Vec<u8>, String> {
    let count = effects.len() - 1;
    let mut groups = vec![0];
    for i in 1..count {
        if effects[i + 1] - effects[groups[groups.len() - 1]] > GROUP {
            groups.push(i);
        }
    }
    groups.truncate(count);
    let mut new = data[..HEADER].to_vec();
    new[4..8].copy_from_slice(b"G1-2");
    new.extend((groups.len() as u32).to_le_bytes());
    for i in 0..count {
        new.extend(&data[effects[i]..][..2]);
    }
    new.resize(new.len().next_multiple_of(4), 0);
    let table = new.len();
    new.resize(table + (groups.len() + 1) * 8, 0);
    groups.push(count);
    for (i, first) in groups.iter().enumerate() {
        let at = new.len() as u32;
        put_u32(&mut new, table + i * 8, at);
        put_u32(&mut new, table + i * 8 + 4, *first as u32);
        let Some(next) = groups.get(i + 1) else {
            break;
        };
        let group = &data[effects[*first]..effects[*next]];
        if group.len() > ROOM {
            let size = group.len();
            return Err(format!("effect {first} has {size} bytes, over {ROOM}"));
        }
        new.extend(squeeze::yaz0(group));
        new.resize(new.len().next_multiple_of(4), 0);
    }
    let textures = new.len() as u32;
    put_u32(&mut new, 12, textures);
    new.extend(&data[effects[count]..]);
    Ok(new)
}

/// The effects of a packed file, each with its bytes, and where the textures start. For the census and the tests.
pub(crate) fn unpacked(new: &[u8]) -> Option<(Vec<Vec<u8>>, usize)> {
    let u16_at = |d: &[u8], at: usize| {
        let b = d.get(at..at + 2)?;
        Some(usize::from(u16::from_le_bytes([b[0], b[1]])))
    };
    let u32_at = |d: &[u8], at: usize| Some(u16_at(d, at)? | u16_at(d, at + 2)? << 16);
    let count = u16_at(new, 8)?;
    let table = 20 + (count * 2).next_multiple_of(4);
    let mut found = Vec::new();
    for group in 0..u32_at(new, 16)? {
        let entry = table + group * 8;
        let packed = new.get(u32_at(new, entry)?..u32_at(new, entry + 8)?)?;
        let group = yaz0::decompress(packed).ok()?;
        let mut at = 0;
        while at < group.len() {
            let from = at;
            at += 8;
            for _ in 0..u16_at(&group, from + 2)? {
                at += u32_at(&group, at + 4)?;
            }
            found.push(group.get(from..at)?.to_vec());
        }
    }
    (found.len() == count).then_some((found, u32_at(new, 12)?))
}

/// The most that an effect takes on the console while it is in use: its bytes and the game's objects for it, as `most_bytes` in
/// `src/sdk/particle/pool.cpp` counts them.
pub(crate) fn bytes_in_use(effect: &[u8]) -> usize {
    let mut bytes = effect.len().next_multiple_of(4) + 340;
    bytes += usize::from(effect[4]) * 100 + usize::from(effect[5]) * 12;
    let mut at = 8;
    while let Some(block) = effect.get(at..).filter(|b| b.len() >= 8) {
        if block.starts_with(b"1PSB") {
            let frames = usize::from(u16::from_le_bytes([block[0x24], block[0x25]]));
            let tables = (block[0x21] & 0x0A).count_ones() as usize;
            bytes += tables * (frames + 1) * 4;
        }
        at += u32::from_le_bytes([block[4], block[5], block[6], block[7]]).max(8) as usize;
    }
    bytes
}

/// Same layout, except that each `TEX1` block ends after its `ResTIMG`, whose `mImageDataOffset` leads to a texture
/// record behind the last block. The pixels are a part of their own. With where the effects start, and where the last one ends.
fn to_little_endian(path: &str, data: &[u8]) -> Result<(Split, Vec<usize>), String> {
    let mut s = Swap::new(data);
    // The loader compares only the second half, as a number.
    if s.bytes(0, 4)? != b"JPAC" || s.u32(4)? != u32::from_be_bytes(*b"2-10") {
        return s.fail("not a JPAC2-10 file");
    }
    let resources = s.u16(8)?;
    let textures = s.u16(10)?;
    let textures_at = s.u32(12)? as usize;

    let mut at = HEADER;
    let mut effects = vec![at];
    let mut uses = vec![Uses::default(); textures.into()];
    for i in 0..resources {
        at = resource(&mut s, i, at, &mut uses)?;
        effects.push(at);
    }
    if textures > 0 && textures_at < at {
        return Err("the textures start inside the resources".into());
    }
    let resources_end = at;

    let mut set = TextureSet::new();
    let mut blocks = Vec::new();
    at = textures_at;
    for i in 0..textures {
        s.enter(format!("texture {i} at {at:#x}"), at, data.len());
        let size = block_size(&mut s, at, b"TEX1", TEXTURE)?;
        s.enter(format!("texture {i} at {at:#x}"), at, at + size);
        let name = s.bytes(at + 0x0C, 0x14)?;
        let Some(length) = name.iter().position(|b| *b == 0) else {
            return s.fail("its name doesn't end");
        };
        let name = name[..length].escape_ascii().to_string();
        // The offsets in the struct must stay inside the block.
        let timg = Bti::parse(&data[..at + size], at + TIMG).or_else(|e| s.fail(e))?;
        let options = Options {
            rule: uses[usize::from(i)].rule(),
            ..Options::default()
        };
        let options = options.named(&format!("{path}:{name}"));
        let record = set.convert(&timg.source, &options).or_else(|e| s.fail(e))?;
        blocks.push((at, timg, record));
        at += size;
    }

    let old = s.finish();
    let mut new = old[..resources_end].to_vec();
    put_u32(&mut new, 12, resources_end as u32);
    let records_at = resources_end + blocks.len() * TEXTURE;
    for (at, timg, record) in blocks {
        let start = new.len();
        new.extend(&old[at..at + TIMG]);
        put_u32(&mut new, start + 4, TEXTURE as u32);
        let offset = records_at + record * RECORD_SIZE - (start + TIMG);
        new.extend(timg.to_bytes(offset as u32));
    }
    let (records, pixels) = set.finish();
    new.extend(records);
    Ok(((new, (!pixels.is_empty()).then_some(pixels)), effects))
}

fn block_size(s: &mut Swap, at: usize, kind: &[u8; 4], least: usize) -> Result<usize, String> {
    if s.u32(at)? != u32::from_be_bytes(*kind) {
        return s.fail(format!("is not a {} block", kind.escape_ascii()));
    }
    let size = s.u32(at + 4)? as usize;
    s.need(at, size, 1)?;
    if size < least || size % 4 != 0 {
        return s.fail(format!("has a bad size, {size}"));
    }
    Ok(size)
}

/// What the effects do with a texture.
#[derive(Clone, Copy, Default)]
struct Uses {
    /// Its texels move another one.
    moves: bool,
    drawn: bool,
}

impl Uses {
    fn rule(self) -> Option<Rule> {
        Rule::for_uses(self.moves, self.drawn)
    }
}

/// One effect: a header and its blocks. Returns its end, and marks what it does with textures, by their number in the file.
fn resource(s: &mut Swap, index: u16, start: usize, uses: &mut [Uses]) -> Result<usize, String> {
    s.enter(format!("resource {index} at {start:#x}"), start, usize::MAX);
    s.u16(start)?;
    let blocks = s.u16(start + 2)?;
    let [fields, keys, texture_ids] = [4, 5, 6].map(|i| s.u8(start + i));
    let (fields, keys, texture_ids) = (fields?, keys?, texture_ids?);
    let mut at = start + 8;
    let mut seen: Vec<[u8; 4]> = Vec::new();
    let (mut moves, mut drawn, mut ids) = (None, Vec::new(), Vec::new());
    for _ in 0..blocks {
        s.enter(format!("resource {index} at {at:#x}"), at, usize::MAX);
        let kind = s.u32(at)?.to_be_bytes();
        let name = kind.escape_ascii();
        let least = match &kind {
            b"BEM1" => 0x7C,
            b"BSP1" => 0x34,
            b"ESP1" => 0x60,
            b"SSP1" => 0x48,
            b"ETX1" => 0x28,
            b"FLD1" => 0x44,
            b"KFA1" => 0x0C,
            b"TDB1" => 8,
            _ => return s.fail(format!("unknown block {name}")),
        };
        // Fields and curves go into arrays of the size that the header says; of the others, the last one would win.
        let most = match &kind {
            b"FLD1" => fields,
            b"KFA1" => keys,
            _ => 1,
        };
        if seen.iter().filter(|k| **k == kind).count() >= most as usize {
            return s.fail(format!("too many {name} blocks"));
        }
        seen.push(kind);
        let size = block_size(s, at, &kind, least)?;
        s.enter(
            format!("resource {index}, {name} at {at:#x}"),
            at,
            at + size,
        );
        match &kind {
            b"BEM1" => {
                s.u32s(at + 8, 24)?; // flags to mMoment
                s.u16s(at + 0x68, 8)?; // mEmitterRot to mDivNumber
                s.bytes(at + 0x78, 4)?;
            }
            b"BSP1" => drawn.extend(base_shape(s, at)?),
            b"ESP1" => {
                s.u32s(at + 8, 8)?;
                s.u16s(at + 0x28, 2)?; // mScaleAnmCycle
                s.u32s(at + 0x2C, 13)?;
            }
            b"SSP1" => {
                s.u32s(at + 8, 11)?;
                s.bytes(at + 0x34, 8)?; // two colors
                s.u32(at + 0x3C)?;
                s.u16s(at + 0x40, 2)?;
                drawn.push(usize::from(s.bytes(at + 0x44, 2)?[1]));
                s.u16(at + 0x46)?;
            }
            b"ETX1" => {
                let flags = s.u32(at + 8)?;
                s.u32s(at + 0x0C, 6)?;
                let bytes = s.bytes(at + 0x24, 4)?;
                // `JPALoadExTex`: `isUseIndirect`, `getIndTexIdx`, `isUseSecTex`, `getSecTexIdx`.
                let (which, second) = (usize::from(bytes[1]), usize::from(bytes[2]));
                moves = (flags & 1 != 0).then_some(which);
                drawn.extend((flags & 0x100 != 0).then_some(second));
            }
            b"FLD1" => {
                let kind = s.u32(at + 8)? & 0xF;
                if kind > 8 {
                    return s.fail(format!("unknown field type {kind}"));
                }
                s.u32s(at + 0x0C, 13)?;
                s.bytes(at + 0x40, 4)?;
            }
            b"KFA1" => {
                let head = s.bytes(at + 8, 4)?;
                let (id, count) = (head[0], head[1] as usize);
                if id > 10 || count == 0 {
                    return s.fail(format!("curve {id} with {count} keys"));
                }
                s.u32s(at + 12, count * 4)?;
            }
            _ => {
                for i in 0..texture_ids as usize {
                    let id = s.u16(at + 8 + i * 2)?;
                    if usize::from(id) >= uses.len() {
                        return s.fail(format!("texture {id} of {}", uses.len()));
                    }
                    ids.push(usize::from(id));
                }
            }
        }
        at += size;
    }
    s.enter(format!("resource {index} at {start:#x}"), start, at);
    let count = |kind: &[u8; 4]| seen.iter().filter(|k| *k == kind).count();
    if count(b"FLD1") != fields as usize || count(b"KFA1") != keys as usize {
        return s.fail("has fewer fields or curves than it says");
    }
    // `JPAResource::init` uses these two without asking.
    if count(b"BEM1") == 0 || count(b"BSP1") == 0 {
        return s.fail("has no BEM1 or no BSP1 block");
    }
    if texture_ids > 0 && count(b"TDB1") == 0 {
        return s.fail("has textures but no TDB1 block");
    }
    if let Some(id) = moves.and_then(|i| ids.get(i)) {
        uses[*id].moves = true;
    }
    for id in drawn.iter().filter_map(|i| ids.get(*i)) {
        uses[*id].drawn = true;
    }
    Ok(at)
}

/// Returns the textures it shows, by their number in the effect: one, or an animation's.
fn base_shape(s: &mut Swap, at: usize) -> Result<Vec<usize>, String> {
    let flags = s.u32(at + 8)?;
    let color_tables = [s.u16(at + 0x0C)?, s.u16(at + 0x0E)?];
    s.u32s(at + 0x10, 2)?;
    s.u16(at + 0x18)?;
    let bytes = s.bytes(at + 0x1A, 10)?;
    let (texture_flags, texture_keys) = (bytes[4], bytes[5]);
    let (color_flags, color_keys) = (bytes[7], [bytes[8], bytes[9]]);
    s.u16(at + 0x24)?;
    s.bytes(at + 0x26, 11)?; // two colors, three masks
    let mut next = at + 0x34;
    if flags & 0x0100_0000 != 0 {
        s.u32s(next, 10)?; // texture movement
        next += 0x28;
    }
    let shown = if texture_flags & 1 != 0 {
        s.bytes(next, texture_keys as usize)?
    } else {
        &bytes[6..7]
    };
    for (i, bit) in [0x02, 0x08].into_iter().enumerate() {
        if color_flags & bit == 0 {
            continue;
        }
        // Signed in the headers. A negative one would be outside the block.
        let table = at + color_tables[i] as usize;
        if color_keys[i] == 0 {
            return s.fail("a color animation without keys");
        }
        for k in 0..color_keys[i] as usize {
            s.u16(table + k * 6)?;
            s.bytes(table + k * 6 + 2, 4)?;
        }
    }
    Ok(shown.iter().map(|id| usize::from(*id)).collect())
}

#[cfg(test)]
mod tests {
    use super::super::convert;
    use super::super::lyt::tests::{
        block, check, error, glue, see_record, see_source, unglue, Big, Reader,
    };
    use super::super::tex::{
        nv::NvFormat,
        record::{self, Record},
    };
    use super::super::Output;
    use super::*;
    use crate::pack::format::FLAG_GPU;

    fn texture(name: &str, timg: &Big, rest: usize) -> Vec<u8> {
        let mut b = Big::default();
        b.u32(0).name(name, 0x14).bytes(&timg.0);
        b.bytes(&(0..rest).map(|i| i as u8 ^ 0x5A).collect::<Vec<_>>());
        block("TEX1", &b)
    }

    fn timg(format: u8, side: u16, colors: u16, image: u32) -> Big {
        let mut b = Big::default();
        b.bytes(&[format, 1]).u16s(&[side, side]);
        b.bytes(&[1, 2, (colors > 0) as u8, 2]).u16(colors);
        b.u32(if colors > 0 { 0x20 } else { 0 });
        b.zeros(4).bytes(&[1, 1, 0, 0, 1, 0]).u16(0xFF9C).u32(image);
        b
    }

    /// Two effects with every kind of block, and two textures, one with a palette.
    fn sample() -> Vec<u8> {
        let mut emitter = Big::default();
        emitter.floats(24).u16s(&[1, 2, 3, 4, 5, 6, 7, 8]);
        emitter.bytes(&[1, 2, 3, 4]);
        let mut shape = Big::default();
        shape
            .u32(0x0100_0000)
            .u16s(&[0x60, 0x6C])
            .floats(2)
            .u16(0x1234);
        shape.bytes(&[1, 2, 3, 4, 1, 3, 9, 0x0A, 2, 1]).u16(20);
        shape
            .bytes(&[0x99; 11])
            .zeros(3)
            .floats(10)
            .bytes(&[1, 0, 1, 0]);
        for (frame, color) in [(0, 0x10), (20, 0x20), (0, 0x30)] {
            shape.u16(frame).bytes(&[color, 1, 2, 3]);
        }
        let mut extra = Big::default();
        extra.floats(8).u16s(&[10, 0xFFFF]).floats(13);
        let mut child = Big::default();
        child.floats(11).bytes(&[7; 8]).floats(1).u16s(&[3, 4]);
        child.bytes(&[1, 2]).u16(500);
        let mut texture_extra = Big::default();
        texture_extra.u32(0x100).floats(6).bytes(&[1, 2, 3, 0]);
        let field = |kind: u32| {
            let mut b = Big::default();
            b.u32(0x50 | kind).floats(13).bytes(&[1, 2, 3, 0]);
            block("FLD1", &b)
        };
        let curve = |id: u8, count: usize| {
            let mut b = Big::default();
            b.bytes(&[id, count as u8, 1, 0]).floats(count * 4);
            block("KFA1", &b)
        };
        let mut ids = Big::default();
        ids.u16s(&[1, 0, 1]);
        let mut simple = Big::default();
        simple.u32(0).zeros(0x28);

        let first = [
            block("BEM1", &emitter),
            block("BSP1", &shape),
            block("ESP1", &extra),
            block("ETX1", &texture_extra),
            block("SSP1", &child),
            field(2),
            field(8),
            curve(0, 1),
            curve(10, 3),
            block("TDB1", &ids),
        ];
        let second = [block("BEM1", &emitter), block("BSP1", &simple)];
        let mut b = Big::default();
        b.name("JPAC2-10", 8).u16s(&[2, 2]).u32(0);
        b.u16s(&[77, first.len() as u16]).bytes(&[2, 2, 3, 0]);
        b.bytes(&first.concat());
        b.u16s(&[78, 2])
            .bytes(&[0, 0, 0, 0])
            .bytes(&second.concat());
        // The textures start on 32 bytes.
        b.align(32);
        let at = b.len() as u32;
        b.set(12, at);
        b.bytes(&texture("smoke", &timg(1, 8, 0, 0), 64));
        b.bytes(&texture("ring", &timg(9, 8, 4, 0x40), 0x20 + 64));
        b.0
    }

    /// `JPAResourceLoader::load_jpc`, and what the blocks' accessors read.
    fn see(data: &[u8], little: bool) -> Vec<u32> {
        let (main, pixels) = if little {
            unglue(data)
        } else {
            (data, &[][..])
        };
        let mut r = Reader::new(main, little);
        assert!(r.is(4, "2-10"));
        r.see_u16s(8, 2);
        let mut at = 16;
        let (mut offsets, mut pictures) = (Vec::new(), Vec::new());
        for _ in 0..r.u16(8) {
            r.see_u16s(at, 2);
            r.see_u8s(at + 4, 3);
            let (blocks, ids) = (r.u16(at + 2), r.u8(at + 6));
            at += 8;
            let (mut moves, mut drawn, mut table) = (None, Vec::new(), None);
            for _ in 0..blocks {
                r.see_u32s(at, 2);
                see_block(&mut r, at, ids);
                match &(r.u32(at) as u32).to_be_bytes() {
                    b"BSP1" if r.u8(at + 0x1E) & 1 != 0 => {
                        let moving = r.u32(at + 8) & 0x0100_0000 != 0;
                        let first = at + 0x34 + if moving { 0x28 } else { 0 };
                        drawn.extend((0..r.u8(at + 0x1F)).map(|i| r.u8(first + i)));
                    }
                    b"BSP1" => drawn.push(r.u8(at + 0x20)),
                    b"SSP1" => drawn.push(r.u8(at + 0x45)),
                    b"ETX1" => {
                        let flags = r.u32(at + 8);
                        moves = (flags & 1 != 0).then(|| r.u8(at + 0x25));
                        drawn.extend((flags & 0x100 != 0).then(|| r.u8(at + 0x26)));
                    }
                    b"TDB1" => table = Some(at + 8),
                    _ => {}
                }
                at += r.u32(at + 4);
            }
            if let (Some(i), Some(table)) = (moves.filter(|i| *i < ids), table) {
                offsets.push(r.u16(table + i * 2));
            }
            let table = table.unwrap_or(0);
            let named = drawn.iter().filter(|i| **i < ids);
            pictures.extend(named.map(|i| r.u16(table + i * 2)));
        }
        at = r.u32(12);
        for i in 0..r.u16(10) {
            assert!(r.is(at, "TEX1"));
            r.see_name(at + 12);
            let timg = at + 0x20;
            // `mFormat` to `mWrapT`, then the filters and limits.
            r.see_u8s(timg, 2);
            r.see_u16s(timg + 2, 2);
            r.see_u8s(timg + 6, 2);
            r.see_u8s(timg + 0x10, 10);
            r.see_u16s(timg + 0x1A, 1);
            let seen = if little {
                assert_eq!((r.u32(timg + 8), r.u32(timg + 12)), (0, 0));
                see_record(main, timg + r.u32(timg + 0x1C), pixels)
            } else {
                let end = at + r.u32(at + 4);
                let name = main[at + 12..].split(|b| *b == 0).next().unwrap();
                let options = Options {
                    rule: Rule::for_uses(offsets.contains(&i), pictures.contains(&i)),
                    ..Options::default()
                };
                let options = options.named(&format!("x:{}", name.escape_ascii()));
                see_source(&Bti::parse(&main[..end], timg).unwrap().source, &options)
            };
            r.seen.extend(seen);
            at += r.u32(at + 4);
        }
        r.seen
    }

    fn see_block(r: &mut Reader, at: usize, ids: usize) {
        match &(r.u32(at) as u32).to_be_bytes() {
            b"BEM1" => {
                r.see_u32s(at + 8, 24);
                r.see_u16s(at + 0x68, 8);
                r.see_u8s(at + 0x78, 4);
            }
            b"BSP1" => {
                r.see_u32s(at + 8, 1);
                r.see_u32s(at + 0x10, 2);
                r.see_u16s(at + 0x18, 1);
                r.see_u8s(at + 0x1A, 10);
                r.see_u16s(at + 0x24, 1);
                r.see_u8s(at + 0x26, 11);
                let mut next = at + 0x34;
                if r.u32(at + 8) & 0x0100_0000 != 0 {
                    r.see_u32s(next, 10);
                    next += 0x28;
                }
                if r.u8(at + 0x1E) & 1 != 0 {
                    r.see_u8s(next, r.u8(at + 0x1F));
                }
                for (bit, offset, count) in [(2, 0x0C, 0x22), (8, 0x0E, 0x23)] {
                    if r.u8(at + 0x21) & bit == 0 {
                        continue;
                    }
                    let table = at + r.u16(at + offset);
                    for i in 0..r.u8(at + count) {
                        r.see_u16s(table + i * 6, 1);
                        r.see_u8s(table + i * 6 + 2, 4);
                    }
                }
            }
            b"ESP1" => {
                r.see_u32s(at + 8, 8);
                r.see_u16s(at + 0x28, 2);
                r.see_u32s(at + 0x2C, 13);
            }
            b"SSP1" => {
                r.see_u32s(at + 8, 11);
                r.see_u8s(at + 0x34, 8);
                r.see_u32s(at + 0x3C, 1);
                r.see_u16s(at + 0x40, 2);
                r.see_u8s(at + 0x44, 2);
                r.see_u16s(at + 0x46, 1);
            }
            b"ETX1" => {
                r.see_u32s(at + 8, 7);
                r.see_u8s(at + 0x24, 4);
            }
            b"FLD1" => {
                r.see_u32s(at + 8, 14);
                r.see_u8s(at + 0x40, 4);
            }
            b"KFA1" => {
                r.see_u8s(at + 8, 4);
                r.see_u32s(at + 12, r.u8(at + 9) * 4);
            }
            b"TDB1" => r.see_u16s(at + 8, ids),
            other => panic!("{other:?}"),
        }
    }

    #[test]
    fn particles_read_the_same() {
        let old = sample();
        let new = check(&old, |d| to_little_endian("x", d).map(|n| glue(n.0)), see);
        let (main, pixels) = unglue(&new);
        assert_eq!(main[..8], *b"JPAC01-2");
        assert_eq!(main[8..12], [2, 0, 2, 0]);
        // By hand: the textures are the last two blocks of 64 bytes, then two records.
        let textures = Reader::new(main, true).u32(12);
        assert_eq!(main.len(), textures + 2 * 64 + 2 * 64);
        assert_eq!(main[textures..textures + 4], *b"1XET");
        assert_eq!(main[textures + 0x3C..][..4], [96, 0, 0, 0]);
        assert_eq!(&main[textures + 128..][..4], b"GXBT");
        assert_eq!(pixels.len(), 2 * 128);
    }

    /// `ETX1` names it through `TDB1`: the third of 1, 0, 1. Both textures are CMPR here.
    #[test]
    fn the_texture_that_moves_another_is_never_compressed() {
        let formats = |indirect: u8| {
            let mut file = sample();
            let find = |name: &[u8]| {
                let mut all = (0..sample().len()).filter(|i| sample()[*i..].starts_with(name));
                (all.next().unwrap(), all.next())
            };
            let (first, second) = find(b"TEX1");
            for at in [first, second.unwrap()] {
                file[at + 0x20] = 14;
                file[at + 0x28..at + 0x2A].fill(0);
                file[at + 0x40..at + 0x60].fill(0);
                // One color for each block, the first one larger: no holes.
                file[at + 0x40] = 0xF0;
            }
            file[find(b"ETX1").0 + 11] = indirect;
            let ((main, _), _) = to_little_endian("x", &file).unwrap();
            let records = main.windows(4).enumerate().filter(|(_, w)| w == b"GXBT");
            let formats = records.map(|(at, _)| Record::parse(&main[at..]).unwrap());
            formats.collect::<Vec<_>>()
        };
        let uses = |r: &Record| r.flags & (record::OFFSETS | record::BOTH);
        let neither = formats(0);
        assert!(neither
            .iter()
            .all(|r| r.format == NvFormat::Dxt1 && uses(r) == 0));
        let offsets = formats(1);
        assert_eq!((offsets[0].format, uses(&offsets[0])), (NvFormat::Dxt1, 0));
        // The sample draws it as well, so there are two. It has holes, or two channels would do for the second.
        assert_eq!(
            (offsets[1].format, uses(&offsets[1])),
            (NvFormat::Dxt1, record::BOTH)
        );
        assert!(offsets[2].format.holds_offsets());
        assert_eq!(uses(&offsets[2]), record::OFFSETS);
    }

    #[test]
    fn effects_are_packed_in_groups() {
        let ((data, _), two) = to_little_endian("x", &sample()).unwrap();
        // The same two again and again, with numbers of their own, then one as big as may be, and one that is too big.
        let (mut many, mut effects) = (data[..HEADER].to_vec(), vec![HEADER]);
        for i in 0..41u16 {
            let at = many.len();
            many.extend(&data[two[i as usize % 2]..two[i as usize % 2 + 1]]);
            many[at..at + 2].copy_from_slice(&(1000 + i * 3).to_le_bytes());
            effects.push(many.len());
        }
        let grow = |extra: usize| {
            let (mut file, mut effects) = (many.clone(), effects.clone());
            let at = file.len();
            // A number, one block, and that one's name and size.
            file.extend([0xD2, 4, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0]);
            file.extend((extra as u32 - 8).to_le_bytes());
            file.resize(at + extra, 7);
            effects.push(file.len());
            file[8..10].copy_from_slice(&42u16.to_le_bytes());
            file.extend(&data[two[2]..]);
            packed(&file, &effects).map(|new| (new, file, effects))
        };
        let (new, file, effects) = grow(ROOM).unwrap();
        let (found, textures) = unpacked(&new).unwrap();
        let numbers = Reader::new(&new, true);
        for (i, effect) in found.iter().enumerate() {
            assert_eq!(effect, &file[effects[i]..effects[i + 1]]);
            assert_eq!(numbers.u16(20 + i * 2), 1000 + i * 3 + 111 * (i / 41));
        }
        assert_eq!(new[textures..], data[two[2]..]);
        assert!(Reader::new(&new, true).u32(16) > 3);
        assert!(new.len() < file.len() / 4);
        error(grow(ROOM + 4).map(drop), "effect 41 has 12292 bytes");

        let mut none = sample();
        none[8..10].copy_from_slice(&[0, 0]);
        let ((data, _), effects) = to_little_endian("x", &none).unwrap();
        let new = packed(&data, &effects).unwrap();
        assert!(unpacked(&new).unwrap().0.is_empty());
        // By hand: two forces, two curves, two color tables for 20 frames, and what every effect has.
        let first = &found[0];
        assert_eq!(
            bytes_in_use(first),
            first.len() + 340 + 2 * 100 + 2 * 12 + 2 * 21 * 4
        );
    }

    #[test]
    fn pixels_are_a_part_for_the_gpu() {
        let mut out = Vec::new();
        let emit = &mut |o: Output| {
            out.push((o.path, o.kind, o.flags));
            Ok(())
        };
        convert(&Input::new("e/P.arc/P.jpc", &sample()), emit).unwrap();
        let file = ("e/P.arc/P.jpc".to_string(), Kind::PARTICLES, 0);
        let part = ("e/P.arc/P.jpc/pixels".to_string(), Kind::TEXTURE, FLAG_GPU);
        assert_eq!(out, [file, part]);
    }

    #[test]
    fn mistakes_are_named() {
        let old = sample();
        let find = |name: &[u8]| old.windows(name.len()).position(|w| w == name).unwrap();
        let with = |at: usize, new: &[u8]| {
            let mut bad = old.clone();
            bad[at..at + new.len()].copy_from_slice(new);
            to_little_endian("x", &bad).map(drop)
        };
        error(with(4, b"1-00"), "not a JPAC2-10");
        error(with(find(b"ESP1"), b"ESP2"), "resource 0 at");
        error(with(find(b"ESP1"), b"ESP2"), "unknown block ESP2");
        error(with(find(b"ESP1"), b"BSP1"), "too many BSP1");
        error(with(find(b"FLD1") + 11, &[0x59]), "unknown field type 9");
        error(with(find(b"KFA1") + 8, &[11]), "curve 11 with 1 keys");
        error(with(find(b"TDB1") + 8, &[0, 2]), "TDB1 at");
        error(with(find(b"TDB1") + 8, &[0, 2]), "texture 2 of 2");
        error(with(find(b"TEX1") + 32, &[7]), "unknown texture format");
        error(with(20, &[3]), "fewer fields");
    }
}
