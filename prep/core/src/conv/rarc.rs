//! RARC archives become a file list and the converted files, one after another in the pack.
//!
//! The list answers everything the game asks a `JKRArchive`; `docs/prep-tool.md` has the layout and how the console
//! uses it. It comes first and holds sizes after conversion, so one archive's outputs are held until all are known.

use std::borrow::Cow;
use std::collections::{BTreeMap, HashMap, HashSet};

use super::j3d::pattern::{self, Pattern};
use super::tex::exceptions::Rule;
use super::tex::record::{self, Record, MAGIC, RECORD_SIZE};
use super::{be, convert, yaz0, ConvertError, Converter, Emit, Input, Output, LEFT_OUT};
use crate::pack::format::{canonical_path, pad_to_sector, Kind, FLAG_GPU, MAX_PATH, SECTOR};
use crate::pack::sha1::sha1;

pub const LIST_MAGIC: [u8; 4] = *b"GXAR";
pub const LIST_VERSION: u16 = 2;
pub const LIST_HEADER: usize = 32;
pub const LIST_FOLDER: usize = 12;
pub const LIST_ENTRY: usize = 20;
/// What comes before the pictures, and each of them.
pub const LIST_PICTURES: usize = 16;
pub const LIST_PICTURE: usize = 24;
/// Smaller pictures aren't worth their row.
const SHARED_FROM: usize = 1024;

/// `flags` of an entry.
pub const ENTRY_GPU: u8 = 1 << 0;
pub const ENTRY_FOLDER: u8 = 1 << 1;
/// The entry's data is the list of an archive inside this one, and its files follow it.
pub const ENTRY_ARCHIVE: u8 = 1 << 2;

/// Files in memory start on these. 32 is what the Wii gives them; 128 is what the GPU needs for a texture.
pub const ALIGN_CPU: u32 = 32;
pub const ALIGN_GPU: u32 = 128;

/// Converted bytes held at a time: one archive from the disc with everything in it. The Wii has 88 MB, so this is a
/// damaged or hostile file, not a big one.
pub const MAX_HELD: usize = 128 << 20;

// The disc's sizes.
const FOLDER: usize = 16;
const ENTRY: usize = 20;

// `JKRArchive::EFileFlag`
const ATTR_FOLDER: u8 = 0x02;
/// Compressed, and compressed with Yaz0. After conversion only true for what [`Converter::stays_packed`].
const ATTR_COMPRESSED: u8 = 0x84;

pub struct Archive;

impl Converter for Archive {
    fn name(&self) -> &'static str {
        "rarc"
    }

    fn matches(&self, input: &Input) -> bool {
        input.data.starts_with(b"RARC")
    }

    fn by_signature(&self) -> bool {
        true
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let bad = |reason: String| input.bad(self.name(), reason);
        let mut source = Source::parse(input.data).map_err(bad)?;
        let mut paths = source.paths(input.path).map_err(bad)?;

        let mut held: Vec<Output> = Vec::new();
        let mut held_bytes = 0;
        let mut converted = Vec::new();
        // Which entries stay on the list.
        let mut stays = Vec::new();
        let mut left_out = Vec::new();
        // Files that say something about others, as they are: one can be compressed by itself.
        fn plain(data: &[u8]) -> Cow<'_, [u8]> {
            if yaz0::is_compressed(data) {
                // What is wrong with it, its own conversion says.
                yaz0::decompress(data).unwrap_or_default().into()
            } else {
                data.into()
            }
        }
        // Only a layout or a model knows what these textures are for, and they are files of their own.
        let entries = source.entries.iter();
        let mut uses = [Vec::new(), Vec::new()];
        for e in entries {
            if ends_in(e.name, b".brlyt") {
                let [moves, drawn] = super::lyt::texture_uses(&plain(e.data));
                uses[0].extend(moves);
                uses[1].extend(drawn);
            } else if ends_in(e.name, b".bdl") {
                uses[0].extend(super::j3d::model::normal_maps(&plain(e.data)));
            }
        }
        let animations = source.entries.iter().filter(|e| ends_in(e.name, b".btp"));
        let patterns: Vec<Pattern> = animations
            .filter_map(|e| pattern::patterns(&plain(e.data)))
            .flatten()
            .collect();
        for (entry, path) in source.entries.iter().zip(&paths) {
            stays.push(true);
            if entry.folder.is_some() {
                converted.push(Vec::new());
                continue;
            }
            let mut outputs = Vec::new();
            let [moves, drawn] = [0, 1].map(|i| {
                let mut names = uses[i].iter().map(String::as_bytes);
                names.any(|name| entry.name.eq_ignore_ascii_case(name))
            });
            let file = input
                .nested(path, entry.data)?
                .moving_another(Rule::for_uses(moves, drawn))
                .animated_by(&patterns);
            convert(&file, &mut |o| {
                if o.kind == LEFT_OUT {
                    // It may also be a file of an archive in here, whose list knows about it already.
                    if o.path == *path {
                        stays.pop();
                        stays.push(false);
                    }
                    left_out.push(o);
                    return Ok(());
                }
                held_bytes += o.data.len() + o.path.len() + 64;
                if held_bytes > MAX_HELD {
                    return Err(bad("holds over 128 MiB".into()));
                }
                let mut now = Held::of(&o);
                if let Some(of) = o.path.strip_suffix("/pixels") {
                    if let Some(main) = held.iter().rev().find(|h| h.path == of) {
                        now.pictures = pictures(&main.data, &o.data);
                    }
                }
                outputs.push(now);
                held.push(o);
                Ok(())
            })?;
            converted.push(outputs);
        }
        if stays.contains(&false) {
            source.keep(&stays);
            let mut n = stays.iter();
            paths.retain(|_| *n.next().unwrap_or(&true));
            let mut n = stays.iter();
            converted.retain(|_| *n.next().unwrap_or(&true));
        }

        let list = source.list(&paths, &converted).map_err(bad)?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::ARCHIVE,
            flags: 0,
            data: list,
        })?;
        held.into_iter().chain(left_out).try_for_each(emit)
    }
}

fn ends_in(name: &[u8], extension: &[u8]) -> bool {
    name.len()
        .checked_sub(extension.len())
        .is_some_and(|at| name[at..].eq_ignore_ascii_case(extension))
}

/// What the list needs to know about an output.
struct Held {
    path: String,
    size: u32,
    gpu: bool,
    /// Still Yaz0: `size` is that of the packed data, as on the disc.
    packed: bool,
    /// Sectors, CPU bytes and GPU bytes of the files that follow a nested list, from its header.
    archive: Option<[u32; 3]>,
    /// Of a file's pixels, one after another. Empty: nobody else can have them.
    pictures: Vec<Picture>,
}

/// A picture that other archives may have too, or a part of the pixels that isn't shared: then `id` is 0.
#[derive(Clone, Copy, Debug, PartialEq)]
struct Picture {
    id: u64,
    size: u32,
}

/// The pictures in a file's pixels, by the records in the file. They have to fill the pixels without lying over each other.
fn pictures(file: &[u8], pixels: &[u8]) -> Vec<Picture> {
    let mut found: BTreeMap<usize, (usize, Option<[u8; 10]>)> = BTreeMap::new();
    let mut at = 0;
    while at + RECORD_SIZE <= file.len() {
        let record = (file[at..at + 4] == MAGIC).then(|| Record::parse(&file[at..]));
        let Some(Ok(r)) = record else {
            at += 4;
            continue;
        };
        at += RECORD_SIZE;
        // Size, format, mip levels and use: the same bytes can be another picture
        let mut looks = [0; 10];
        looks[..4].copy_from_slice(&r.to_bytes()[0x0C..0x10]);
        looks[4..6].copy_from_slice(&r.width.to_le_bytes());
        looks[6..8].copy_from_slice(&r.height.to_le_bytes());
        looks[8] = r.levels;
        looks[9] = u8::from(r.flags & record::ONE_WAY != 0);
        let changes = r.flags & (record::OFFSETS | record::ONE_WAY);
        let looks = (changes != record::OFFSETS).then_some(looks);
        let size = r.pixel_size as usize;
        let known = found
            .entry(r.pixel_offset as usize)
            .or_insert((size, looks));
        if known.0 != size {
            return Vec::new();
        }
        if known.1 != looks {
            known.1 = None;
        }
    }
    let mut out: Vec<Picture> = Vec::new();
    let mut end = 0;
    for (from, (size, looks)) in found {
        let Some(data) = pixels.get(from..from.saturating_add(size)) else {
            return Vec::new();
        };
        if from != end {
            return Vec::new();
        }
        end += size;
        let id = match looks {
            Some(looks) if size >= SHARED_FROM => {
                let hash = sha1(&[&looks[..], data].concat());
                let first = hash.first_chunk().copied().unwrap_or_default();
                // The last bit says that the console rewrites it
                let number = u64::from_le_bytes(first) << 1 >> 1 | u64::from(looks[9]) << 63;
                number.max(1)
            }
            _ => 0,
        };
        match out.last_mut() {
            Some(last) if id == 0 && last.id == 0 => last.size += size as u32,
            _ => out.push(Picture {
                id,
                size: size as u32,
            }),
        }
    }
    if end != pixels.len() || out.iter().all(|p| p.id == 0) {
        out.clear();
    }
    out
}

impl Held {
    fn of(o: &Output) -> Self {
        let field = |at: usize| {
            let b = o.data.get(at..at + 4)?.try_into().ok()?;
            Some(u32::from_le_bytes(b))
        };
        Held {
            path: o.path.clone(),
            size: o.data.len() as u32,
            gpu: o.flags & FLAG_GPU != 0,
            packed: o.kind == Kind::SEQUENCE && yaz0::stays_packed(&o.data),
            archive: match o.kind {
                Kind::ARCHIVE => (|| Some([field(0x10)?, field(0x18)?, field(0x1C)?]))(),
                _ => None,
            },
            pictures: Vec::new(),
        }
    }

    fn sectors(&self) -> u32 {
        (pad_to_sector(self.size as u64) / SECTOR as u64) as u32
    }
}

struct Folder {
    tag: u32,
    /// Range of [`Source::entries`].
    first: usize,
    count: usize,
    /// What `countFile` gives on the Wii, with `.` and `..`.
    wii_count: u16,
}

struct Entry<'a> {
    name: &'a [u8],
    id: u16,
    attr: u8,
    /// For a folder, its number.
    folder: Option<usize>,
    data: &'a [u8],
}

/// A RARC file, checked. Entries are in the disc's order without the `.` and `..` of each folder.
struct Source<'a> {
    root_name: &'a [u8],
    folders: Vec<Folder>,
    entries: Vec<Entry<'a>>,
}

impl<'a> Source<'a> {
    fn parse(data: &'a [u8]) -> Result<Self, String> {
        const CUT: &str = "cut short";
        // Offsets are 32-bit; added as u64 so they can't wrap in the wasm build.
        let word = |base: usize, at: usize| {
            be::u32(data, base.checked_add(at).ok_or(CUT)?).ok_or(CUT.to_string())
        };
        let place = |base: usize, offset: u32| {
            let at = base as u64 + offset as u64;
            let at = usize::try_from(at).ok().filter(|a| *a <= data.len());
            at.ok_or(CUT.to_string())
        };
        let info = place(0, word(0, 0x08)?)?;
        let files_at = place(info, word(0, 0x0C)?)?;
        let folder_count = word(info, 0x00)? as usize;
        let folders_at = place(info, word(info, 0x04)?)?;
        let entry_count = word(info, 0x08)? as usize;
        let entries_at = place(info, word(info, 0x0C)?)?;
        let names_size = word(info, 0x10)? as usize;
        let names_at = place(info, word(info, 0x14)?)?;
        // Both are 16-bit in the list. File IDs already are on the disc.
        if folder_count == 0 || folder_count > 0xFFFF || entry_count > 0xFFFF {
            return Err(format!("{folder_count} folders and {entry_count} entries"));
        }
        let table = |at: usize, count: usize, size: usize| {
            data[at..]
                .get(..count * size)
                .ok_or("cut short in its tables")
        };
        let raw_folders = table(folders_at, folder_count, FOLDER)?;
        let raw_entries = table(entries_at, entry_count, ENTRY)?;
        let names = table(names_at, names_size, 1)?;
        let name = |offset: usize| -> Result<&'a [u8], String> {
            let from = names.get(offset..).ok_or("a name is outside the file")?;
            let from = &from[..from.len().min(MAX_PATH + 1)];
            match from.iter().position(|b| *b == 0) {
                Some(0) => Err("an entry has no name".into()),
                Some(n) => Ok(&from[..n]),
                None => Err("a name is too long".into()),
            }
        };
        let raw_entry = |i: usize| -> Result<Entry<'a>, String> {
            let e = &raw_entries[i * ENTRY..][..ENTRY];
            let word = |at: usize| u32::from_be_bytes([e[at], e[at + 1], e[at + 2], e[at + 3]]);
            let attr = e[4];
            let name = name(word(4) as usize & 0xFF_FFFF)?;
            let is_folder = attr & ATTR_FOLDER != 0;
            let contents = if is_folder {
                &[][..]
            } else {
                let at = place(files_at, word(8))?;
                let size = word(12) as usize;
                data[at..]
                    .get(..size)
                    .ok_or_else(|| format!("{}: outside the archive", escape(name)))?
            };
            Ok(Entry {
                name,
                id: u16::from_be_bytes([e[0], e[1]]),
                attr: attr & !ATTR_COMPRESSED,
                folder: is_folder.then_some(word(8) as usize),
                data: contents,
            })
        };

        // Which folder each entry is in.
        let mut parents = vec![None; entry_count];
        let mut ranges = Vec::new();
        for (n, f) in raw_folders.chunks_exact(FOLDER).enumerate() {
            let count = u16::from_be_bytes([f[10], f[11]]);
            let first = u32::from_be_bytes([f[12], f[13], f[14], f[15]]) as usize;
            let range = first
                .checked_add(count as usize)
                .and_then(|end| parents.get_mut(first..end))
                .ok_or_else(|| format!("folder {n} has entries that don't exist"))?;
            for p in range {
                if p.replace(n).is_some() {
                    return Err(format!("folder {n} shares entries with another"));
                }
            }
            ranges.push((f, first, count));
        }

        let mut entries = Vec::with_capacity(entry_count);
        // Where each old entry went, so folders can be renumbered.
        let mut moved = Vec::with_capacity(entry_count + 1);
        let mut reached = vec![false; folder_count];
        reached[0] = true;
        let mut ids = HashSet::new();
        for (i, parent) in parents.iter().enumerate() {
            moved.push(entries.len());
            let entry = raw_entry(i)?;
            // The game could still get at it by number or bare name, but no tool makes these.
            if parent.is_none() {
                return Err(format!("{}: entry {i} is in no folder", escape(entry.name)));
            }
            match entry.folder {
                Some(_) if matches!(entry.name, b"." | b"..") => continue,
                Some(f) => match reached.get_mut(f) {
                    Some(r) if !*r => *r = true,
                    _ => return Err(format!("folder {f} is missing or in two places")),
                },
                None if entry.id != 0xFFFF && !ids.insert(entry.id) => {
                    return Err(format!("two files with ID {}", entry.id));
                }
                None => {}
            }
            entries.push(entry);
        }
        moved.push(entries.len());
        if let Some(f) = reached.iter().position(|r| !r) {
            return Err(format!("folder {f} is not in any folder"));
        }

        let folders = ranges.iter().map(|(f, first, count)| Folder {
            tag: u32::from_be_bytes([f[0], f[1], f[2], f[3]]),
            first: moved[*first],
            count: moved[first + *count as usize] - moved[*first],
            wii_count: *count,
        });
        let root = u32::from_be_bytes([
            raw_folders[4],
            raw_folders[5],
            raw_folders[6],
            raw_folders[7],
        ]);
        Ok(Source {
            root_name: name(root as usize)?,
            folders: folders.collect(),
            entries,
        })
    }

    /// Takes files off the list, as if they had never been in the archive. File IDs stay what they are.
    fn keep(&mut self, stays: &[bool]) {
        let mut moved = vec![0];
        for (i, stays) in stays.iter().enumerate() {
            moved.push(moved[i] + usize::from(*stays));
        }
        for f in &mut self.folders {
            let count = moved[f.first + f.count] - moved[f.first];
            f.wii_count -= (f.count - count) as u16;
            (f.first, f.count) = (moved[f.first], count);
        }
        let mut n = stays.iter();
        self.entries.retain(|_| *n.next().unwrap_or(&true));
    }

    /// Where each entry goes in the pack: the archive's path, then the folders, then the name. The root folder's own
    /// name is left out, as in the paths the game uses.
    fn paths(&self, archive: &str) -> Result<Vec<String>, String> {
        let mut folders: Vec<Option<String>> = vec![None; self.folders.len()];
        folders[0] = Some(archive.to_ascii_lowercase());
        let mut paths = vec![String::new(); self.entries.len()];
        // Every folder but the first is in exactly one other, so each comes up once.
        let mut queue = vec![0];
        let mut seen = HashSet::new();
        while let Some(n) = queue.pop() {
            let folder = &self.folders[n];
            let above = folders[n].take().unwrap_or_default();
            let range = folder.first..folder.first + folder.count;
            for (entry, path_out) in self.entries[range.clone()].iter().zip(&mut paths[range]) {
                let path = format!("{above}/{}", escape(entry.name));
                if canonical_path(&path).as_ref() != Some(&path) {
                    return Err(format!("{path}: this path can't be stored in a pack"));
                }
                if !seen.insert(path.clone()) {
                    return Err(format!("{path}: in there twice"));
                }
                if let Some(f) = entry.folder {
                    folders[f] = Some(path.clone());
                    queue.push(f);
                }
                *path_out = path;
            }
        }
        // Folders that only contain each other are never reached from the first.
        if paths.iter().any(String::is_empty) {
            return Err("has folders in a circle".into());
        }
        Ok(paths)
    }

    /// The list. `converted` has the outputs of each entry.
    fn list(&self, paths: &[String], converted: &[Vec<Held>]) -> Result<Vec<u8>, String> {
        let mut names = Names::default();
        let root_name = names.add(self.root_name)?;
        let mut entries = Vec::new();
        let mut parts = Vec::new();
        // With the number of the part, and of the row before that has the same picture
        let mut pictures: Vec<(Picture, u16, u16)> = Vec::new();
        let mut known: HashMap<(u64, u32), u16> = HashMap::new();
        let mut twice = 0;
        let (mut sector, mut cpu, mut gpu) = (0u32, 0u32, 0u32);

        for (i, ((entry, path), outputs)) in
            self.entries.iter().zip(paths).zip(converted).enumerate()
        {
            let mut row = Row {
                hash: name_hash(entry.name),
                name: names.add(entry.name)?,
                id: entry.id,
                attr: entry.attr,
                ..Row::default()
            };
            if let Some(f) = entry.folder {
                row.size = f as u32;
                row.flags = ENTRY_FOLDER;
                entries.push(row);
                continue;
            }
            // Can't overflow: MAX_HELD limits all of these together.
            let mut place = |o: &Held| {
                let at = sector;
                sector += o.sectors();
                // An empty file still gets an address of its own, because the game looks files up by address.
                let (total, align) = match o.gpu {
                    true => (&mut gpu, ALIGN_GPU),
                    false => (&mut cpu, ALIGN_CPU),
                };
                *total += o.size.max(1).next_multiple_of(align);
                at
            };
            let mut main = outputs.iter().filter(|o| o.path == *path);
            let (Some(o), None) = (main.next(), main.next()) else {
                return Err(format!("{path}: its converter gave no main file, or two"));
            };
            row.size = o.size;
            if o.packed {
                row.attr |= ATTR_COMPRESSED;
            }
            if let Some([inner_sectors, inner_cpu, inner_gpu]) = o.archive {
                row.flags = ENTRY_ARCHIVE;
                row.data = place(o);
                sector += inner_sectors;
                cpu += inner_cpu;
                gpu += inner_gpu;
                entries.push(row);
                continue;
            }
            for o in outputs {
                let flags = if o.gpu { ENTRY_GPU } else { 0 };
                let data = place(o);
                if o.path == *path {
                    (row.flags, row.data) = (flags, data);
                    continue;
                }
                let part = o.path.strip_prefix(path.as_str());
                let part = part.and_then(|p| p.strip_prefix('/'));
                let part =
                    part.ok_or_else(|| format!("{path}: its converter also gave {}", o.path))?;
                let number =
                    u16::try_from(parts.len()).map_err(|_| "has over 65535 extra files")?;
                for p in &o.pictures {
                    let row = u16::try_from(pictures.len() + 1).unwrap_or(0);
                    let mut same = 0;
                    if p.id != 0 && row != u16::MAX {
                        let first = *known.entry((p.id, p.size)).or_insert(row);
                        if first != row && row != 0 {
                            same = first;
                            twice += p.size;
                        }
                    }
                    pictures.push((*p, number, same));
                }
                parts.push(Row {
                    hash: name_hash(part.as_bytes()),
                    name: names.add(part.as_bytes())?,
                    size: o.size,
                    data,
                    id: i as u16,
                    attr: 0,
                    flags,
                });
            }
            entries.push(row);
        }
        let part_count = u16::try_from(parts.len()).map_err(|_| "has over 65535 extra files")?;

        if !pictures.is_empty() {
            names.text.resize(names.text.len().next_multiple_of(4), 0);
        }
        let size = LIST_HEADER
            + self.folders.len() * LIST_FOLDER
            + (entries.len() + parts.len()) * LIST_ENTRY
            + names.text.len()
            + pictures.len() * LIST_PICTURE
            + LIST_PICTURES;
        let mut out = Vec::with_capacity(size);
        out.extend(LIST_MAGIC);
        for v in [
            LIST_VERSION,
            self.folders.len() as u16,
            entries.len() as u16,
            part_count,
        ] {
            out.extend(v.to_le_bytes());
        }
        for v in [names.text.len() as u32, sector, root_name, cpu, gpu - twice] {
            out.extend(v.to_le_bytes());
        }
        for f in &self.folders {
            out.extend(f.tag.to_le_bytes());
            for v in [f.first as u16, f.count as u16, f.wii_count, 0] {
                out.extend(v.to_le_bytes());
            }
        }
        for r in entries.iter().chain(&parts) {
            for v in [r.hash, r.name, r.size, r.data] {
                out.extend(v.to_le_bytes());
            }
            out.extend(r.id.to_le_bytes());
            out.extend([r.attr, r.flags]);
        }
        out.extend(names.text);
        if !pictures.is_empty() {
            out.extend((pictures.len() as u32).to_le_bytes());
            out.resize(out.len() + LIST_PICTURES - 4, 0);
        }
        for (p, part, same) in pictures {
            out.extend(p.id.to_le_bytes());
            out.extend(p.size.to_le_bytes());
            out.extend([0; 8]);
            out.extend(part.to_le_bytes());
            out.extend(same.to_le_bytes());
        }
        Ok(out)
    }
}

#[derive(Default)]
struct Row {
    hash: u32,
    name: u32,
    size: u32,
    data: u32,
    id: u16,
    attr: u8,
    flags: u8,
}

/// Names, each once, with a check that no two share a hash.
#[derive(Default)]
struct Names<'a> {
    text: Vec<u8>,
    offsets: HashMap<&'a [u8], u32>,
    hashes: HashMap<u32, &'a [u8]>,
}

impl<'a> Names<'a> {
    fn add(&mut self, name: &'a [u8]) -> Result<u32, String> {
        if let Some(at) = self.offsets.get(name) {
            return Ok(*at);
        }
        let other = *self.hashes.entry(name_hash(name)).or_insert(name);
        if !other.eq_ignore_ascii_case(name) {
            let (a, b) = (escape(other), escape(name));
            return Err(format!("{a} and {b} have the same name hash"));
        }
        let at = self.text.len() as u32;
        self.text.extend(name);
        self.text.push(0);
        self.offsets.insert(name, at);
        Ok(at)
    }
}

/// 32-bit FNV-1a over the name's own bytes, with A to Z in lowercase as the game does. Never over the escaped form.
pub fn name_hash(name: &[u8]) -> u32 {
    name.iter().fold(0x811c9dc5, |h, b| {
        (h ^ b.to_ascii_lowercase() as u32).wrapping_mul(0x01000193)
    })
}

/// A name as it appears in a pack path. Printable ASCII is kept, in lowercase; `%`, `/`, `\` and everything else
/// become `%` and two hex digits. The second byte of a Shift-JIS character always does, because it can look like a
/// capital letter and would come out the same as another character once in lowercase.
pub fn escape(name: &[u8]) -> String {
    let mut out = String::with_capacity(name.len());
    let mut second = false;
    for b in name {
        let plain = (0x20..0x7F).contains(b) && !matches!(b, b'%' | b'/' | b'\\');
        if plain && !second {
            out.push(b.to_ascii_lowercase() as char);
        } else {
            out.push_str(&format!("%{b:02x}"));
        }
        second = !second && matches!(b, 0x81..=0x9F | 0xE0..=0xFC);
    }
    // The only names left that mean something else in a path.
    match out.as_str() {
        "." => "%2e".into(),
        ".." => "%2e%2e".into(),
        _ => out,
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::super::yaz0::tests::{compress_yay0, compress_yaz0};
    use super::super::{bcsv, convert_with, yaz0, CopyAsIs};
    use super::*;
    use crate::pack::{FileMeta, MemoryParts, Pack, PackWriter, WriterOptions};

    // Archives, made here.

    pub(crate) enum Node {
        File(&'static [u8], Vec<u8>),
        Folder(&'static [u8], Vec<Node>),
    }
    use Node::{File, Folder as Dir};

    fn hash16(name: &[u8]) -> u16 {
        name.iter().fold(0u16, |h, b| {
            h.wrapping_mul(3)
                .wrapping_add(b.to_ascii_lowercase() as u16)
        })
    }

    #[derive(Default)]
    struct Builder {
        folders: Vec<[u8; 16]>,
        entries: Vec<[u8; 20]>,
        names: Vec<u8>,
        data: Vec<u8>,
    }

    impl Builder {
        fn name(&mut self, name: &[u8]) -> u32 {
            let at = self.names.len();
            self.names.extend(name);
            self.names.push(0);
            at as u32
        }

        fn folder(&mut self, name: &[u8], parent: u32, nodes: &[Node]) -> u32 {
            let number = self.folders.len() as u32;
            let first = self.entries.len();
            let count = nodes.len() + 2;
            let mut tag = [b' '; 4];
            for (t, b) in tag.iter_mut().zip(name) {
                *t = b.to_ascii_uppercase();
            }
            if number == 0 {
                tag = *b"ROOT";
            }
            let mut f = [0; 16];
            f[..4].copy_from_slice(&tag);
            f[4..8].copy_from_slice(&self.name(name).to_be_bytes());
            f[8..10].copy_from_slice(&hash16(name).to_be_bytes());
            f[10..12].copy_from_slice(&(count as u16).to_be_bytes());
            f[12..].copy_from_slice(&(first as u32).to_be_bytes());
            self.folders.push(f);
            self.entries.resize(first + count, [0; 20]);
            for (i, node) in nodes.iter().enumerate() {
                let at = first + i;
                self.entries[at] = match node {
                    File(name, data) => {
                        let offset = self.data.len() as u32;
                        self.data.extend(data);
                        self.data.resize(self.data.len().next_multiple_of(32), 0);
                        let size = data.len() as u32;
                        self.entry(name, at as u16, 0x11, offset, size)
                    }
                    Dir(name, nodes) => {
                        let f = self.folder(name, number, nodes);
                        self.entry(name, 0xFFFF, 2, f, 16)
                    }
                };
            }
            self.entries[first + count - 2] = self.entry(b".", 0xFFFF, 2, number, 16);
            self.entries[first + count - 1] = self.entry(b"..", 0xFFFF, 2, parent, 16);
            number
        }

        fn entry(&mut self, name: &[u8], id: u16, attr: u8, a: u32, b: u32) -> [u8; 20] {
            let mut e = [0; 20];
            e[..2].copy_from_slice(&id.to_be_bytes());
            e[2..4].copy_from_slice(&hash16(name).to_be_bytes());
            e[4..8].copy_from_slice(&((attr as u32) << 24 | self.name(name)).to_be_bytes());
            e[8..12].copy_from_slice(&a.to_be_bytes());
            e[12..16].copy_from_slice(&b.to_be_bytes());
            e
        }
    }

    pub(crate) fn rarc(nodes: &[Node]) -> Vec<u8> {
        let mut b = Builder::default();
        b.folder(b"root", u32::MAX, nodes);
        let (folders, entries) = (b.folders.concat(), b.entries.concat());
        let entries_at = 32 + folders.len();
        let names_at = entries_at + entries.len();
        let data_at = (names_at + b.names.len() + 32).next_multiple_of(32);
        let mut out = b"RARC".to_vec();
        for v in [
            data_at + 32 + b.data.len(),
            32,
            data_at,
            b.data.len(),
            0,
            0,
            0,
        ] {
            out.extend((v as u32).to_be_bytes());
        }
        for v in [
            b.folders.len(),
            32,
            b.entries.len(),
            entries_at,
            b.names.len(),
            names_at,
            b.entries.len() << 16 | 0x100,
            0,
        ] {
            out.extend((v as u32).to_be_bytes());
        }
        out.extend([folders, entries, b.names].concat());
        out.resize(32 + data_at, 0);
        out.extend(b.data);
        out
    }

    /// One line of a folder listing: name, folder or not, file ID, attributes.
    type Line = (Vec<u8>, bool, u16, u8);

    /// `JKRArchive` on the original bytes.
    struct Wii<'a>(&'a [u8]);

    struct WiiEntry<'a> {
        name: &'a [u8],
        id: u16,
        attr: u8,
        a: usize,
        size: usize,
    }

    impl<'a> Wii<'a> {
        fn u32(&self, at: usize) -> usize {
            be::u32(self.0, at).unwrap() as usize
        }
        fn text(&self, at: usize) -> &'a [u8] {
            let s = &self.0[32 + self.u32(32 + 0x14) + at..];
            &s[..s.iter().position(|b| *b == 0).unwrap()]
        }
        fn folder(&self, n: usize) -> (usize, usize, usize) {
            let at = 32 + self.u32(32 + 4) + n * 16;
            (self.u32(at + 12), self.u32(at + 8) & 0xFFFF, self.u32(at))
        }
        fn entry(&self, i: usize) -> WiiEntry<'a> {
            let at = 32 + self.u32(32 + 0xC) + i * 20;
            WiiEntry {
                name: self.text(self.u32(at + 4) & 0xFF_FFFF),
                id: (self.u32(at) >> 16) as u16,
                attr: (self.u32(at + 4) >> 24) as u8,
                a: self.u32(at + 8),
                size: self.u32(at + 12),
            }
        }
        fn data(&self, e: &WiiEntry) -> &'a [u8] {
            &self.0[32 + self.u32(12) + e.a..][..e.size]
        }
        fn all(&self) -> impl Iterator<Item = WiiEntry<'a>> + '_ {
            (0..self.u32(32 + 8)).map(|i| self.entry(i))
        }
        fn find_folder(&self, path: &[u8]) -> Option<usize> {
            let mut at = 0;
            for name in path.split(|b| *b == b'/').filter(|n| !n.is_empty()) {
                let (first, count, _) = self.folder(at);
                let e = (first..first + count)
                    .map(|i| self.entry(i))
                    .find(|e| e.name.eq_ignore_ascii_case(name))?;
                at = (e.attr & 2 != 0).then_some(e.a)?;
            }
            Some(at)
        }
        fn by_name_in(&self, folder: usize, name: &[u8]) -> Option<&'a [u8]> {
            let (first, count, _) = self.folder(folder);
            (first..first + count)
                .map(|i| self.entry(i))
                .find(|e| e.name.eq_ignore_ascii_case(name))
                .filter(|e| e.attr & 1 != 0)
                .map(|e| self.data(&e))
        }
        fn lines(&self, folder: usize) -> Vec<Line> {
            let (first, count, _) = self.folder(folder);
            let entries = (first..first + count).map(|i| self.entry(i));
            entries
                .map(|e| (e.name.to_vec(), e.attr & 2 != 0, e.id, e.attr & !0x84))
                .collect()
        }
    }

    /// What S06 does: loads an archive from the pack in one forward read and answers from the list alone.
    #[derive(Default)]
    struct Console {
        cpu: Vec<u8>,
        gpu: Vec<u8>,
        /// Sector the disk head is at.
        head: usize,
    }

    const GPU_BASE: u32 = 0x8000_0000;

    impl Console {
        fn u32(&self, at: usize) -> u32 {
            u32::from_le_bytes(self.cpu[at..at + 4].try_into().unwrap())
        }
        fn u16(&self, at: usize) -> usize {
            u16::from_le_bytes([self.cpu[at], self.cpu[at + 1]]) as usize
        }

        /// Reads `size` bytes at a sector to the next free place. Never goes back.
        fn read(&mut self, disk: &[u8], sector: usize, size: usize, gpu: bool) -> u32 {
            assert_eq!(sector, self.head, "not one sequential read");
            self.head += size.div_ceil(SECTOR as usize);
            let data = &disk[sector * SECTOR as usize..][..size];
            let (memory, align, base) = match gpu {
                true => (&mut self.gpu, ALIGN_GPU, GPU_BASE),
                false => (&mut self.cpu, ALIGN_CPU, 0),
            };
            let at = memory.len();
            memory.extend(data);
            memory.resize(at + size.max(1).next_multiple_of(align as usize), 0);
            base + at as u32
        }

        /// Loads a list and everything after it. Returns the list's address, which is what gets mounted.
        fn load(&mut self, disk: &[u8], size: usize) -> usize {
            let list = self.read(disk, self.head, size, false) as usize;
            assert_eq!(self.cpu[list..list + 4], LIST_MAGIC);
            assert_eq!(self.u16(list + 4), LIST_VERSION as usize);
            let (cpu, gpu, start) = (self.cpu.len(), self.gpu.len(), self.head);
            // Files in pack order: an entry's parts can come before or after it.
            let (entries, parts) = (self.u16(list + 8), self.u16(list + 10));
            let rows = self.rows(list);
            let mut order: Vec<usize> = (0..entries + parts)
                .map(|i| rows + i * LIST_ENTRY)
                .filter(|e| self.cpu[e + 19] & ENTRY_FOLDER == 0)
                .collect();
            order.sort_by_key(|e| self.u32(e + 12));
            for e in order {
                let (size, flags) = (self.u32(e + 8) as usize, self.cpu[e + 19]);
                assert_eq!(start + self.u32(e + 12) as usize, self.head);
                let at = if flags & ENTRY_ARCHIVE != 0 {
                    self.load(disk, size) as u32
                } else {
                    self.read(disk, self.head, size, flags & ENTRY_GPU != 0)
                };
                self.cpu[e + 12..e + 16].copy_from_slice(&at.to_le_bytes());
            }
            // The header said how much of each it would be.
            assert_eq!(self.head - start, self.u32(list + 0x10) as usize);
            assert_eq!(self.cpu.len() - cpu, self.u32(list + 0x18) as usize);
            assert_eq!(self.gpu.len() - gpu, self.u32(list + 0x1C) as usize);
            list
        }

        fn rows(&self, list: usize) -> usize {
            list + LIST_HEADER + self.u16(list + 6) * LIST_FOLDER
        }
        fn text(&self, list: usize, at: u32) -> Vec<u8> {
            let rows = self.u16(list + 8) + self.u16(list + 10);
            let s = &self.cpu[self.rows(list) + rows * LIST_ENTRY + at as usize..];
            s[..s.iter().position(|b| *b == 0).unwrap()].to_vec()
        }
        /// First entry, count, and count with the dots.
        fn folder(&self, list: usize, n: usize) -> (usize, usize, usize) {
            let at = list + LIST_HEADER + n * LIST_FOLDER;
            (self.u16(at + 4), self.u16(at + 6), self.u16(at + 8))
        }
        fn find(&self, list: usize, range: (usize, usize), name: &[u8]) -> Option<usize> {
            (range.0..range.0 + range.1)
                .map(|i| self.rows(list) + i * LIST_ENTRY)
                .find(|e| self.u32(*e) == name_hash(name))
        }
        fn find_folder(&self, list: usize, path: &[u8]) -> Option<usize> {
            let mut at = 0;
            for name in path.split(|b| *b == b'/').filter(|n| !n.is_empty()) {
                let f = self.folder(list, at);
                let e = self.find(list, (f.0, f.1), name)?;
                at = (self.cpu[e + 19] & ENTRY_FOLDER != 0).then_some(self.u32(e + 8) as usize)?;
            }
            Some(at)
        }
        fn address(&self, e: usize) -> Option<(u32, usize)> {
            let folder = self.cpu[e + 19] & ENTRY_FOLDER != 0;
            (!folder).then(|| (self.u32(e + 12), self.u32(e + 8) as usize))
        }
        fn data(&self, (at, size): (u32, usize)) -> &[u8] {
            match at.checked_sub(GPU_BASE) {
                Some(at) => &self.gpu[at as usize..][..size],
                None => &self.cpu[at as usize..][..size],
            }
        }
        fn lines(&self, list: usize, folder: usize) -> Vec<Line> {
            let (first, count, wii) = self.folder(list, folder);
            let mut out: Vec<Line> = (first..first + count)
                .map(|i| {
                    let e = self.rows(list) + i * LIST_ENTRY;
                    let name = self.text(list, self.u32(e + 4));
                    let is_folder = self.cpu[e + 19] & ENTRY_FOLDER != 0;
                    (name, is_folder, self.u16(e + 16) as u16, self.cpu[e + 18])
                })
                .collect();
            let dots = [&b"."[..], b".."];
            out.extend(
                dots[..wii - count]
                    .iter()
                    .map(|d| (d.to_vec(), true, 0xFFFF, 2)),
            );
            out
        }
    }

    /// Gives a texture for the GPU and a small description, like the model converter might.
    struct Split;
    impl Converter for Split {
        fn name(&self) -> &'static str {
            "split"
        }
        fn matches(&self, input: &Input) -> bool {
            input.has_extension(&["two"])
        }
        fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
            let (a, b) = input.data.split_at(input.data.len() / 2);
            for (path, flags, data) in [
                (format!("{}/pixels", input.path), FLAG_GPU, b),
                (input.path.to_string(), 0, a),
            ] {
                emit(Output {
                    path,
                    kind: Kind::MODEL,
                    flags,
                    data: data.to_vec(),
                })?;
            }
            Ok(())
        }
    }

    const RAW: CopyAsIs = CopyAsIs {
        name: "raw",
        extensions: &["bin"],
        kind: Kind::RAW,
        flags: 0,
    };
    const PIXELS: CopyAsIs = CopyAsIs {
        name: "pixels",
        extensions: &["tex"],
        kind: Kind::TEXTURE,
        flags: FLAG_GPU,
    };
    const LIST: &[&dyn Converter] = &[
        &Archive,
        &yaz0::Compressed,
        &bcsv::Table,
        &RAW,
        &PIXELS,
        &Split,
    ];

    fn run(path: &str, data: &[u8]) -> Result<Vec<Output>, ConvertError> {
        let mut out = Vec::new();
        convert_with(LIST, &Input::new(path, data), &mut |o| {
            out.push(o);
            Ok(())
        })?;
        Ok(out)
    }

    /// Through a real pack, then loaded the way the console does.
    fn mount(outputs: &[Output], path: &str) -> (Console, usize) {
        let mut writer =
            PackWriter::new(MemoryParts::default(), &WriterOptions::default()).unwrap();
        let mut add = |path: &str, kind, flags, mut data: &[u8]| {
            let meta = FileMeta {
                path,
                scene: 0,
                kind,
                flags,
            };
            writer.add(&meta, &mut data).unwrap();
        };
        add("before", Kind::RAW, 0, &[1; 3000]);
        for o in outputs {
            add(&o.path, o.kind, o.flags, &o.data);
        }
        let (_, parts) = writer.finish().unwrap();
        let pack = Pack::open(parts.clone()).unwrap();
        let entry = pack.find(path).unwrap();
        assert_eq!(entry.kind, Kind::ARCHIVE);
        let mut console = Console {
            head: entry.first_sector as usize,
            ..Console::default()
        };
        let disk = &parts.0[0][crate::pack::format::HEADER_SIZE..];
        let list = console.load(disk, entry.stored_size as usize);
        (console, list)
    }

    fn stage() -> Vec<u8> {
        let inner = rarc(&[
            File(b"deep.bin", vec![0xD; 100]),
            File(b"deep.tex", vec![0xE; 5000]),
        ]);
        rarc(&[
            File(b"a.bin", b"first".to_vec()),
            File(b"empty.bin", vec![]),
            File(b"empty2.bin", vec![]),
            Dir(
                b"jmp",
                vec![
                    Dir(
                        b"placement",
                        vec![
                            Dir(b"common", vec![File(b"objinfo", bcsv::tests::sample())]),
                            Dir(b"layera", vec![File(b"objinfo", bcsv::tests::sample())]),
                            Dir(b"layerb", vec![]),
                        ],
                    ),
                    File(b"after.bin", vec![9; 2048]),
                ],
            ),
            File(b"big.tex", vec![5; 7000]),
            Dir(b"arc", vec![File(b"inner.arc", compress_yaz0(&inner))]),
            File(b"m.two", (0..100).collect()),
            File(b"packed.bin", compress_yay0(&[3; 400])),
            File(b"last.bin", b"last".to_vec()),
        ])
    }

    /// Leaves out every `.gone`, as [`skip::Unused`](super::super::skip::Unused) does by its rules.
    struct Gone;
    impl Converter for Gone {
        fn name(&self) -> &'static str {
            "gone"
        }
        fn matches(&self, input: &Input) -> bool {
            input.has_extension(&["gone"])
        }
        fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
            emit(Output {
                path: input.path.into(),
                kind: LEFT_OUT,
                flags: 0,
                data: Vec::new(),
            })
        }
    }

    /// The list is the one of an archive that never had the files, but for the IDs, and each file is named once.
    #[test]
    fn files_can_be_left_out() {
        let archive = |with: bool| {
            let gone = |name: &'static [u8], mut rest: Vec<Node>, at: usize| {
                if with {
                    rest.insert(at, File(name, b"text".to_vec()));
                }
                rest
            };
            let inner = rarc(&gone(b"in.gone", vec![File(b"deep.bin", vec![1; 9])], 0));
            let folder = vec![
                File(b"a.bin", vec![2; 50]),
                File(b"m.two", (0..100).collect()),
            ];
            let nodes = vec![
                Dir(b"first", gone(b"x.gone", folder, 1)),
                Dir(b"only", gone(b"y.gone", vec![], 0)),
                File(b"inner.arc", inner),
                File(b"b.tex", vec![3; 5000]),
            ];
            rarc(&gone(b"z.gone", nodes, 2))
        };
        let run = |data: &[u8]| {
            let mut out = Vec::new();
            let list = [LIST, &[&Gone as &dyn Converter]].concat();
            let input = Input::new("a.arc", data);
            convert_with(&list, &input, &mut |o| {
                out.push(o);
                Ok(())
            })
            .unwrap();
            out
        };
        let (mut with, without) = (run(&archive(true)), run(&archive(false)));
        // In the order of the archive's table: the root folder comes first.
        let gone: Vec<_> = with
            .extract_if(.., |o| o.kind == LEFT_OUT)
            .map(|o| o.path)
            .collect();
        assert_eq!(
            gone,
            [
                "a.arc/z.gone",
                "a.arc/inner.arc/in.gone",
                "a.arc/first/x.gone",
                "a.arc/only/y.gone",
            ]
        );
        assert_eq!(with.len(), without.len());
        // IDs count the files on the disc, so they differ.
        let no_ids = |o: &Output| {
            let mut data = o.data.clone();
            if o.kind == Kind::ARCHIVE {
                let word = |at: usize| usize::from(u16::from_le_bytes([data[at], data[at + 1]]));
                let first = LIST_HEADER + word(6) * LIST_FOLDER;
                for i in 0..word(8) {
                    let id = first + i * LIST_ENTRY + 16;
                    data[id..id + 2].fill(0);
                }
            }
            (o.path.clone(), o.kind, o.flags, data)
        };
        for (a, b) in with.iter().zip(&without) {
            assert_eq!(no_ids(a), no_ids(b));
        }
    }

    /// A layout's textures are files next to it. Those that move another picture are told so.
    #[test]
    fn layouts_say_what_their_textures_are_for() {
        struct Tells;
        impl Converter for Tells {
            fn name(&self) -> &'static str {
                "tells"
            }
            fn matches(&self, input: &Input) -> bool {
                input.has_extension(&["tpl"])
            }
            fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
                emit(Output {
                    path: input.path.into(),
                    kind: Kind::RAW,
                    flags: 0,
                    data: vec![match input.moves {
                        None => 0,
                        Some(Rule::Offsets) => 1,
                        Some(_) => 2,
                    }],
                })
            }
        }
        let layout = super::super::lyt::tests::sample_with_offsets();
        let file = rarc(&[
            Dir(b"blyt", vec![File(b"a.brlyt", layout)]),
            Dir(
                b"timg",
                vec![File(b"a.tpl", vec![1]), File(b"Long_Name.tpl", vec![1])],
            ),
        ]);
        let mut told = Vec::new();
        let list = [
            &[&Tells as &dyn Converter, &super::super::lyt::Layout],
            LIST,
        ]
        .concat();
        convert_with(&list, &Input::new("a.arc", &file), &mut |o| {
            if o.path.ends_with(".tpl") {
                told.push((o.path, o.data[0]));
            }
            Ok(())
        })
        .unwrap();
        let want = |name: &str, moves| (format!("a.arc/timg/{name}.tpl"), moves);
        assert_eq!(told, [want("a", 0), want("long_name", 1)]);
    }

    #[test]
    fn the_list_answers_like_the_original() {
        let source = stage();
        let wii = Wii(&source);
        let outputs = run("stagedata/x.arc", &compress_yaz0(&source)).unwrap();
        let (console, list) = mount(&outputs, "stagedata/x.arc");

        // What each source file should have become, by converting it alone.
        let expect = |name: &[u8], data: &[u8]| -> Vec<u8> {
            let path = match name {
                b"objinfo" => "jmp/objinfo".into(),
                _ => String::from_utf8(name.to_vec()).unwrap(),
            };
            let out = run(&path, data).unwrap();
            out.into_iter().find(|o| o.path == path).unwrap().data
        };

        // Listings, counts and folder tags, for every folder and for paths that lead nowhere.
        for path in [
            "/",
            "/jmp",
            "/jmp/placement",
            "/JMP/Placement/Common",
            "/jmp/placement/layerb",
            "/arc",
            "/nothing",
            "/a.bin",
            "/jmp/nothing/common",
        ] {
            let old = wii.find_folder(path.as_bytes());
            let new = console.find_folder(list, path.as_bytes());
            assert_eq!(old, new, "{path}");
            let Some(n) = old else { continue };
            assert_eq!(wii.lines(n), console.lines(list, n), "{path}");
            assert_eq!(wii.folder(n).1, console.folder(list, n).2, "{path}");
            let tag = console.u32(list + LIST_HEADER + n * LIST_FOLDER);
            assert_eq!(wii.folder(n).2, tag as usize, "{path}");
            // By path: each name in this folder.
            for (name, ..) in wii.lines(n).iter().filter(|l| l.0[0] != b'.') {
                let f = console.folder(list, n);
                let new = console.find(list, (f.0, f.1), name).unwrap();
                match wii.by_name_in(n, name) {
                    None => assert!(console.address(new).is_none()),
                    Some(_) if name == b"inner.arc" => {}
                    Some(old) => {
                        let new = console.address(new).unwrap();
                        assert_eq!(console.data(new), expect(name, old), "{path}");
                    }
                }
            }
        }

        // By bare name anywhere (the first one wins) and by ID.
        let all = (0, console.u16(list + 8));
        let mut addresses = HashSet::new();
        let files: Vec<_> = wii.all().filter(|e| e.attr & 1 != 0).collect();
        let is_file =
            |i: &usize| console.cpu[console.rows(list) + i * LIST_ENTRY + 19] & ENTRY_FOLDER == 0;
        assert_eq!((0..all.1).filter(is_file).count(), files.len());
        for e in &files {
            let first = wii.all().find(|o| o.name == e.name).unwrap();
            let by_name = console.find(list, all, e.name).unwrap();
            assert_eq!(console.u16(by_name + 16), first.id as usize);
            let by_id = (0..all.1)
                .map(|i| console.rows(list) + i * LIST_ENTRY)
                .find(|r| console.u16(r + 16) == e.id as usize)
                .unwrap();
            assert_eq!(console.text(list, console.u32(by_id + 4)), e.name);
            let (address, size) = console.address(by_id).unwrap();
            // `getResSize` looks a file up by address, so no two may share one.
            assert!(addresses.insert(address));
            assert_eq!(address % ALIGN_CPU, 0);
            if e.name != b"inner.arc" {
                assert_eq!(console.data((address, size)), expect(e.name, wii.data(e)));
            }
        }
        assert!(console.find(list, all, b"nothing").is_none());
        assert_eq!(console.text(list, console.u32(list + 0x14)), b"root");

        // The archive inside: its address is a list ready to mount.
        let e = console.find(list, all, b"inner.arc").unwrap();
        assert_eq!(console.cpu[e + 19], ENTRY_ARCHIVE);
        let inner = console.address(e).unwrap().0 as usize;
        let e = console.find(inner, (0, 2), b"deep.tex").unwrap();
        let (at, size) = console.address(e).unwrap();
        assert_eq!((at % ALIGN_GPU, at >= GPU_BASE), (0, true));
        assert_eq!(console.data((at, size)), [0xE; 5000]);

        // The second file of `m.two`, found through its owner.
        let e = console.find(list, all, b"m.two").unwrap();
        let owner = (e - console.rows(list)) / LIST_ENTRY;
        assert_eq!(console.u16(list + 10), 1);
        let part = console.rows(list) + all.1 * LIST_ENTRY;
        assert_eq!(console.u16(part + 16), owner);
        assert_eq!(console.u32(part), name_hash(b"pixels"));
        let pixels: Vec<u8> = (50..100).collect();
        assert_eq!(console.data(console.address(part).unwrap()), pixels);
    }

    #[test]
    fn the_list_byte_by_byte() {
        let source = rarc(&[
            File(b"A.bin", vec![1; 33]),
            Dir(b"d", vec![File(b"t.tex", vec![2; 2049])]),
        ]);
        let out = run("X.arc", &source).unwrap();
        let paths: Vec<_> = out.iter().map(|o| o.path.as_str()).collect();
        assert_eq!(paths, ["X.arc", "x.arc/a.bin", "x.arc/d/t.tex"]);
        let mut want = b"GXAR".to_vec();
        for v in [2u16, 2, 3, 0] {
            want.extend(v.to_le_bytes());
        }
        // Names, sectors, root name, CPU bytes, GPU bytes.
        for v in [19u32, 3, 0, 64, 2176] {
            want.extend(v.to_le_bytes());
        }
        for (tag, v) in [(b"TOOR", [0u16, 2, 4, 0]), (b"   D", [2, 1, 3, 0])] {
            want.extend(tag);
            want.extend(v.map(u16::to_le_bytes).concat());
        }
        for (name, v, id, last) in [
            (&b"a.bin"[..], [5u32, 33, 0], 0u16, [0x11, 0]),
            (b"d", [11, 1, 0], 0xFFFF, [2, ENTRY_FOLDER]),
            (b"t.tex", [13, 2049, 1], 4, [0x11, ENTRY_GPU]),
        ] {
            want.extend(name_hash(name).to_le_bytes());
            want.extend(v.map(u32::to_le_bytes).concat());
            want.extend(id.to_le_bytes());
            want.extend(last);
        }
        want.extend(b"root\0A.bin\0d\0t.tex\0");
        assert_eq!(out[0].data, want);
        assert_eq!(want.len(), 32 + 2 * 12 + 3 * 20 + 19);
    }

    /// Grey, of one byte a texel.
    fn bti(width: u16, height: u16, texel: u8) -> Vec<u8> {
        let mut b = vec![0; 32];
        b[0] = 1;
        b[2..4].copy_from_slice(&width.to_be_bytes());
        b[4..6].copy_from_slice(&height.to_be_bytes());
        b[0x18] = 1;
        b[0x1F] = 32;
        b.resize(32 + usize::from(width) * usize::from(height), texel);
        b
    }

    #[test]
    fn pictures_have_numbers() {
        let list_of = |files: &[Node]| {
            let mut out = Vec::new();
            let source = rarc(files);
            convert(&Input::new("x.arc", &source), &mut |o| {
                out.push(o);
                Ok(())
            })
            .unwrap();
            out.remove(0).data
        };
        let list = list_of(&[
            File(b"a.bti", bti(64, 32, 7)),
            File(b"b.bti", bti(64, 32, 7)),
            File(b"c.bti", bti(32, 64, 7)),
            File(b"d.bti", bti(64, 32, 200)),
            File(b"e.bti", bti(8, 8, 7)),
        ]);
        let at = list.len() - 4 * LIST_PICTURE;
        assert_eq!(at % 4, 0);
        assert_eq!(
            list[at - LIST_PICTURES..at],
            [&[4, 0, 0, 0][..], &[0; 12]].concat()
        );
        assert_eq!(list[at - LIST_PICTURES - 1], 0);
        // Three of a KB, the small one
        assert_eq!(list[0x1C..0x20], (3 * 1024 + 128u32).to_le_bytes());
        let rows: Vec<_> = list[at..].chunks_exact(LIST_PICTURE).collect();
        let id = |i: usize| &rows[i][..8];
        // The same bytes in another shape are another picture, and the small one has no number at all
        assert_eq!(id(0), id(1));
        assert!(id(0) != id(2) && id(0) != id(3) && id(2) != id(3));
        for (i, row) in rows.iter().enumerate() {
            assert_eq!(row[8..12], 1024u32.to_le_bytes());
            let same = u8::from(i == 1); // as the first
            assert_eq!(row[12..], [&[0; 8][..], &[i as u8, 0, same, 0]].concat());
        }
        let small = list_of(&[File(b"e.bti", bti(8, 8, 7))]);
        assert_eq!(small.len(), 32 + 12 + 2 * 20 + 5 + 6 + 7);
    }

    #[test]
    fn pixels_that_are_not_only_pictures_are_not_shared() {
        let mut out = Vec::new();
        let mut source = bti(64, 32, 7);
        for (i, b) in source[32..].iter_mut().enumerate() {
            *b = (i * i / 7) as u8; // too much to be compressed
        }
        convert(&Input::new("a.bti", &source), &mut |o| {
            out.push(o.data);
            Ok(())
        })
        .unwrap();
        let (file, pixels) = (&out[0], &out[1]);
        assert_eq!(pictures(file, pixels).len(), 1);
        assert_eq!(pictures(file, &[&pixels[..], &[0; 128]].concat()), []);
        assert_eq!(pictures(file, &pixels[..512]), []);
        assert_eq!(pictures(&[], pixels), []);
        // The console may write to it
        let mut offsets = file.clone();
        let at = file.windows(4).position(|w| w == MAGIC).unwrap();
        offsets[at + 9] |= 1;
        assert_eq!(pictures(&offsets, pixels), []);
        // But only in one way: that is said in its number, and it isn't the picture with the same bytes
        offsets[at + 9] |= 4;
        let number = |file: &[u8]| pictures(file, pixels)[0].id;
        assert_eq!((number(&offsets) >> 63, number(file) >> 63), (1, 0));
        assert_ne!(number(&offsets) << 1, number(file) << 1);
        // Two records of one picture: it has a number if both say the same about it
        let twice = [&file[..], file].concat();
        assert_eq!(pictures(&twice, pixels), pictures(file, pixels));
    }

    #[test]
    fn unknown_types_name_the_whole_path() {
        let inner = rarc(&[Dir(b"d", vec![File(b"x.unk", vec![1])])]);
        let outer = rarc(&[Dir(b"arc", vec![File(b"in.arc", compress_yaz0(&inner))])]);
        let e = run("stagedata/s.arc", &compress_yaz0(&outer)).unwrap_err();
        let path = "stagedata/s.arc/arc/in.arc/d/x.unk".to_string();
        assert_eq!(e, ConvertError::UnknownType { path });
        // Nothing comes out of an archive that has one.
        let mut count = 0;
        let _ = convert_with(LIST, &Input::new("s.arc", &outer), &mut |_| {
            count += 1;
            Ok(())
        });
        assert_eq!(count, 0);
    }

    #[test]
    fn names_outside_ascii_are_escaped() {
        assert_eq!(escape(b"Plain-1.bin"), "plain-1.bin");
        assert_eq!(escape(b"50%/\\\x7F"), "50%25%2f%5c%7f");
        // Two characters whose second bytes differ only in what ASCII calls a capital.
        assert_eq!(escape(b"\x83\x41.bin"), "%83%41.bin");
        assert_eq!(escape(b"\x83\x61.bin"), "%83%61.bin");
        // Half-width letters are one byte.
        assert_eq!(escape(b"\xB1A"), "%b1a");
        assert_eq!(escape(b"."), "%2e");

        let source = rarc(&[File(b"\x83}\x83\x8A\x83I.bin", b"m".to_vec())]);
        let out = run("a.arc", &source).unwrap();
        assert_eq!(out[1].path, "a.arc/%83%7d%83%8a%83%49.bin");
        let (console, list) = mount(&out, "a.arc");
        // The game asks with the original bytes.
        assert!(console
            .find(list, (0, 1), b"\x83}\x83\x8A\x83I.bin")
            .is_some());
        assert_eq!(console.lines(list, 0)[0].0, b"\x83}\x83\x8A\x83I.bin");
    }

    #[test]
    fn mistakes_are_named() {
        let error = |data: &[u8]| run("a.arc", data).unwrap_err().to_string();
        let has = |e: String, what: &str| assert!(e.contains(what), "{e}");
        let twice = rarc(&[File(b"a.bin", vec![1]), File(b"A.BIN", vec![2])]);
        has(error(&twice), "a.arc/a.bin: in there twice");

        let good = rarc(&[
            Dir(b"d", vec![File(b"x.bin", vec![1])]),
            Dir(b"e", vec![]),
            File(b"y.bin", vec![2]),
        ]);
        let entry = |i: usize| 32 + 32 + 3 * 16 + i * 20;
        let change = |at: usize, value: u8| {
            let mut bad = good.clone();
            bad[at] = value;
            error(&bad)
        };
        has(
            change(entry(1) + 11, 1),
            "folder 1 is missing or in two places",
        );
        has(
            change(entry(0) + 11, 9),
            "folder 9 is missing or in two places",
        );
        has(change(entry(0) + 4, 0), "folder 1 is not in any folder");
        has(change(entry(2) + 1, 5), "two files with ID 5");
        has(change(entry(2) + 13, 0xFF), "y.bin: outside the archive");
        has(change(32 + 32 + 11, 4), "entry 4 is in no folder");
        has(change(32 + 32 + 16 + 15, 4), "folder 1 shares entries");
        has(change(32 + 3, 0), "0 folders");

        // Two folders that only hold each other.
        let mut circle = good.clone();
        circle[entry(0) + 4] = 0x11;
        circle[entry(0)..entry(0) + 2].fill(0x22);
        circle[entry(5) + 4..entry(5) + 8].copy_from_slice(&good[entry(0) + 4..entry(0) + 8]);
        circle[entry(5) + 11] = 1;
        has(error(&circle), "folders in a circle");
    }

    #[test]
    fn repeated_data_cannot_fill_memory() {
        // Many entries that all name the same big piece of data.
        let names: Vec<&'static [u8]> = (0..200)
            .map(|i| &*format!("{i}.bin").into_bytes().leak())
            .collect();
        let mut nodes: Vec<Node> = names.iter().map(|n| File(n, vec![])).collect();
        nodes[0] = File(b"0.bin", vec![0; 1 << 20]);
        let mut data = rarc(&nodes);
        for i in 0..200 {
            let e = 32 + 32 + 16 + i * 20;
            data[e + 8..e + 16].copy_from_slice(&[0, 0, 0, 0, 0, 0x10, 0, 0]);
        }
        let e = run("a.arc", &data).unwrap_err().to_string();
        assert!(e.contains("holds over 128 MiB"), "{e}");
    }

    #[test]
    fn a_converter_must_give_one_main_file() {
        struct Odd(&'static [&'static str]);
        impl Converter for Odd {
            fn name(&self) -> &'static str {
                "odd"
            }
            fn matches(&self, input: &Input) -> bool {
                input.has_extension(&["odd"])
            }
            fn convert(&self, _: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
                self.0.iter().try_for_each(|path| {
                    emit(Output {
                        path: path.to_string(),
                        kind: Kind::RAW,
                        flags: 0,
                        data: vec![],
                    })
                })
            }
        }
        let data = rarc(&[File(b"x.odd", vec![])]);
        for (paths, good) in [
            (&["a.arc/x.odd"][..], true),
            (&["a.arc/x.odd/p", "a.arc/x.odd"], true),
            (&[], false),
            (&["a.arc/x.odd/p"], false),
            (&["a.arc/x.odd", "a.arc/x.odd"], false),
            (&["a.arc/x.odd", "a.arc/x.odd2"], false),
        ] {
            let odd = Odd(paths);
            let input = Input::new("a.arc", &data);
            let r = convert_with(&[&Archive, &odd], &input, &mut |_| Ok(()));
            assert_eq!(r.is_ok(), good, "{paths:?}");
        }
    }

    #[test]
    fn same_input_same_output() {
        let source = stage();
        assert_eq!(run("a.arc", &source), run("a.arc", &source));
    }

    #[test]
    fn damage_never_panics() {
        let source = rarc(&[
            File(b"a.bin", vec![1; 40]),
            Dir(b"jmp", vec![File(b"t", bcsv::tests::sample())]),
            File(b"b.tex", vec![2; 40]),
            File(b"in.arc", rarc(&[File(b"c.bin", vec![3])])),
        ]);
        let mut accepted = 0;
        for at in 0..source.len() {
            let _ = run("a.arc", &source[..at]);
            for value in [0, 1, 2, 0x20, 0x7F, 0x80, 0xFF] {
                let mut bad = source.clone();
                bad[at] = value;
                // What is accepted must also load, with every check the loader makes.
                if let Ok(out) = run("a.arc", &bad) {
                    if out[0].kind == Kind::ARCHIVE {
                        accepted += 1;
                        let (console, list) = mount(&out, "a.arc");
                        for f in 0..console.u16(list + 6) {
                            console.lines(list, f);
                        }
                    }
                }
            }
        }
        assert!(accepted > 0);
    }
}
