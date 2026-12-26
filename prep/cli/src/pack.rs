//! `gxprep pack`.

use std::collections::HashMap;
use std::fs::{self, File};
use std::io::Write;
use std::path::{Path, PathBuf};

use gxprep_core::conv::{self, skip, Companions, ConvertError, Input, LEFT_OUT};
use gxprep_core::pack::format::{canonical_path, Kind};
use gxprep_core::pack::{FileMeta, PackWriter, SceneList, Summary, WriterOptions};
use gxprep_core::plan::{self, Planned};

use crate::dump::{self, Percent};
use crate::files::{check_free, FileSink};
use crate::Error;

#[derive(Default)]
pub struct Options {
    /// A dump, or a plain folder with the files that a disc has and `main.dol`.
    pub input: PathBuf,
    pub output: PathBuf,
    pub raw: bool,
    pub replace: bool,
    pub scenes: Option<PathBuf>,
    /// The dump's own if not given.
    pub disc_id: Option<String>,
    pub part_data_bytes: Option<u64>,
    pub key: Option<PathBuf>,
    pub unchecked: bool,
}

struct Source {
    file: PathBuf,
    /// Path inside the folder, spelled as in the pack.
    path: String,
}

/// What was written, and what was left out on purpose.
pub struct Packed {
    pub summary: Summary,
    /// Path and why, in pack order, files inside archives included. Always empty with `--raw`, which stores a folder as it is.
    pub skipped: Vec<(String, &'static str)>,
}

pub fn run(options: &Options, out: &mut dyn Write) -> Result<Packed, Error> {
    // Before the long part.
    if !options.replace {
        check_free(&options.output)?;
    }
    let scenes = match &options.scenes {
        Some(p) => {
            let text = fs::read_to_string(p).map_err(|e| format!("{}: {e}", p.display()))?;
            SceneList::parse(&text)?
        }
        None => SceneList::default(),
    };
    let is_folder = options.input.is_dir();
    if options.raw && !is_folder {
        return Err("--raw is for folders only".into());
    }
    if !is_folder || (!options.raw && dump::is_extracted_disc(&options.input)?) {
        return dump(options, &scenes, out);
    }
    if options.key.is_some() || options.unchecked {
        return Err(format!(
            "{} is a plain folder, not a dump: --key and --unchecked have no use there",
            options.input.display()
        )
        .into());
    }
    folder(options, &scenes)
}

/// The pack that is being written.
struct Packer {
    writer: PackWriter<FileSink>,
    skipped: Vec<(String, &'static str)>,
}

impl Packer {
    fn new(options: &Options, disc_id: Option<&str>) -> Result<Self, Error> {
        let mut to = WriterOptions::default();
        if let Some(id) = options.disc_id.as_deref().or(disc_id) {
            to.disc_id = id.into();
        }
        if let Some(bytes) = options.part_data_bytes {
            to.part_data_bytes = bytes;
        }
        let sink = FileSink::new(&options.output, options.replace)?;
        Ok(Packer {
            writer: PackWriter::new(sink, &to)?,
            skipped: Vec::new(),
        })
    }

    fn convert(&mut self, input: &Input, scene: u32) -> Result<(), ConvertError> {
        conv::convert(input, &mut |o| {
            if o.kind == LEFT_OUT {
                let why = skip::find_unused(&o.path).map_or("", |s| s.reason);
                self.skipped.push((o.path, why));
                return Ok(());
            }
            let meta = FileMeta {
                path: &o.path,
                scene,
                kind: o.kind,
                flags: o.flags,
            };
            self.writer
                .add(&meta, &mut o.data.as_slice())
                .map_err(|e| ConvertError::Output(e.to_string()))
        })
    }

    fn finish(self) -> Result<Packed, Error> {
        let (summary, sink) = self.writer.finish()?;
        sink.keep()?;
        Ok(Packed {
            summary,
            skipped: self.skipped,
        })
    }
}

/// Reads the files from the dump as they are needed, one at a time.
fn dump(options: &Options, scenes: &SceneList, out: &mut dyn Write) -> Result<Packed, Error> {
    let (mut disc, report) = dump::run(&dump::Options {
        input: options.input.clone(),
        key: options.key.clone(),
        unchecked: options.unchecked,
    })?;
    dump::describe(&disc, &report, out)?;
    out.flush()?;
    drop(report);
    let program = disc.main_dol()?;
    let plan = plan::plan(&disc, true, scenes)?;
    let mut packer = Packer::new(options, Some(&disc.info().id))?;
    packer.skipped = plan.skipped;

    let size = |f: &Planned| match f.source {
        plan::Source::File(i) => disc.files()[i].size as u64,
        plan::Source::Program => program.len() as u64,
    };
    let sizes: Vec<u64> = plan.files.iter().map(size).collect();
    let (mut done, total) = (0, sizes.iter().sum());
    let mut shown = Percent::default();
    let mut companions = Companions::default();
    for (n, file) in plan.files.iter().enumerate() {
        shown.show("converting", done, total);
        done += sizes[n];
        let companion = plan::companion(&mut companions, &plan.files, n, &mut disc)?;
        match file.source {
            plan::Source::File(i) => {
                let data = plan::whole(&mut disc, i)?;
                let input = Input::new(&file.path, &data).with(companion.as_deref());
                packer.convert(&input, file.scene)?;
            }
            plan::Source::Program => {
                match packer.convert(&Input::new(&file.path, &program), file.scene) {
                    // The converter takes only the game's own program, which a test disc can't have.
                    Err(ConvertError::Bad { .. }) if options.unchecked => {
                        let why = "not the game's program, and --unchecked was given";
                        packer.skipped.push((file.path.clone(), why));
                    }
                    other => other?,
                }
            }
        }
    }
    shown.clear();
    packer.finish()
}

fn folder(options: &Options, scenes: &SceneList) -> Result<Packed, Error> {
    // Listed before the output exists, so an output folder inside the input can't feed itself.
    let mut sources = Vec::new();
    walk(&options.input, "", &mut sources)?;
    // Folder order differs between systems; path order doesn't.
    sources.sort_by(|a, b| a.path.cmp(&b.path));
    if let Some(w) = sources.windows(2).find(|w| w[0].path == w[1].path) {
        let (a, b) = (w[0].file.display(), w[1].file.display());
        return Err(format!("{a} and {b} differ only in capitals").into());
    }
    let paths: Vec<String> = sources.iter().map(|s| s.path.clone()).collect();
    let order = scenes.plan(&paths)?;

    let mut packer = Packer::new(options, None)?;
    let files: HashMap<&str, &Path> = sources
        .iter()
        .map(|s| (s.path.as_str(), s.file.as_path()))
        .collect();
    let mut companions = Companions::default();
    for (scene, i) in order {
        let source = &sources[i];
        let failed = |e: &dyn std::fmt::Display| format!("{}: {e}", source.file.display());
        if options.raw {
            let meta = FileMeta {
                path: &source.path,
                scene,
                kind: Kind::RAW,
                flags: 0,
            };
            let mut file = File::open(&source.file).map_err(|e| failed(&e))?;
            let added = packer.writer.add(&meta, &mut file);
            added.map_err(|e| failed(&e))?;
            continue;
        }
        if let Some(s) = skip::find(&source.path) {
            packer.skipped.push((source.path.clone(), s.reason));
            continue;
        }
        let data = fs::read(&source.file).map_err(|e| failed(&e))?;
        let companion = companions.of(&source.path, &mut |path| {
            let data = files.get(path).map(fs::read).transpose();
            data.map_err(|e| e.to_string())
        })?;
        let input = Input::new(&source.path, &data).with(companion.as_deref());
        packer.convert(&input, scene)?;
    }
    packer.finish()
}

fn walk(folder: &Path, prefix: &str, out: &mut Vec<Source>) -> Result<(), Error> {
    let failed = |e| format!("{}: {e}", folder.display());
    for item in fs::read_dir(folder).map_err(failed)? {
        let item = item.map_err(failed)?;
        let file = item.path();
        let name = item.file_name();
        let name = name.to_str().unwrap_or_default();
        if is_host_litter(name) {
            eprintln!("skipped {}", file.display());
            continue;
        }
        let path = canonical_path(&format!("{prefix}{name}"))
            .ok_or_else(|| format!("{}: name can't be stored in a pack", file.display()))?;
        let kind = item.file_type().map_err(failed)?;
        if kind.is_dir() {
            walk(&file, &format!("{path}/"), out)?;
        } else if kind.is_file() {
            out.push(Source { file, path });
        } else {
            return Err(format!("{}: not a plain file or folder", file.display()).into());
        }
    }
    Ok(())
}

/// Files the desktop leaves in folders. Packing them would make the result depend on the computer.
pub(crate) fn is_host_litter(name: &str) -> bool {
    matches!(name, ".DS_Store" | "Thumbs.db" | "desktop.ini") || name.starts_with("._")
}
