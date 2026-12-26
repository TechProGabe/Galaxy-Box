//! 2D layouts: BRLYT, and their animations BRLAN. Their textures are TPL files (`tex`). The first part of this file
//! is shared by all converters that swap a file by its structure, and by those with textures inside.
//!
//! The game builds its own objects from a layout and keeps no pointer into it, but reads animation keys in place every
//! frame. Both keep their layout; only blocks that no code reads are left out.

use std::collections::{HashMap, HashSet};
use std::fmt::Display;

use super::tex::file::Split;
use super::{bmg, ConvertError, Converter, Emit, Input, Output};
use crate::pack::format::{Kind, FLAG_GPU};

// ---- Swapping by structure ----

/// A big-endian file on its way to little-endian. Every number is read through this, which swaps it the first time.
/// Reading it again is fine, reading part of it as something else is an error: then the structure was misunderstood.
///
/// Offsets from the file are added with `saturating_add`, so that a bad one ends up outside the file.
pub(super) struct Swap<'a> {
    old: &'a [u8],
    new: Vec<u8>,
    /// For each byte: 0 if nothing read it, else [`Self::code`] of its number. Plus the two marks.
    done: Vec<u8>,
    place: String,
    start: usize,
    end: usize,
    used: usize,
}

/// Set by [`Swap::mark`].
const MARK: u8 = 0x80;
/// Set by [`Swap::mark_text`].
const TEXT: u8 = 0x40;
const CODE: u8 = 0x3F;

impl<'a> Swap<'a> {
    pub fn new(old: &'a [u8]) -> Self {
        Swap {
            old,
            new: old.to_vec(),
            done: vec![0; old.len()],
            place: "header".into(),
            start: 0,
            end: old.len(),
            used: 0,
        }
    }

    /// From here on, messages name this section and only its bytes can be read.
    pub fn enter(&mut self, place: impl Into<String>, start: usize, end: usize) {
        self.place = place.into();
        self.start = start;
        self.end = end.min(self.old.len());
    }

    pub fn fail<T>(&self, what: impl Display) -> Result<T, String> {
        Err(format!("{}: {what}", self.place))
    }

    fn code(size: usize, i: usize) -> u8 {
        (size * 8 + i) as u8
    }

    /// True the first time.
    fn claim(&mut self, at: usize, size: usize) -> Result<bool, String> {
        let end = match at.checked_add(size) {
            Some(end) if at >= self.start && end <= self.end => end,
            _ => return self.fail(format!("{size} bytes at {at:#x} are outside it")),
        };
        let done = &mut self.done[at..end];
        if done.iter().all(|b| b & CODE == 0) {
            for (i, b) in done.iter_mut().enumerate() {
                *b |= Self::code(size, i);
            }
            self.used = self.used.max(end);
            return Ok(true);
        }
        let mut codes = done.iter().enumerate();
        if codes.all(|(i, b)| b & CODE == Self::code(size, i)) {
            return Ok(false);
        }
        self.fail(format!("the bytes at {at:#x} are used in two ways"))
    }

    pub fn u8(&mut self, at: usize) -> Result<u8, String> {
        self.claim(at, 1)?;
        Ok(self.old[at])
    }

    pub fn u16(&mut self, at: usize) -> Result<u16, String> {
        Ok(self.first_u16(at)?.0)
    }

    /// Also whether this was the first time.
    pub fn first_u16(&mut self, at: usize) -> Result<(u16, bool), String> {
        let first = self.claim(at, 2)?;
        let v = u16::from_be_bytes([self.old[at], self.old[at + 1]]);
        self.new[at..at + 2].copy_from_slice(&v.to_le_bytes());
        Ok((v, first))
    }

    pub fn u32(&mut self, at: usize) -> Result<u32, String> {
        Ok(self.first_u32(at)?.0)
    }

    pub fn first_u32(&mut self, at: usize) -> Result<(u32, bool), String> {
        let first = self.claim(at, 4)?;
        let o = &self.old[at..at + 4];
        let v = u32::from_be_bytes([o[0], o[1], o[2], o[3]]);
        self.new[at..at + 4].copy_from_slice(&v.to_le_bytes());
        Ok((v, first))
    }

    /// Bytes that stay as they are.
    pub fn bytes(&mut self, at: usize, count: usize) -> Result<&'a [u8], String> {
        self.need(at, count, 1)?;
        for i in 0..count {
            self.claim(at + i, 1)?;
        }
        Ok(&self.old[at..at + count])
    }

    pub fn u16s(&mut self, at: usize, count: usize) -> Result<(), String> {
        self.need(at, count, 2)?;
        (0..count).try_for_each(|i| self.u16(at + i * 2).map(drop))
    }

    /// Also for floats.
    pub fn u32s(&mut self, at: usize, count: usize) -> Result<(), String> {
        self.need(at, count, 4)?;
        (0..count).try_for_each(|i| self.u32(at + i * 4).map(drop))
    }

    /// Checks an array first, so that a huge count fails at once.
    pub fn need(&self, at: usize, count: usize, size: usize) -> Result<(), String> {
        let end = count.checked_mul(size).and_then(|n| n.checked_add(at));
        if at < self.start || end.is_none_or(|end| end > self.end) {
            return self.fail(format!("{count} x {size} bytes at {at:#x} are outside it"));
        }
        Ok(())
    }

    /// Text up to its zero byte.
    pub fn name(&mut self, at: usize) -> Result<(), String> {
        for at in at.. {
            // Seen before: then it was also seen to end.
            if self.u8(at)? == 0 || !self.mark_text(at) {
                break;
            }
        }
        Ok(())
    }

    /// Notes that something starts here. True the first time.
    pub fn mark(&mut self, at: usize) -> bool {
        let new = self.done[at] & MARK == 0;
        self.done[at] |= MARK;
        new
    }

    /// The same for a character of a text. Texts run to their end from any of their characters, so a second reader can
    /// stop at one that is marked.
    pub fn mark_text(&mut self, at: usize) -> bool {
        let new = self.done[at] & TEXT == 0;
        self.done[at] |= TEXT;
        new
    }

    /// Bytes nobody read must be zero, or something was missed.
    pub fn unread_is_zero(&self, start: usize, end: usize) -> Result<(), String> {
        let end = end.min(self.old.len());
        let start = start.min(end);
        let read = &self.done[start..end];
        let mut both = read.iter().zip(&self.old[start..end]);
        match both.position(|(d, b)| *d == 0 && *b != 0) {
            Some(i) => self.fail(format!("unknown data at {:#x}", start + i)),
            None => Ok(()),
        }
    }

    /// Clears what nobody read, where that is known to be out of the game's reach.
    pub fn clear_unread(&mut self, start: usize, end: usize) {
        for (new, done) in self.new[start..end].iter_mut().zip(&self.done[start..end]) {
            if *done == 0 {
                *new = 0;
            }
        }
    }

    /// End of the last thing read.
    pub fn used(&self) -> usize {
        self.used
    }

    pub fn finish(self) -> Vec<u8> {
        self.new
    }
}

pub(super) fn put_u16(data: &mut [u8], at: usize, value: u16) {
    data[at..at + 2].copy_from_slice(&value.to_le_bytes());
}

pub(super) fn put_u32(data: &mut [u8], at: usize, value: u32) {
    data[at..at + 4].copy_from_slice(&value.to_le_bytes());
}

// ---- Textures inside other files ----

/// Emits a file whose textures P04's [`super::tex::TextureSet`] converted: records in the file, pixels in a part for the GPU.
pub(super) fn emit_split(
    input: &Input,
    emit: &mut Emit,
    kind: Kind,
    (data, pixels): Split,
) -> Result<(), ConvertError> {
    emit(Output {
        path: input.path.into(),
        kind,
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

// ---- The block file format that layouts, animations and fonts share ----

pub(super) struct Block {
    pub kind: [u8; 4],
    pub at: usize,
    pub size: usize,
}

impl Block {
    pub fn end(&self) -> usize {
        self.at + self.size
    }

    pub fn enter(&self, s: &mut Swap) {
        let name = self.kind.escape_ascii();
        s.enter(
            format!("section {name} at {:#x}", self.at),
            self.at,
            self.end(),
        );
    }
}

pub(super) const FILE_HEADER: usize = 16;

/// Swaps the file header and all block headers. Signatures are swapped like numbers, because the game compares them as
/// such: `'lyt1'`.
pub(super) fn open(s: &mut Swap, magic: &[u8; 4], versions: &[u16]) -> Result<Vec<Block>, String> {
    if s.u32(0)? != u32::from_be_bytes(*magic) || s.u16(4)? != 0xFEFF {
        return s.fail(format!("not a {} file", magic.escape_ascii()));
    }
    let version = s.u16(6)?;
    if !versions.contains(&version) {
        return s.fail(format!("unknown version {version:#x}"));
    }
    let size = s.u32(8)? as usize;
    let mut at = s.u16(12)? as usize;
    let count = s.u16(14)?;
    if size > s.old.len() {
        return s.fail(format!("says {size} bytes, has {}", s.old.len()));
    }
    if at != FILE_HEADER {
        return s.fail(format!("is {at} bytes"));
    }
    let mut blocks = Vec::new();
    for i in 0..count {
        s.enter(format!("section {i} of {count}"), at, size);
        let kind = s.u32(at)?.to_be_bytes();
        let length = s.u32(at + 4)? as usize;
        if length < 8 || length % 4 != 0 || length > size - at {
            let kind = kind.escape_ascii();
            return s.fail(format!("{kind} at {at:#x} has a bad size, {length}"));
        }
        blocks.push(Block {
            kind,
            at,
            size: length,
        });
        at += length;
    }
    Ok(blocks)
}

/// Puts the file together again from the blocks that stay.
fn join(s: Swap, blocks: &[Block], stays: impl Fn(&Block) -> bool) -> Vec<u8> {
    let old = s.finish();
    let mut new = old[..FILE_HEADER].to_vec();
    let mut count = 0;
    for b in blocks.iter().filter(|b| stays(b)) {
        new.extend(&old[b.at..b.end()]);
        count += 1;
    }
    let size = new.len() as u32;
    put_u32(&mut new, 8, size);
    put_u16(&mut new, 14, count);
    new
}

// ---- BRLYT ----

/// The versions `TestFileVersion` takes for this game.
const VERSIONS: [u16; 3] = [8, 9, 10];

pub struct Layout;

impl Converter for Layout {
    fn name(&self) -> &'static str {
        "brlyt"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["brlyt"])
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let data = layout_to_little_endian(input.data).map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::LAYOUT,
            flags: 0,
            data,
        })
    }
}

/// User data (`usd1`) is left out: `Layout::Build` skips it.
pub fn layout_to_little_endian(data: &[u8]) -> Result<Vec<u8>, String> {
    let mut s = Swap::new(data);
    let blocks = open(&mut s, b"RLYT", &VERSIONS)?;
    layout_blocks(&mut s, &blocks)?;
    Ok(join(s, &blocks, |b| &b.kind != b"usd1"))
}

fn layout_blocks(s: &mut Swap, blocks: &[Block]) -> Result<(), String> {
    let (mut textures, mut fonts, mut materials) = (0, 0, 0);
    let (mut panes, mut depth, mut groups) = (0, 0, 0);
    for b in blocks {
        b.enter(s);
        let at = b.at;
        match &b.kind {
            b"lyt1" => {
                s.bytes(at + 8, 4)?;
                s.u32s(at + 12, 2)?;
            }
            b"txl1" => textures = name_list(s, at)?,
            b"fnl1" => fonts = name_list(s, at)?,
            b"mat1" => {
                materials = s.u16(at + 8)?;
                for i in 0..materials as usize {
                    let offset = s.u32(at + 12 + i * 4)?;
                    material(s, at.saturating_add(offset as usize), textures)
                        .map_err(|e| format!("material {i}: {e}"))?;
                }
            }
            b"pan1" | b"bnd1" => pane(s, at)?,
            b"pic1" => {
                pane(s, at)?;
                quad(s, at + PANE, materials)?;
            }
            b"txt1" => text_box(s, at, materials, fonts)?,
            b"wnd1" => window(s, at, materials)?,
            // `pas1` makes the last pane the parent, so there has to be one.
            b"pas1" if panes > 0 => depth += 1,
            b"pae1" if depth > 0 => depth -= 1,
            b"grs1" => groups += 1,
            b"gre1" if groups > 0 => groups -= 1,
            b"pas1" | b"pae1" | b"gre1" => return s.fail("has no matching section before it"),
            b"grp1" => {
                s.bytes(at + 8, 16)?;
                let count = s.u16(at + 24)? as usize;
                s.bytes(at + 28, count * 16)?;
            }
            b"usd1" => {}
            _ => return s.fail("unknown section"),
        }
        panes += usize::from(matches!(
            &b.kind,
            b"pan1" | b"bnd1" | b"pic1" | b"txt1" | b"wnd1"
        ));
    }
    if depth != 0 || groups != 0 {
        return Err("a pane or group list doesn't end".into());
    }
    Ok(())
}

/// Texture and font names: offsets from the start of the entries. Returns how many.
fn name_list(s: &mut Swap, at: usize) -> Result<u16, String> {
    let count = s.u16(at + 8)?;
    let entries = at + 12;
    for i in 0..count as usize {
        let name = s.u32(entries + i * 8)? as usize;
        s.bytes(entries + i * 8 + 4, 1)?;
        s.name(entries.saturating_add(name))?;
    }
    Ok(count)
}

fn material(s: &mut Swap, at: usize, textures: u16) -> Result<(), String> {
    s.need(at, 0x40, 1)?;
    s.bytes(at, 20)?;
    s.u16s(at + 0x14, 12)?; // tevCols
    s.bytes(at + 0x2C, 16)?; // tevKCols
    let bits = s.u32(at + 0x3C)?;
    if bits & 0xF400_0000 != 0 {
        return s.fail(format!("unknown contents {bits:#x}"));
    }
    let count = |shift: u32, length: u32| (bits >> shift & ((1 << length) - 1)) as usize;
    let mut at = at + 0x40;
    for _ in 0..count(0, 4) {
        let index = s.u16(at)?;
        if index >= textures {
            return s.fail(format!("texture {index} of {textures}"));
        }
        s.bytes(at + 2, 2)?;
        at += 4;
    }
    s.u32s(at, count(4, 4) * 5)?; // TexSRT
    at += count(4, 4) * 20;
    // TexCoordGen, ChanCtrl, the material color and TevSwapMode[4]: all bytes.
    let bytes = (count(8, 4) + count(25, 1) + count(27, 1) + count(12, 1)) * 4;
    s.bytes(at, bytes)?;
    at += bytes;
    s.u32s(at, count(13, 2) * 5)?; // indirect TexSRT
    at += count(13, 2) * 20;
    // IndirectStage, TevStage, AlphaCompare and BlendMode: all bytes.
    let bytes = (count(15, 3) + count(18, 5) * 4 + count(23, 1) + count(24, 1)) * 4;
    s.bytes(at, bytes)?;
    Ok(())
}

/// The names of the textures that a `.brlyt` reads in its indirect stages, whose texels move another picture, and of those that it
/// draws. Empty if the file is damaged, which its converter says.
pub fn texture_uses(data: &[u8]) -> [Vec<String>; 2] {
    find_texture_uses(data).unwrap_or_default()
}

fn find_texture_uses(data: &[u8]) -> Option<[Vec<String>; 2]> {
    let be16 = |at: usize| {
        let bytes = data.get(at..at.checked_add(2)?)?.try_into().ok()?;
        Some(usize::from(u16::from_be_bytes(bytes)))
    };
    let be32 = |at: usize| {
        let bytes = data.get(at..at.checked_add(4)?)?.try_into().ok()?;
        Some(u32::from_be_bytes(bytes) as usize)
    };
    if !data.starts_with(b"RLYT") {
        return None;
    }
    let (mut moves, mut drawn) = (Vec::new(), Vec::new());
    let mut names = Vec::new();
    let mut at = be16(12)?;
    for _ in 0..be16(14)? {
        let (kind, size) = (data.get(at..at.checked_add(4)?)?, be32(at + 4)?);
        let entries = at + 12;
        match kind {
            b"txl1" => {
                for i in 0..be16(at + 8)? {
                    let name = data.get(entries.checked_add(be32(entries + i * 8)?)?..)?;
                    let end = name.iter().position(|b| *b == 0)?;
                    names.push(name[..end].escape_ascii().to_string());
                }
            }
            b"mat1" => {
                for i in 0..be16(at + 8)? {
                    // As in `material`.
                    let m = at.checked_add(be32(entries + i * 4)?)?;
                    let bits = be32(m.checked_add(0x3C)?)?;
                    let count = |shift: u32, length: u32| bits >> shift & ((1 << length) - 1);
                    let maps = count(0, 4);
                    let bytes = count(8, 4) + count(25, 1) + count(27, 1) + count(12, 1);
                    let stages =
                        m + 0x40 + maps * 4 + (count(4, 4) + count(13, 2)) * 20 + bytes * 4;
                    let name = |map: usize| Some(names.get(be16(m + 0x40 + map * 4)?).cloned());
                    let mut read = [false; 16];
                    for stage in 0..count(15, 3) {
                        let map = usize::from(*data.get(stages + stage * 4 + 1)?);
                        if map < maps {
                            read[map] = true;
                            moves.extend(name(map)?);
                        }
                    }
                    let stages = stages + count(15, 3) * 4;
                    for stage in 0..count(18, 5) {
                        // `TevStage`: the map's ninth bit says that there is none.
                        let order = data.get(stages + stage * 16 + 2..)?.get(..2)?;
                        let map = usize::from(order[0]);
                        if order[1] & 1 == 0 && map < maps {
                            drawn.extend(name(map)?);
                        }
                    }
                    // Without stages of its own, a material draws what it has.
                    for map in (0..maps).filter(|map| count(18, 5) == 0 && !read[*map]) {
                        drawn.extend(name(map)?);
                    }
                }
            }
            _ => {}
        }
        at = at.checked_add(size.max(8))?;
    }
    Some([moves, drawn])
}

const PANE: usize = 0x4C;

fn pane(s: &mut Swap, at: usize) -> Result<(), String> {
    // Flags, then name and user data: bytes.
    s.bytes(at + 8, 0x1C)?;
    // Translation, rotation, scale, size.
    s.u32s(at + 0x24, 10)
}

fn check_material(s: &mut Swap, at: usize, materials: u16) -> Result<(), String> {
    let index = s.u16(at)?;
    if index >= materials {
        return s.fail(format!("material {index} of {materials}"));
    }
    Ok(())
}

/// Corner colors, material and texture coordinates of a picture or a window's middle.
///
/// The colors are `u32` in the headers, but `ut::Color` stores them unchanged over four bytes, so bytes they are.
fn quad(s: &mut Swap, at: usize, materials: u16) -> Result<(), String> {
    s.bytes(at, 16)?;
    check_material(s, at.saturating_add(16), materials)?;
    let count = s.u8(at + 18)?;
    if count > 8 {
        return s.fail(format!("{count} sets of texture coordinates"));
    }
    s.u32s(at + 20, count as usize * 8)
}

fn text_box(s: &mut Swap, at: usize, materials: u16, fonts: u16) -> Result<(), String> {
    pane(s, at)?;
    s.u16(at + 0x4C)?;
    let length = s.u16(at + 0x4E)? as usize;
    check_material(s, at + 0x50, materials)?;
    let font = s.u16(at + 0x52)?;
    if font >= fonts {
        return s.fail(format!("font {font} of {fonts}"));
    }
    s.bytes(at + 0x54, 2)?;
    let text = s.u32(at + 0x58)? as usize;
    s.bytes(at + 0x5C, 8)?; // colors, see `quad`
    s.u32s(at + 0x64, 4)?;
    if length >= 2 {
        bmg::text_of_length(s, at.saturating_add(text), length)?;
    }
    Ok(())
}

fn window(s: &mut Swap, at: usize, materials: u16) -> Result<(), String> {
    pane(s, at)?;
    s.u32s(at + 0x4C, 4)?;
    let frames = s.u8(at + 0x5C)? as usize;
    let content = s.u32(at + 0x60)? as usize;
    let table = at.saturating_add(s.u32(at + 0x64)? as usize);
    quad(s, at.saturating_add(content), materials)?;
    if frames > 0 {
        s.need(table, frames, 4)?;
    }
    for i in 0..frames {
        let frame = at.saturating_add(s.u32(table + i * 4)? as usize);
        check_material(s, frame, materials)?;
        s.bytes(frame + 2, 1)?;
    }
    Ok(())
}

// ---- BRLAN ----

pub struct Animation;

impl Converter for Animation {
    fn name(&self) -> &'static str {
        "brlan"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["brlan"])
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let data = animation_to_little_endian(input.data).map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::LAYOUT,
            flags: 0,
            data,
        })
    }
}

/// The tag and share blocks (`pat1`, `pah1`) are left out: only `BindAnimationAuto` reads them, and the game's copy of
/// the library doesn't have it.
pub fn animation_to_little_endian(data: &[u8]) -> Result<Vec<u8>, String> {
    let mut s = Swap::new(data);
    let blocks = open(&mut s, b"RLAN", &VERSIONS)?;
    for b in &blocks {
        b.enter(&mut s);
        match &b.kind {
            b"pai1" => animation_block(&mut s, b.at)?,
            b"pat1" | b"pah1" => {}
            _ => return s.fail("unknown section"),
        }
    }
    Ok(join(s, &blocks, |b| &b.kind == b"pai1"))
}

fn animation_block(s: &mut Swap, at: usize) -> Result<(), String> {
    s.u16(at + 8)?;
    s.bytes(at + 10, 1)?;
    let files = s.u16(at + 12)?;
    let contents = s.u16(at + 14)? as usize;
    let table = at.saturating_add(s.u32(at + 16)? as usize);
    let names = at + 20;
    s.u32s(names, files as usize)?;
    for i in 0..files as usize {
        let name = s.u32(names + i * 4)? as usize;
        s.name(names.saturating_add(name))?;
    }
    if contents > 0 {
        s.need(table, contents, 4)?;
    }
    let mut targets = HashSet::new();
    let mut keys = HashMap::new();
    for i in 0..contents {
        let content = at.saturating_add(s.u32(table + i * 4)? as usize);
        s.need(content, 24, 1)?;
        s.bytes(content, 22)?;
        if !s.mark(content) {
            continue;
        }
        let infos = s.u8(content + 20)? as usize;
        if s.u8(content + 21)? > 1 {
            return s.fail(format!("animation {i} is for something unknown"));
        }
        for j in 0..infos {
            let info = content.saturating_add(s.u32(content + 24 + j * 4)? as usize);
            s.need(info, 8, 1)?;
            let kind = s.u32(info)?.to_be_bytes();
            let count = s.u8(info + 4)? as usize;
            let steps = match &kind {
                b"RLPA" | b"RLVC" | b"RLMC" | b"RLTS" | b"RLIM" => false,
                b"RLVI" | b"RLTP" => true,
                _ => {
                    let kind = kind.escape_ascii();
                    return s.fail(format!("unknown animation type {kind}"));
                }
            };
            if !s.mark(info) {
                continue;
            }
            for k in 0..count {
                let target = info.saturating_add(s.u32(info + 8 + k * 4)? as usize);
                if targets.insert((target, steps)) {
                    let files = (&kind == b"RLTP").then_some(files);
                    animation_keys(s, target, steps, files, &mut keys)?;
                }
            }
        }
    }
    Ok(())
}

/// `steps`: frame and a 16-bit value. Otherwise frame, value and slope. `seen` has the key arrays so far, with the
/// highest 16-bit value of each.
fn animation_keys(
    s: &mut Swap,
    target: usize,
    steps: bool,
    files: Option<u16>,
    seen: &mut HashMap<(usize, usize, bool), u16>,
) -> Result<(), String> {
    s.need(target, 12, 1)?;
    s.bytes(target, 2)?;
    let curve = s.u8(target + 2)?;
    // The game goes by the animation type and never looks at this, so it had better agree.
    if curve != if steps { 1 } else { 2 } {
        return s.fail(format!("unexpected curve type {curve}"));
    }
    let count = s.u16(target + 4)? as usize;
    let keys = target.saturating_add(s.u32(target + 8)? as usize);
    if count == 0 {
        return s.fail("a curve without keys");
    }
    let highest = match seen.get(&(keys, count, steps)) {
        Some(highest) => *highest,
        None => {
            let size = if steps { 8 } else { 12 };
            s.need(keys, count, size)?;
            let mut highest = 0;
            for key in (keys..).step_by(size).take(count) {
                // Curves may share all their keys, but not some.
                if !s.first_u32(key)?.1 {
                    return s.fail(format!("curves share some keys at {key:#x}"));
                }
                if steps {
                    highest = highest.max(s.u16(key + 4)?);
                } else {
                    s.u32s(key + 4, 2)?;
                }
            }
            seen.insert((keys, count, steps), highest);
            highest
        }
    };
    match files {
        Some(files) if highest >= files => s.fail(format!("texture {highest} of {files}")),
        _ => Ok(()),
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::super::tex::{self, record::Record, Options, Source};
    use super::super::{convert, convert_with};
    use super::*;

    // ---- Shared by the tests of all converters here ----

    /// Writes big-endian files.
    #[derive(Clone, Default)]
    pub struct Big(pub Vec<u8>);

    impl Big {
        pub fn u8(&mut self, v: u8) -> &mut Self {
            self.bytes(&[v])
        }
        pub fn u16(&mut self, v: u16) -> &mut Self {
            self.bytes(&v.to_be_bytes())
        }
        pub fn u16s(&mut self, v: &[u16]) -> &mut Self {
            v.iter().fold(self, |b, v| b.u16(*v))
        }
        pub fn u32(&mut self, v: u32) -> &mut Self {
            self.bytes(&v.to_be_bytes())
        }
        pub fn u32s(&mut self, v: &[u32]) -> &mut Self {
            v.iter().fold(self, |b, v| b.u32(*v))
        }
        pub fn f32s(&mut self, v: &[f32]) -> &mut Self {
            v.iter().fold(self, |b, v| b.u32(v.to_bits()))
        }
        /// Different floats, so that a mix-up shows.
        pub fn floats(&mut self, count: usize) -> &mut Self {
            let at = self.0.len();
            (0..count).fold(self, |b, i| b.f32s(&[(at + i) as f32 * -0.37]))
        }
        pub fn bytes(&mut self, v: &[u8]) -> &mut Self {
            self.0.extend(v);
            self
        }
        pub fn name(&mut self, v: &str, size: usize) -> &mut Self {
            self.bytes(v.as_bytes()).zeros(size - v.len())
        }
        pub fn zeros(&mut self, count: usize) -> &mut Self {
            self.0.resize(self.0.len() + count, 0);
            self
        }
        pub fn align(&mut self, to: usize) -> &mut Self {
            self.zeros(self.0.len().next_multiple_of(to) - self.0.len())
        }
        pub fn set(&mut self, at: usize, v: u32) -> &mut Self {
            self.0[at..at + 4].copy_from_slice(&v.to_be_bytes());
            self
        }
        pub fn len(&self) -> usize {
            self.0.len()
        }
    }

    pub fn block(kind: &str, body: &Big) -> Vec<u8> {
        let mut b = Big::default();
        b.name(kind, 4).u32(0).bytes(&body.0).align(4);
        let size = b.len() as u32;
        b.set(4, size).0.clone()
    }

    pub fn file(kind: &str, version: u16, blocks: &[Vec<u8>]) -> Vec<u8> {
        let size = 16 + blocks.concat().len();
        let mut b = Big::default();
        b.name(kind, 4).u16(0xFEFF).u16(version).u32(size as u32);
        b.u16(16).u16(blocks.len() as u16).bytes(&blocks.concat());
        b.0
    }

    /// Reads a file in either byte order, the way the console's structs would, and notes what it saw.
    pub struct Reader<'a> {
        pub data: &'a [u8],
        pub little: bool,
        pub seen: Vec<u32>,
    }

    impl<'a> Reader<'a> {
        pub fn new(data: &'a [u8], little: bool) -> Self {
            Reader {
                data,
                little,
                seen: Vec::new(),
            }
        }
        pub fn u8(&self, at: usize) -> usize {
            self.data[at] as usize
        }
        pub fn u16(&self, at: usize) -> usize {
            let b = [self.data[at], self.data[at + 1]];
            if self.little {
                u16::from_le_bytes(b) as usize
            } else {
                u16::from_be_bytes(b) as usize
            }
        }
        pub fn u32(&self, at: usize) -> usize {
            let b = self.data[at..at + 4].try_into().unwrap();
            if self.little {
                u32::from_le_bytes(b) as usize
            } else {
                u32::from_be_bytes(b) as usize
            }
        }
        pub fn see(&mut self, v: usize) {
            self.seen.push(v as u32);
        }
        pub fn see_u8s(&mut self, at: usize, count: usize) {
            (0..count).for_each(|i| self.see(self.u8(at + i)));
        }
        pub fn see_u16s(&mut self, at: usize, count: usize) {
            (0..count).for_each(|i| self.see(self.u16(at + i * 2)));
        }
        pub fn see_u32s(&mut self, at: usize, count: usize) {
            (0..count).for_each(|i| self.see(self.u32(at + i * 4)));
        }
        pub fn see_name(&mut self, at: usize) {
            let length = self.data[at..].iter().position(|b| *b == 0).unwrap();
            self.see_u8s(at, length);
        }
        /// Compares with a constant like `'lyt1'`.
        pub fn is(&self, at: usize, kind: &str) -> bool {
            self.u32(at) == u32::from_be_bytes(kind.as_bytes().try_into().unwrap()) as usize
        }

        /// A text as `CustomTagProcessor` reads it. `length` in characters, or up to the zero.
        pub fn see_text(&mut self, mut at: usize, length: Option<usize>) {
            let end = length.map(|l| at + l * 2);
            loop {
                if end.is_some_and(|end| at >= end) {
                    break;
                }
                let char = self.u16(at);
                self.see(char);
                if char == 0 && end.is_none() {
                    break;
                }
                at += 2;
                if char != 0x1A {
                    continue;
                }
                let (size, group, number) = (self.u8(at), self.u8(at + 1), self.u16(at + 2));
                [size, group, number].into_iter().for_each(|v| self.see(v));
                let (params, room) = (at + 4, size - 6);
                match (group, number) {
                    (1, 0) => self.see_u16s(params, 1),
                    (2 | 10, _) => self.see_u16s(params, room / 2),
                    (6 | 7, _) => self.see_u32s(params, 2),
                    (8, _) => self.see_u32s(params, 1),
                    (5, _) | (255, 0) => self.see_u8s(params, 1),
                    (255, 2) => {
                        self.see_u8s(params, 1);
                        self.see_u16s(params + 1, (room - 2) / 2);
                    }
                    _ => {}
                }
                at += (size - 2) / 2 * 2;
            }
        }
    }

    /// Converts and compares what two readers see. Then does the same with every short file, and with every byte
    /// changed to some other values: an error is fine, a panic or a difference isn't.
    pub fn check(
        old: &[u8],
        convert: impl Fn(&[u8]) -> Result<Vec<u8>, String>,
        see: impl Fn(&[u8], bool) -> Vec<u32>,
    ) -> Vec<u8> {
        let new = convert(old).unwrap();
        assert_eq!(see(old, false), see(&new, true));
        assert_eq!(new, convert(old).unwrap());
        for length in 0..old.len() {
            if let Ok(new) = convert(&old[..length]) {
                assert_eq!(see(&old[..length], false), see(&new, true), "{length}");
            }
        }
        for at in 0..old.len() {
            for value in [0, 1, 2, 4, 0x7F, 0x80, 0xFF, old[at] ^ 8] {
                let mut bad = old.to_vec();
                bad[at] = value;
                if let Ok(new) = convert(&bad) {
                    assert_eq!(see(&bad, false), see(&new, true), "{value} at {at:#x}");
                }
            }
        }
        new
    }

    pub fn error<T: std::fmt::Debug>(r: Result<T, String>, what: &str) {
        let e = r.unwrap_err();
        assert!(e.contains(what), "{e}");
    }

    /// Glues the pixels to the file, so that one slice holds both.
    pub fn glue((mut data, pixels): Split) -> Vec<u8> {
        let size = data.len() as u32;
        data.extend(pixels.unwrap_or_default());
        data.extend(size.to_le_bytes());
        data
    }

    pub fn unglue(glued: &[u8]) -> (&[u8], &[u8]) {
        let (rest, size) = glued.split_at(glued.len() - 4);
        rest.split_at(u32::from_le_bytes(size.try_into().unwrap()) as usize)
    }

    /// What the renderer finds at a texture record, as numbers. Where the pixels are is not part of it.
    pub fn see_record(data: &[u8], at: usize, pixels: &[u8]) -> Vec<u32> {
        let mut r = Record::parse(&data[at..]).unwrap();
        assert_eq!((at % 4, r.pixel_offset % 128), (0, 0));
        let pixels = &pixels[r.pixel_offset as usize..][..r.pixel_size as usize];
        r.pixel_offset = 0;
        let all = r.to_bytes().into_iter().chain(pixels.iter().copied());
        all.map(u32::from).collect()
    }

    /// The same for a texture still in its GX format.
    pub fn see_source(source: &Source, options: &Options) -> Vec<u32> {
        let new = tex::convert(source, options).unwrap();
        see_record(&new.record.to_bytes(), 0, &new.pixels)
    }

    // ---- Layouts ----

    fn names(names: &[&str]) -> Big {
        let mut b = Big::default();
        b.u16(names.len() as u16).zeros(2);
        let mut at = names.len() * 8;
        for n in names {
            b.u32(at as u32).u8(1).zeros(3);
            at += n.len() + 1;
        }
        names.iter().for_each(|n| {
            b.name(n, n.len() + 1);
        });
        b
    }

    fn pane_body(name: &str) -> Big {
        let mut b = Big::default();
        b.bytes(&[1, 4, 200, 0]).name(name, 16).name("user", 8);
        b.floats(10);
        b
    }

    /// [`sample`], where an indirect stage of the first material reads its first texture, `long_name.tpl`.
    pub fn sample_with_offsets() -> Vec<u8> {
        let mut file = sample();
        let stages = file.windows(8).position(|w| w == [12; 8]).unwrap();
        file[stages + 1] = 0;
        file
    }

    #[test]
    fn textures_that_move_another_are_known() {
        assert_eq!(
            texture_uses(&sample()),
            [vec![], vec![]] as [Vec<String>; 2]
        );
        let mut file = sample_with_offsets();
        assert_eq!(texture_uses(&file), [vec!["long_name.tpl"], vec![]]);
        // The first stage draws it too: its map, and a bit that says there is one.
        let order = file.windows(8).position(|w| w[2..] == [12; 6]).unwrap() + 8;
        file[order..order + 4].copy_from_slice(&[0, 0, 0, 0]);
        assert_eq!(texture_uses(&file), [["long_name.tpl"], ["long_name.tpl"]]);
        file[order + 3] = 1;
        assert!(texture_uses(&file)[1].is_empty());
        for at in 0..file.len() {
            texture_uses(&file[..at]);
            let mut bad = file.clone();
            bad[at] = 0xFF;
            texture_uses(&bad);
        }
    }

    /// Every kind of section, and a material with everything in it.
    fn sample() -> Vec<u8> {
        let mut size = Big::default();
        size.bytes(&[1, 0, 0, 0]).f32s(&[608.0, 456.0]);

        let mut full = Big::default();
        full.name("Full", 20).u16s(&[1, 2, 3, 4, 5, 6, 0xFFFF]);
        full.u16s(&[8, 9, 10, 11, 0xFC00]).bytes(&[7; 16]);
        let bits = 2 | 1 << 4 | 2 << 8 | 1 << 12 | 1 << 13 | 2 << 15 | 3 << 18;
        full.u32(bits | 1 << 23 | 1 << 24 | 1 << 25 | 1 << 27);
        full.u16(1).bytes(&[5, 6]).u16(0).bytes(&[1, 2]).floats(5);
        full.bytes(&[11; 20]).floats(5).bytes(&[12; 8 + 48 + 8]);
        let mut plain = Big::default();
        plain.name("Plain", 20).zeros(24 + 16 + 4);
        let mut materials = Big::default();
        materials.u16(2).zeros(2).u32(20);
        materials.u32(20 + full.len() as u32).bytes(&full.0);
        materials.bytes(&plain.0);

        let mut picture = pane_body("Picture");
        picture.u32s(&[0x11223344, 0xFF000000, 3, 4]);
        picture.u16(1).bytes(&[2, 0]).floats(16);
        let mut text = pane_body("Text");
        text.u16s(&[64, 22, 0, 1]).bytes(&[4, 0, 0, 0]).u32(0x74);
        text.u32s(&[0x01020304, 0x05060708]).floats(4);
        text.u16s(&[
            0x48, 0x1A, 0x08FF, 0, 0x0300, 0x69, 0x1A, 0x0603, 9, 0x21, 0,
        ]);
        let mut window = pane_body("Window");
        window.floats(4).bytes(&[2, 0, 0, 0]).u32s(&[0x68, 0x9C]);
        window.bytes(&[9; 16]).u16(0).bytes(&[1, 0]).floats(8);
        window.u32s(&[0xA4, 0xA8]).u16(1).bytes(&[3, 0]);
        window.u16(0).bytes(&[1, 0]);
        let mut group = Big::default();
        group.name("Group", 16).u16(2).zeros(2);
        group.name("Picture", 16).name("Text", 16);
        let mut root = Big::default();
        root.name("RootGroup", 16).u16(0).zeros(2);
        let mut user = Big::default();
        user.u16(1).zeros(2).u32s(&[12, 13, 14]);
        let none = Big::default();
        file(
            "RLYT",
            8,
            &[
                block("lyt1", &size),
                block("txl1", &names(&["a.tpl", "long_name.tpl"])),
                block("fnl1", &names(&["x.brfnt", "y.brfnt"])),
                block("mat1", &materials),
                block("pan1", &pane_body("Root")),
                block("usd1", &user),
                block("pas1", &none),
                block("pic1", &picture),
                block("txt1", &text),
                block("wnd1", &window),
                block("bnd1", &pane_body("Bounding")),
                block("pae1", &none),
                block("grp1", &root),
                block("grs1", &none),
                block("grp1", &group),
                block("gre1", &none),
            ],
        )
    }

    /// `Layout::Build` and the constructors it calls.
    fn see_layout(data: &[u8], little: bool) -> Vec<u32> {
        let mut r = Reader::new(data, little);
        assert!(r.is(0, "RLYT") && r.u16(4) == 0xFEFF);
        let (mut textures, mut fonts, mut materials) = (0, 0, 0);
        let mut at = r.u16(12);
        for _ in 0..r.u16(14) {
            let name = |list: usize, i: usize, r: &mut Reader| {
                r.see_name(list + 12 + r.u32(list + 12 + i * 8));
            };
            let see_material = |i: usize, r: &mut Reader| {
                let m = materials + r.u32(materials + 12 + i * 4);
                r.see_name(m);
                r.see_u16s(m + 20, 12);
                r.see_u8s(m + 44, 16);
                let bits = r.u32(m + 60);
                let get = |pos: usize, len: usize| bits >> pos & ((1 << len) - 1);
                let mut m = m + 64;
                for _ in 0..get(0, 4) {
                    name(textures, r.u16(m), r);
                    r.see_u8s(m + 2, 2);
                    m += 4;
                }
                r.see_u32s(m, get(4, 4) * 5);
                m += get(4, 4) * 20;
                let bytes = (get(8, 4) + get(25, 1) + get(27, 1) + get(12, 1)) * 4;
                r.see_u8s(m, bytes);
                m += bytes;
                r.see_u32s(m, get(13, 2) * 5);
                m += get(13, 2) * 20;
                let bytes = get(15, 3) * 4 + get(18, 5) * 16 + get(23, 1) * 4 + get(24, 1) * 4;
                r.see_u8s(m, bytes);
            };
            let see_quad = |q: usize, r: &mut Reader| {
                r.see_u8s(q, 16);
                see_material(r.u16(q + 16), r);
                r.see_u32s(q + 20, r.u8(q + 18) * 8);
            };
            let kind = r.u32(at) as u32;
            let is_pane = ["pan1", "pic1", "txt1", "wnd1", "bnd1"].map(|k| r.is(at, k));
            if is_pane.contains(&true) {
                r.see_u8s(at + 8, 0x1C);
                r.see_u32s(at + 0x24, 10);
            }
            match &kind.to_be_bytes() {
                b"lyt1" => {
                    r.see_u8s(at + 8, 1);
                    r.see_u32s(at + 12, 2);
                }
                b"txl1" => textures = at,
                b"fnl1" => fonts = at,
                b"mat1" => materials = at,
                b"pic1" => see_quad(at + 0x4C, &mut r),
                b"txt1" => {
                    r.see_u16s(at + 0x4C, 2);
                    see_material(r.u16(at + 0x50), &mut r);
                    name(fonts, r.u16(at + 0x52), &mut r);
                    r.see_u8s(at + 0x54, 2);
                    if r.u16(at + 0x4E) >= 2 {
                        let length = r.u16(at + 0x4E) / 2 - 1;
                        r.see_text(at + r.u32(at + 0x58), Some(length));
                    }
                    r.see_u8s(at + 0x5C, 8);
                    r.see_u32s(at + 0x64, 4);
                }
                b"wnd1" => {
                    r.see_u32s(at + 0x4C, 4);
                    see_quad(at + r.u32(at + 0x60), &mut r);
                    for i in 0..r.u8(at + 0x5C) {
                        let frame = at + r.u32(at + r.u32(at + 0x64) + i * 4);
                        see_material(r.u16(frame), &mut r);
                        r.see_u8s(frame + 2, 1);
                    }
                }
                b"grp1" => {
                    r.see_u8s(at + 8, 16);
                    r.see_u8s(at + 28, r.u16(at + 24) * 16);
                }
                _ => {}
            }
            at += r.u32(at + 4);
        }
        r.seen
    }

    #[test]
    fn layouts_read_the_same() {
        let old = sample();
        let new = check(&old, layout_to_little_endian, see_layout);
        // The user data went, and the header knows.
        assert_eq!(new.len(), old.len() - 24);
        assert_eq!(new[8..12], (new.len() as u32).to_le_bytes());
        assert_eq!(new[14], 15);
        // By hand: screen size, and a corner color that stays in RGBA order.
        assert_eq!(new[16 + 12..16 + 16], 608.0f32.to_le_bytes());
        let picture = new.windows(4).position(|w| w == b"1cip").unwrap();
        assert_eq!(new[picture + 0x4C..][..4], [0x11, 0x22, 0x33, 0x44]);
    }

    #[test]
    fn layout_mistakes_are_named() {
        let run = |version, blocks: &[Vec<u8>]| {
            layout_to_little_endian(&file("RLYT", version, blocks)).map(drop)
        };
        let none = Big::default();
        let pan = block("pan1", &pane_body("a"));
        error(
            run(8, &[block("xyz1", &none)]),
            "section xyz1 at 0x10: unknown",
        );
        error(run(11, &[]), "unknown version 0xb");
        error(run(8, &[block("pas1", &none)]), "no matching");
        error(run(8, &[pan.clone(), block("pas1", &none)]), "doesn't end");
        let mut picture = pane_body("p");
        picture.zeros(20);
        error(run(8, &[block("pic1", &picture)]), "material 0 of 0");
        assert!(run(10, &[pan]).is_ok());
        error(layout_to_little_endian(&file("RLAN", 8, &[])), "not a RLYT");
    }

    // ---- Animations ----

    fn animation_sample() -> Vec<u8> {
        let mut b = Big::default();
        b.u16(120).bytes(&[1, 0]).u16(2).u16(2).u32(40);
        // File names, then the table of contents at 40.
        b.u32s(&[8, 14]).name("a.tpl", 6).name("b.tpl", 6);
        b.u32s(&[48, 0]);
        let content = |b: &mut Big, name: &str, material: u8, infos: &[(&str, &[Big])]| {
            let start = b.len();
            b.name(name, 20).bytes(&[infos.len() as u8, material, 0, 0]);
            b.zeros(infos.len() * 4);
            for (i, (kind, targets)) in infos.iter().enumerate() {
                let info = b.len();
                b.set(start + 24 + i * 4, (info - start) as u32);
                b.name(kind, 4).bytes(&[targets.len() as u8, 0, 0, 0]);
                b.zeros(targets.len() * 4);
                for (j, t) in targets.iter().enumerate() {
                    let target = b.len();
                    b.set(info + 8 + j * 4, (target - info) as u32);
                    b.bytes(&t.0);
                }
            }
        };
        let smooth = |id: u8, target: u8, keys: &[f32]| {
            let mut t = Big::default();
            t.bytes(&[id, target, 2, 0]).u16(keys.len() as u16 / 3);
            t.zeros(2).u32(12).f32s(keys);
            t
        };
        let steps = |id: u8, keys: &[(f32, u16)]| {
            let mut t = Big::default();
            t.bytes(&[id, 0, 1, 0]).u16(keys.len() as u16);
            t.zeros(2).u32(12);
            keys.iter().for_each(|(f, v)| {
                t.f32s(&[*f]).u16(*v).zeros(2);
            });
            t
        };
        content(
            &mut b,
            "Pane",
            0,
            &[
                ("RLPA", &[smooth(0, 3, &[0.0, 1.0, 0.5, 60.0, 9.0, -1.0])]),
                ("RLVI", &[steps(0, &[(0.0, 1), (30.0, 0)])]),
                ("RLVC", &[smooth(0, 1, &[0.0, 255.0, 0.0])]),
            ],
        );
        let second = b.len() as u32 + 8;
        b.set(36, second);
        content(
            &mut b,
            "Material",
            1,
            &[
                ("RLMC", &[smooth(0, 5, &[0.0, -20.0, 0.0])]),
                ("RLTS", &[smooth(0, 1, &[0.0, 2.0, 0.0])]),
                ("RLTP", &[steps(0, &[(0.0, 0), (10.0, 1)])]),
                ("RLIM", &[smooth(0, 1, &[0.0, 3.0, 0.0])]),
            ],
        );
        let mut tag = Big::default();
        tag.u16s(&[0, 1]).u32s(&[28, 36]).u16s(&[0, 120]);
        file("RLAN", 8, &[block("pat1", &tag), block("pai1", &b)])
    }

    /// `AnimResource::Set`, `SetResource` and `Animate`.
    fn see_animation(data: &[u8], little: bool) -> Vec<u32> {
        let mut r = Reader::new(data, little);
        assert!(r.is(0, "RLAN"));
        let mut b = r.u16(12);
        let mut left = r.u16(14);
        while left > 0 && !r.is(b, "pai1") {
            b += r.u32(b + 4);
            left -= 1;
        }
        if left == 0 {
            return r.seen;
        }
        r.see_u16s(b + 8, 1);
        r.see_u8s(b + 10, 1);
        for i in 0..r.u16(b + 12) {
            r.see_name(b + 20 + r.u32(b + 20 + i * 4));
        }
        let table = b + r.u32(b + 16);
        for i in 0..r.u16(b + 14) {
            let content = b + r.u32(table + i * 4);
            r.see_u8s(content, 22);
            for j in 0..r.u8(content + 20) {
                let info = content + r.u32(content + 24 + j * 4);
                r.see_u32s(info, 1);
                let steps = r.is(info, "RLVI") || r.is(info, "RLTP");
                for k in 0..r.u8(info + 4) {
                    let target = info + r.u32(info + 8 + k * 4);
                    r.see_u8s(target, 2);
                    let keys = target + r.u32(target + 8);
                    for n in 0..r.u16(target + 4) {
                        if steps {
                            r.see_u32s(keys + n * 8, 1);
                            r.see_u16s(keys + n * 8 + 4, 1);
                        } else {
                            r.see_u32s(keys + n * 12, 3);
                        }
                    }
                }
            }
        }
        r.seen
    }

    #[test]
    fn animations_read_the_same() {
        let old = animation_sample();
        let new = check(&old, animation_to_little_endian, see_animation);
        // The tag block went.
        assert_eq!((new.len(), new[14]), (old.len() - 24, 1));
        assert_eq!(new[16..20], *b"1iap");
        assert_eq!(new[24..26], [120, 0]);
    }

    #[test]
    fn animation_mistakes_are_named() {
        let old = animation_sample();
        let with = |from: &[u8], to: &[u8]| {
            let at = old.windows(from.len()).position(|w| w == from).unwrap();
            let mut bad = old.clone();
            bad[at..at + to.len()].copy_from_slice(to);
            animation_to_little_endian(&bad)
        };
        error(with(b"RLTS", b"RLXX"), "unknown animation type RLXX");
        error(with(b"pat1", b"pzz1"), "section pzz1");
        error(with(&[0, 0, 1, 0, 0, 2], &[0, 0, 2]), "unexpected curve");
        error(
            with(&[0x41, 0x20, 0, 0, 0, 1], &[0x41, 0x20, 0, 0, 0, 2]),
            "texture 2 of 2",
        );
    }

    #[test]
    fn files_are_known_by_name() {
        let (layout, animation) = (sample(), animation_sample());
        for (path, data) in [
            ("a.arc/blyt/X.BRLYT", &layout),
            ("a.arc/anim/x.brlan", &animation),
        ] {
            let mut kinds = Vec::new();
            convert(&Input::new(path, data), &mut |o| {
                kinds.push((o.path, o.kind));
                Ok(())
            })
            .unwrap();
            assert_eq!(kinds, [(path.to_string(), Kind::LAYOUT)]);
        }
        // Nothing in the game reads these.
        let e = convert_with(
            super::super::CONVERTERS,
            &Input::new("x.brlct", b""),
            &mut |_| Ok(()),
        );
        assert!(matches!(e, Err(ConvertError::UnknownType { .. })));
    }
}
