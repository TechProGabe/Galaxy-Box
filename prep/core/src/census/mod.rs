//! The census: goes over a whole disc with the converters and counts what is there (card P09).
//!
//! **The rule: the report holds numbers only.** Counts, sizes and histograms, and the paths and names of files. No
//! text, pixels, table contents, hashes of content or other game data, so that the owner can commit it. Everything
//! that reaches [`Census::report`] is either a number, a word of this tool, a file path, or an error message that went
//! through [`scrub`]. [`Census::states`] is a second file: the TEV setups of the materials, in the form
//! `tests/tev/run.py --states` reads. It has no constants, colors or names. [`Census::bends`] has names of materials and textures and
//! [`Census::placed`] those of objects: look at them before they go anywhere.
//!
//! It does not stop at the first file that fails: every error is collected with its path, also inside archives. One
//! file is held at a time (an archive with everything in it), never the disc.

mod bank;
mod bend;
mod colors;
mod less;
mod parts;
mod placed;
mod report;
mod sound;
mod swapped;
mod tev;

use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::fmt::Write;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::sync::{Mutex, MutexGuard};

use crate::conv::tex::record::{Record, BOTH, MAGIC as TEXTURE_MAGIC, RECORD_SIZE};
use crate::conv::{
    convert_with, jpc, lyt, skip, snd, Companions, ConvertError, Converter, Emit, Input, Output,
    CONVERTERS, LEFT_OUT,
};
use crate::disc::{Disc, DiscError};
use crate::pack::format::{canonical_path, path_hash, Kind, FLAG_GPU};
use crate::pack::{SceneList, SceneListError};

pub use report::SCENE_BUDGET;

/// A placeholder for a file that failed, so that the archive around it still converts. No real output has this kind.
const FAILED: Kind = Kind(u16::MAX);
/// Archives listed as the largest.
const LARGEST: usize = 25;

#[derive(Clone, Copy, Debug, Default)]
struct Sum {
    files: u64,
    bytes: u64,
    largest: u64,
}

impl Sum {
    fn add(&mut self, bytes: u64) {
        self.files += 1;
        self.bytes += bytes;
        self.largest = self.largest.max(bytes);
    }
}

/// Converted bytes by where they end up.
#[derive(Clone, Copy, Debug, Default)]
struct Split {
    files: u64,
    cpu: u64,
    gpu: u64,
    streamed: u64,
}

impl Split {
    /// `align` rounds up as the console's loader does.
    fn add(&mut self, o: &Output, align: bool) {
        let size = o.data.len() as u64;
        self.files += 1;
        if matches!(o.kind, Kind::MOVIE | Kind::STREAM) {
            self.streamed += size;
        } else if o.flags & FLAG_GPU != 0 {
            self.gpu += if align {
                size.max(1).next_multiple_of(128)
            } else {
                size
            };
        } else {
            self.cpu += if align {
                size.max(1).next_multiple_of(32)
            } else {
                size
            };
        }
    }
}

#[derive(Default)]
struct Models {
    count: u64,
    vertices: BTreeMap<u32, u64>,
    batches: BTreeMap<u32, u64>,
    matrices: BTreeMap<u32, u64>,
    batch_matrices: BTreeMap<u32, u64>,
    largest_shape: u32,
    /// Attributes and stride to shapes and vertices.
    attributes: BTreeMap<(u32, u8), (u64, u64)>,
    unreadable: u64,
}

/// What the converters saw: everything that goes in, and everything that goes wrong.
#[derive(Default)]
struct Log {
    types: BTreeMap<String, Sum>,
    folders: BTreeMap<String, Sum>,
    /// File type, converter and message to the paths.
    errors: BTreeMap<(String, String, String), Vec<String>>,
    /// Files left out of their archives: the rule and why, to the paths and their bytes.
    unused: BTreeMap<(&'static str, &'static str), (Vec<String>, u64)>,
    /// Materials that bend the screen's copy, files among them that could not be read, and archives that animate such matrices.
    bends: Vec<bend::Bend>,
    unread_bends: u64,
    bend_animations: BTreeSet<String>,
    /// Textures that indirect stages read: the kind of file, and how the disc stores them.
    movers: BTreeMap<(&'static str, bend::Mover), u64>,
    /// Materials of layouts with a map that is drawn and bends in the same draw.
    layouts_drawn_and_bent_by: u64,
    swapped: swapped::Swapped,
    placed: placed::Placed,
    /// The disc's file that is being converted, and its size once unpacked.
    whole: (String, u64),
}

impl Log {
    fn error(&mut self, path: &str, converter: &str, message: &str) {
        let key = (file_type(path), converter.into(), scrub(message));
        self.errors.entry(key).or_default().push(path.into());
    }

    /// Looks into a file for the lists that aren't counts.
    fn look(&mut self, input: &Input, converter: &str) {
        if matches!(converter, "model" | "animation") {
            self.swapped.add(input.path, input.data);
        }
        let movers = match converter {
            "model" => bend::model_movers(input.data).map(|m| ("model", m)),
            "jpc" => bend::particle_movers(input.data).map(|m| ("effects", m)),
            "brlyt" => {
                let [names, _] = lyt::texture_uses(input.data);
                self.layouts_drawn_and_bent_by +=
                    bend::layout_drawn_and_bent_by(input.data).unwrap_or(0);
                Some(("layout", vec![("?", 0, 0); names.len()]))
            }
            _ => None,
        };
        if let Some((kind, found)) = movers {
            for m in found {
                *self.movers.entry((kind, m)).or_default() += 1;
            }
        }
        let found = match converter {
            "model" => bend::model(input.path, input.data),
            "jpc" => bend::particles(input.path, input.data),
            "brlyt" => bend::layout(input.path, input.data),
            "bcsv" => return self.placed.add(input.path, input.data),
            "brlan" if input.data.windows(4).any(|w| w == b"RLIM") => {
                self.bend_animations.insert(folder(input.path).into());
                return;
            }
            _ => return,
        };
        match found {
            Some(found) => self.bends.extend(found),
            None => self.unread_bends += 1,
        }
    }

    fn unused(&mut self, path: &str, bytes: u64) {
        let Some(rule) = skip::find_unused(path) else {
            self.error(
                path,
                "unused",
                "left out without a rule, a bug in this tool",
            );
            return;
        };
        let line = self.unused.entry((rule.path, rule.reason)).or_default();
        line.0.push(path.into());
        line.1 += bytes;
    }

    fn source(&mut self, path: &str, bytes: u64) {
        self.types.entry(file_type(path)).or_default().add(bytes);
        self.folders.entry(top_folder(path)).or_default().add(bytes);
        if self.whole.0 == path {
            self.whole.1 = bytes;
        }
    }
}

fn lock(log: &Mutex<Log>) -> MutexGuard<'_, Log> {
    log.lock().unwrap_or_else(|e| e.into_inner())
}

fn file_type(path: &str) -> String {
    let name = path.rsplit('/').next().unwrap_or_default();
    match name.rsplit_once('.') {
        Some((_, e)) if !e.is_empty() => format!(".{}", e.to_ascii_lowercase()),
        _ => "(none)".into(),
    }
}

fn folder(path: &str) -> &str {
    path.rsplit_once('/').map_or("", |(folder, _)| folder)
}

fn top_folder(path: &str) -> String {
    match path.split_once('/') {
        Some((folder, _)) => format!("{}/", folder.to_ascii_lowercase()),
        None => "(root)".into(),
    }
}

/// An error message with everything that could quote the file taken out: what is in brackets or quotes, and numbers,
/// which may be values read from it. The same mistake in many files then also has one message.
fn scrub(message: &str) -> String {
    let mut text = message.to_string();
    // From the first opening mark to the last closing one, as names may hold the marks themselves.
    for (open, close) in [('(', ')'), ('[', ']'), ('{', '}'), ('"', '"'), ('\'', '\'')] {
        if let Some(from) = text.find(open) {
            match text.rfind(close) {
                Some(to) if to > from => text.replace_range(from..=to, "…"),
                _ => text.truncate(from),
            }
        }
    }
    let mut out = String::with_capacity(text.len());
    let mut rest = text.as_str();
    let mut inside_word = false;
    while let Some(c) = rest.chars().next() {
        if c.is_ascii_digit() && !inside_word {
            let end = rest.find(|c: char| !c.is_ascii_alphanumeric());
            rest = &rest[end.unwrap_or(rest.len())..];
            out.push('#');
            continue;
        }
        inside_word = c.is_ascii_alphanumeric();
        out.push(if c.is_control() { ' ' } else { c });
        rest = &rest[c.len_utf8()..];
    }
    if let Some((at, _)) = out.char_indices().nth(200) {
        out.truncate(at);
    }
    out
}

/// Stands in front of every converter, for files at any depth: the list it is in is the one nested files get.
struct Watch<'a> {
    list: &'a [&'a dyn Converter],
    log: &'a Mutex<Log>,
}

impl Converter for Watch<'_> {
    fn name(&self) -> &'static str {
        "census"
    }

    fn matches(&self, _: &Input) -> bool {
        true
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        // The same choice as `convert_with` makes.
        let claims: Vec<_> = self.list.iter().filter(|c| c.matches(input)).collect();
        let signed = claims.iter().any(|c| c.by_signature());
        let claims: Vec<_> = claims
            .into_iter()
            .filter(|c| c.by_signature() == signed)
            .collect();
        // A compressed file is counted once, as what is inside it.
        if !matches!(claims.as_slice(), [c] if c.name() == "yaz0") {
            lock(self.log).source(input.path, input.data.len() as u64);
        }
        // Held back until the file is through, so that a failed one leaves nothing half done.
        let mut outputs = Vec::new();
        let (converter, failed) = match claims.as_slice() {
            [] => (
                "",
                Some("unknown file type, no converter for it".to_string()),
            ),
            [only] => {
                let result = catch_unwind(AssertUnwindSafe(|| {
                    only.convert(input, &mut |o| {
                        outputs.push(o);
                        Ok(())
                    })
                }));
                let failed = match result {
                    Ok(Ok(())) => None,
                    Ok(Err(ConvertError::Bad { reason, .. })) => Some(reason),
                    Ok(Err(ConvertError::TooDeep { .. })) => Some("too many archives deep".into()),
                    Ok(Err(ConvertError::Output(reason))) => Some(reason),
                    Ok(Err(_)) => Some("conversion failed".into()),
                    Err(_) => Some("the converter crashed, a bug in this tool".into()),
                };
                (only.name(), failed)
            }
            [first, second, ..] => (
                first.name(),
                Some(format!("claimed by two converters, and {}", second.name())),
            ),
        };
        if matches!(outputs.as_slice(), [o] if o.kind == LEFT_OUT && o.path == input.path)
            && converter != "yaz0"
        {
            lock(self.log).unused(input.path, input.data.len() as u64);
        }
        if failed.is_none() {
            lock(self.log).look(input, converter);
        }
        if let Some(message) = failed {
            lock(self.log).error(input.path, converter, &message);
            outputs = vec![Output {
                path: input.path.into(),
                kind: FAILED,
                flags: 0,
                data: Vec::new(),
            }];
        }
        outputs.into_iter().try_for_each(emit)
    }
}

/// What the report says about the disc itself.
#[derive(Clone, Copy, Debug)]
pub struct Checked {
    /// Passed `validate()` as the disc the port is made for. `false` only for test discs.
    pub right_disc: bool,
    /// Every byte matched the disc's own hashes.
    pub proven: bool,
}

#[derive(Debug)]
pub enum CensusError {
    Scenes(SceneListError),
    Disc(DiscError),
}

impl std::fmt::Display for CensusError {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        match self {
            Self::Scenes(e) => e.fmt(f),
            Self::Disc(e) => e.fmt(f),
        }
    }
}

impl std::error::Error for CensusError {}

#[derive(Default)]
pub struct Census {
    log: Log,
    disc: Sum,
    skipped: Vec<(String, u64, &'static str)>,
    kinds: BTreeMap<&'static str, Split>,
    scenes: BTreeMap<u32, Split>,
    /// GX format, stored format and size class to textures and pixel bytes.
    textures: BTreeMap<(&'static str, &'static str, u32), Sum>,
    /// Those that move another one and are drawn too, by the kind of file on the disc, GX format and stored format; and the bytes of
    /// them by scene. The console keeps a second form of each while its scene lasts.
    /// Textures stored as a picture and as offsets, by file type, GX format and the two formats: both sizes.
    both: BTreeMap<(String, [&'static str; 3]), [Sum; 2]>,
    both_in_scenes: BTreeMap<u32, u64>,
    bad_records: u64,
    texture_list: String,
    colors: colors::Shapes,
    parts: parts::Parts,
    models: Models,
    materials: tev::Materials,
    sounds: sound::Sounds,
    /// The largest archives: bytes in memory, path, CPU and GPU bytes.
    archives: BTreeSet<(u64, String, u64, u64)>,
    archive_count: u64,
    /// Of each particle effect: its bytes in the file before packing, and the most that it takes while it is in use.
    effects: Vec<(usize, usize)>,
    /// Every file of the disc that is loaded whole: its size on the Wii once unpacked, then CPU and GPU bytes here.
    loaded: BTreeMap<String, [u64; 3]>,
    /// Path hash of every output, for what the pack writer would refuse.
    hashes: HashMap<u64, String>,
}

impl Census {
    /// Reads and converts every file of the disc. `scenes` says which scene each disc file belongs to, as for the
    /// pack writer. `progress` gets the bytes done and in total.
    pub fn take(
        disc: &mut Disc,
        scenes: &SceneList,
        progress: &mut dyn FnMut(u64, u64),
    ) -> Result<Census, CensusError> {
        Self::take_with(CONVERTERS, disc, scenes, progress)
    }

    fn take_with(
        converters: &[&dyn Converter],
        disc: &mut Disc,
        scenes: &SceneList,
        progress: &mut dyn FnMut(u64, u64),
    ) -> Result<Census, CensusError> {
        let mut census = Census::default();
        // Disc paths as the pack spells them, to their places.
        let paths: Vec<String> = disc
            .files()
            .iter()
            .map(|f| canonical_path(&f.path).unwrap_or_else(|| f.path.to_ascii_lowercase()))
            .collect();
        let mut scene_of = vec![0; paths.len()];
        for (scene, i) in scenes.plan(&paths).map_err(CensusError::Scenes)? {
            scene_of[i] = scene;
        }
        let total: u64 = disc.files().iter().map(|f| u64::from(f.size)).sum();
        let log = Mutex::new(Log::default());
        let mut companions = Companions::with_list(converters);
        let mut done = 0;
        for i in disc.disc_order() {
            let entry = disc.files()[i].clone();
            let size = u64::from(entry.size);
            census.disc.add(size);
            done += size;
            if let Some(s) = skip::find(&entry.path) {
                census.skipped.push((entry.path, size, s.reason));
            } else {
                let mut data = vec![0; entry.size as usize];
                match disc.read_file(i, 0, &mut data) {
                    Ok(()) => {
                        let companion = companions.of(&entry.path, &mut |path| {
                            let Some(i) = paths.iter().position(|p| p == path) else {
                                return Ok(None);
                            };
                            let mut data = vec![0; disc.files()[i].size as usize];
                            let read = disc.read_file(i, 0, &mut data);
                            read.map(|_| Some(data)).map_err(|e| e.to_string())
                        });
                        match companion {
                            Ok(c) => {
                                let input = Input::new(&entry.path, &data).with(c.as_deref());
                                census.file(converters, &log, &input, scene_of[i]);
                            }
                            Err(ConvertError::Bad {
                                converter, reason, ..
                            }) => {
                                lock(&log).source(&entry.path, size);
                                lock(&log).error(&entry.path, converter, &reason);
                            }
                            Err(e) => lock(&log).error(&entry.path, "census", &e.to_string()),
                        }
                    }
                    Err(e) => lock(&log).error(&entry.path, "disc", &e.to_string()),
                }
            }
            progress(done, total);
        }
        // The pack also gets data out of the program.
        match disc.main_dol() {
            Ok(dol) => census.file(converters, &log, &Input::new("main.dol", &dol), 0),
            Err(e) => return Err(CensusError::Disc(e)),
        }
        census.log = log.into_inner().unwrap_or_else(|e| e.into_inner());
        census.skipped.sort();
        let log = &mut census.log;
        for b in &mut log.bends {
            b.look_for(&log.bend_animations);
        }
        for paths in census.log.errors.values_mut() {
            paths.sort();
        }
        for (paths, _) in census.log.unused.values_mut() {
            paths.sort();
        }
        Ok(census)
    }

    fn file(&mut self, converters: &[&dyn Converter], log: &Mutex<Log>, input: &Input, scene: u32) {
        let watch = Watch {
            list: converters,
            log,
        };
        let list: [&dyn Converter; 1] = [&watch];
        lock(log).whole = (input.path.into(), 0);
        self.parts.begin(input.path);
        let mut memory = Split::default();
        let result = convert_with(&list, input, &mut |o| {
            if o.kind != FAILED && o.kind != LEFT_OUT {
                memory.add(&o, true);
                self.parts.add(input.path, &o);
            }
            self.output(log, o, scene);
            Ok(())
        });
        if memory.cpu + memory.gpu > 0 {
            let line = [lock(log).whole.1, memory.cpu, memory.gpu];
            self.loaded.insert(input.path.into(), line);
        }
        if input.path.to_ascii_lowercase().ends_with("/smr.szs") {
            self.sounds.corrected += snd::corrected_banks(input.data).unwrap_or(0);
        }
        // The watch turns every failure into a record of its own.
        if let Err(e) = result {
            lock(log).error(input.path, "census", &e.to_string());
        }
    }

    fn output(&mut self, log: &Mutex<Log>, o: Output, scene: u32) {
        if o.kind == FAILED || o.kind == LEFT_OUT {
            return;
        }
        self.check_path(log, &o.path);
        let kind = o.kind.name().unwrap_or("other");
        self.kinds.entry(kind).or_default().add(&o, false);
        self.scenes.entry(scene).or_default().add(&o, true);
        match o.kind {
            Kind::ARCHIVE => self.archive(&o),
            Kind::SOUND_BANK => self.sounds.add(&o.path, &o.data),
            Kind::MODEL if o.flags & FLAG_GPU == 0 => {
                self.model(&o.path, &o.data);
                self.materials.add(&o.data);
                self.textures(&o.path, &o.data, scene);
            }
            Kind::MODEL => self.colors.vertices(&o.path, &o.data),
            Kind::PARTICLES => {
                let (found, _) = jpc::unpacked(&o.data).unwrap_or_default();
                let sizes = found.iter().map(|e| (e.len(), jpc::bytes_in_use(e)));
                self.effects.extend(sizes);
                self.textures(&o.path, &o.data, scene);
            }
            Kind::TEXTURE | Kind::FONT if o.flags & FLAG_GPU == 0 => {
                self.textures(&o.path, &o.data, scene);
            }
            _ => {}
        }
    }

    /// What the pack writer would refuse.
    fn check_path(&mut self, log: &Mutex<Log>, path: &str) {
        let Some(path) = canonical_path(path) else {
            lock(log).error(path, "pack", "this path can't be stored in a pack");
            return;
        };
        match self.hashes.insert(path_hash(&path), path.clone()) {
            Some(other) if other == path => lock(log).error(&path, "pack", "added twice"),
            Some(_) => lock(log).error(&path, "pack", "same path hash as another file"),
            None => {}
        }
    }

    /// The sizes in the list's header cover everything that follows it, archives inside included.
    fn archive(&mut self, o: &Output) {
        let (Some(cpu), Some(gpu)) = (le32(&o.data, 0x18), le32(&o.data, 0x1C)) else {
            return;
        };
        let cpu = u64::from(cpu) + o.data.len() as u64;
        let gpu = u64::from(gpu);
        self.archive_count += 1;
        self.archives.insert((cpu + gpu, o.path.clone(), cpu, gpu));
        if self.archives.len() > LARGEST {
            self.archives.pop_first();
        }
    }

    /// Finds the texture records in a converted file. They start on 4 bytes and check themselves.
    fn textures(&mut self, path: &str, data: &[u8], scene: u32) {
        let mut at = 0;
        let mut number = 0;
        while at + RECORD_SIZE <= data.len() {
            if data[at..at + 4] != TEXTURE_MAGIC {
                at += 4;
                continue;
            }
            match Record::parse(&data[at..]) {
                Ok(r) => {
                    let side = u32::from(r.width.max(r.height)).next_power_of_two().max(8);
                    let key = (r.gx_format.name(), r.format.name(), side);
                    let sum = self.textures.entry(key).or_default();
                    sum.add(u64::from(r.pixel_size));
                    let second = data.get(at + RECORD_SIZE..).map(Record::parse);
                    if let (true, Some(Ok(second))) = (r.flags & BOTH != 0, second) {
                        let names = [key.0, key.1, second.format.name()];
                        let sums = self.both.entry((file_type(path), names)).or_default();
                        sums[0].add(r.pixel_size.into());
                        sums[1].add(second.pixel_size.into());
                        *self.both_in_scenes.entry(scene).or_default() +=
                            u64::from(second.pixel_size);
                    }
                    let (w, h) = (r.src_width.into(), r.src_height.into());
                    let levels = u32::from(r.levels) + u32::from(r.dropped);
                    let _ = writeln!(
                        self.texture_list,
                        "{} {} {} {} {w}x{h} {}x{} {levels} {:x} {:x} {number} {path}",
                        r.gx_format.chain_size(w, h, levels),
                        r.pixel_size,
                        key.0,
                        key.1,
                        r.width,
                        r.height,
                        r.flags,
                        r.pixel_offset,
                    );
                    number += 1;
                    at += RECORD_SIZE;
                }
                Err(_) => {
                    self.bad_records += 1;
                    at += 4;
                }
            }
        }
    }

    /// Reads the mesh a converted model holds in its `MSH1` block (`include/gxb/mesh.h`).
    fn model(&mut self, path: &str, data: &[u8]) {
        let Some(mesh) = block(data, b"MSH1").and_then(|b| b.get(32..)) else {
            return;
        };
        self.colors.model(path, mesh);
        if self.mesh(mesh).is_none() {
            self.models.unreadable += 1;
        }
    }

    fn mesh(&mut self, mesh: &[u8]) -> Option<()> {
        let shapes = usize::from(le16(mesh, 44)?);
        let batches = usize::from(le16(mesh, 48)?);
        let (shapes_at, layouts_at) = (le32(mesh, 24)? as usize, le32(mesh, 28)? as usize);
        let batches_at = le32(mesh, 32)? as usize;
        let m = &mut self.models;
        let mut largest = 0;
        for i in 0..shapes {
            let shape = shapes_at + i * 40;
            let vertices = le16(mesh, shape + 8)?;
            let layout = usize::from(le16(mesh, shape + 10)?);
            let attributes = le32(mesh, shape + 16)?;
            let stride = *mesh.get(layouts_at + layout * 48)?;
            largest = largest.max(u32::from(vertices));
            let line = m.attributes.entry((attributes, stride)).or_default();
            line.0 += 1;
            line.1 += u64::from(vertices);
        }
        for i in 0..batches {
            let palette = le16(mesh, batches_at + i * 20 + 16)?;
            *m.batch_matrices.entry(palette.into()).or_default() += 1;
        }
        m.count += 1;
        *m.vertices.entry(le32(mesh, 56)?).or_default() += 1;
        *m.batches.entry(batches as u32).or_default() += 1;
        *m.matrices.entry(le16(mesh, 50)?.into()).or_default() += 1;
        m.largest_shape = m.largest_shape.max(largest);
        Some(())
    }

    /// Files that failed, each counted once for every message it got.
    pub fn errors(&self) -> usize {
        self.log.errors.values().map(Vec::len).sum()
    }

    pub fn skipped(&self) -> usize {
        self.skipped.len()
    }

    /// Files left out of their archives.
    pub fn unused(&self) -> usize {
        self.log.unused.values().map(|(paths, _)| paths.len()).sum()
    }

    /// The report, as Markdown.
    pub fn report(&self, checked: Checked) -> String {
        report::write(self, checked)
    }

    /// Every file of the disc that is loaded whole, a line each: what it takes on the Wii once unpacked, then here for the
    /// CPU and for the GPU, all in bytes, and its path. Archives with everything in them.
    pub fn loaded(&self) -> String {
        let mut out = String::from("# From gxprep census. Bytes on the Wii, CPU, GPU, path\n");
        for (path, [wii, cpu, gpu]) in &self.loaded {
            out += &format!("{wii} {cpu} {gpu} {path}\n");
        }
        out
    }

    /// The materials that bend the screen's copy, and by how much. Unlike everything else this has names out of the files.
    pub fn bends(&self) -> String {
        let bends = bend::write(&self.log.bends, self.log.unread_bends);
        bends + "\n" + &swapped::write(&self.log.swapped.find())
    }

    /// Every texture record, a line each.
    pub fn textures_list(&self) -> String {
        String::from(
            "# From gxprep census. Bytes on the Wii for the same levels, bytes here, GX format, stored as, size on the disc, size as\n\
             # stored, levels, flags and pixel offset (hex; the same offset in one file is one picture), number in the file, path\n",
        ) + &self.texture_list
    }

    /// What one color for a whole shape would save, by file.
    pub fn colors_list(&self) -> String {
        self.colors.list()
    }

    /// What is inside each file of the disc, packed sizes, and what is there more than once.
    pub fn parts(&self) -> String {
        self.parts.list()
    }

    /// The objects that each stage places. It has names of objects.
    pub fn placed(&self) -> String {
        self.log.placed.write()
    }

    /// The TEV states of all materials: hex of `gxb::tev::State`, times seen, a fixed word.
    pub fn states(&self) -> String {
        self.materials.states()
    }
}

/// A block of a converted J3D file. Tags are numbers there, so their letters are reversed.
fn block<'a>(data: &'a [u8], tag: &[u8; 4]) -> Option<&'a [u8]> {
    let mut reversed = *tag;
    reversed.reverse();
    let count = le32(data, 0x0C)?;
    let mut at = 0x20;
    for _ in 0..count {
        let size = le32(data, at + 4)? as usize;
        let block = data.get(at..at.checked_add(size)?)?;
        if block.get(..4)? == reversed {
            return Some(block);
        }
        if size < 8 {
            return None;
        }
        at += size;
    }
    None
}

fn le16(data: &[u8], at: usize) -> Option<u16> {
    let bytes = data.get(at..at.checked_add(2)?)?.try_into().ok()?;
    Some(u16::from_le_bytes(bytes))
}

fn le32(data: &[u8], at: usize) -> Option<u32> {
    let bytes = data.get(at..at.checked_add(4)?)?.try_into().ok()?;
    Some(u32::from_le_bytes(bytes))
}

#[cfg(test)]
mod tests;
