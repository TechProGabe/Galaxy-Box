//! `gxprep pack`.

use std::collections::HashMap;
use std::fs::{self, File};
use std::path::{Path, PathBuf};

use gxprep_core::conv::{self, skip, Companions, ConvertError, Input, LEFT_OUT};
use gxprep_core::pack::format::{canonical_path, Kind};
use gxprep_core::pack::{FileMeta, PackWriter, SceneList, Summary, WriterOptions};

use crate::files::FileSink;
use crate::Error;

#[derive(Default)]
pub struct Options {
    pub input: PathBuf,
    pub output: PathBuf,
    pub raw: bool,
    pub scenes: Option<PathBuf>,
    pub writer: WriterOptions,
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

pub fn run(options: &Options) -> Result<Packed, Error> {
    let scenes = match &options.scenes {
        Some(p) => {
            let text = fs::read_to_string(p).map_err(|e| format!("{}: {e}", p.display()))?;
            SceneList::parse(&text)?
        }
        None => SceneList::default(),
    };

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
    let plan = scenes.plan(&paths)?;

    let mut writer = PackWriter::new(FileSink::new(&options.output)?, &options.writer)?;
    let mut skipped = Vec::new();
    let files: HashMap<&str, &Path> = sources
        .iter()
        .map(|s| (s.path.as_str(), s.file.as_path()))
        .collect();
    let mut companions = Companions::default();
    for (scene, i) in plan {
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
            writer.add(&meta, &mut file).map_err(|e| failed(&e))?;
            continue;
        }
        if let Some(s) = skip::find(&source.path) {
            skipped.push((source.path.clone(), s.reason));
            continue;
        }
        let data = fs::read(&source.file).map_err(|e| failed(&e))?;
        let companion = companions.of(&source.path, &mut |path| {
            let data = files.get(path).map(fs::read).transpose();
            data.map_err(|e| e.to_string())
        })?;
        let input = Input::new(&source.path, &data).with(companion.as_deref());
        conv::convert(&input, &mut |o| {
            if o.kind == LEFT_OUT {
                let why = skip::find_unused(&o.path).map_or("", |s| s.reason);
                skipped.push((o.path, why));
                return Ok(());
            }
            let meta = FileMeta {
                path: &o.path,
                scene,
                kind: o.kind,
                flags: o.flags,
            };
            writer
                .add(&meta, &mut o.data.as_slice())
                .map_err(|e| ConvertError::Output(e.to_string()))
        })?;
    }
    let (summary, sink) = writer.finish()?;
    sink.keep()?;
    Ok(Packed { summary, skipped })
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
