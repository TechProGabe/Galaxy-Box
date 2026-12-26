//! What a disc's pack is made from, and in what order. The page and `gxprep pack` both follow it, so they make the same pack.

use std::sync::Arc;

use crate::conv::{skip, Companions};
use crate::disc::{Disc, DiscError};
use crate::pack::format::canonical_path;
use crate::pack::SceneList;

/// Where a source file of the pack comes from.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Source {
    /// A place in [`Disc::files`].
    File(usize),
    /// `main.dol`, which isn't among the disc's files. Its converter takes the game's built-in data out.
    Program,
}

/// A source file of the pack.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Planned {
    /// As in the pack.
    pub path: String,
    pub source: Source,
    pub scene: u32,
}

pub struct Plan {
    /// In pack order.
    pub files: Vec<Planned>,
    /// The disc's files that are left out on purpose, in the same order, and why.
    pub skipped: Vec<(String, &'static str)>,
}

/// The same files in the same order as for a folder with the disc's files and `main.dol`. A test disc's made-up program
/// has nothing in it, so there `program` is false.
pub fn plan(disc: &Disc, program: bool, scenes: &SceneList) -> Result<Plan, String> {
    let files = disc.files().iter().map(|f| f.path.as_str());
    let paths = files.chain(program.then_some("main.dol")).map(|path| {
        canonical_path(path).ok_or_else(|| format!("{path}: name can't be stored in a pack"))
    });
    let paths = paths.collect::<Result<Vec<_>, _>>()?;
    let order = scenes.plan(&paths).map_err(|e| e.to_string())?;
    if order.len() != paths.len() {
        return Err("two files on the disc differ only in capitals".into());
    }
    let mut plan = Plan {
        files: Vec::new(),
        skipped: Vec::new(),
    };
    for (scene, i) in order {
        let path = paths[i].clone();
        if let Some(s) = skip::find(&path) {
            plan.skipped.push((path, s.reason));
            continue;
        }
        let source = match i < disc.files().len() {
            true => Source::File(i),
            false => Source::Program,
        };
        plan.files.push(Planned {
            path,
            source,
            scene,
        });
    }
    Ok(plan)
}

/// What goes along with a file whose converter needs another one. Whoever has the disc calls it: so that other file is
/// read and unpacked once, however many convert at the same time, and they only get the short form.
pub fn companion(
    companions: &mut Companions,
    files: &[Planned],
    n: usize,
    disc: &mut Disc,
) -> Result<Option<Arc<[u8]>>, String> {
    let found = companions.of(&files[n].path, &mut |path| match files
        .iter()
        .find(|f| f.path == path)
        .map(|f| f.source)
    {
        Some(Source::File(i)) => whole(disc, i).map(Some).map_err(|e| e.to_string()),
        _ => Ok(None),
    });
    found.map_err(|e| e.to_string())
}

/// A whole file, given its place in [`Disc::files`].
pub fn whole(disc: &mut Disc, file: usize) -> Result<Vec<u8>, DiscError> {
    let mut data = vec![0; disc.files()[file].size as usize];
    disc.read_file(file, 0, &mut data)?;
    Ok(data)
}
