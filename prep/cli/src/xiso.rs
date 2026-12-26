//! `gxprep xiso`.

use std::fs::{self, File};
use std::io::{self, BufWriter, Read};
use std::path::{Path, PathBuf};

use gxprep_core::xiso::{Entry, Layout, XisoWriter};

use crate::pack::is_host_litter;
use crate::Error;

struct Source {
    file: PathBuf,
    path: String,
    /// `None` for a folder.
    size: Option<u64>,
}

/// Writes the image and returns its size. Never replaces a file, and leaves none behind if it fails.
pub fn run(input: &Path, output: &Path) -> Result<u64, Error> {
    // Listed before the output exists, so an image inside the input can't feed itself.
    let mut sources = Vec::new();
    walk(input, "", &mut sources)?;
    sources.sort_by(|a, b| a.path.cmp(&b.path));
    let boots = sources
        .iter()
        .any(|s| s.size.is_some() && s.path.eq_ignore_ascii_case("default.xbe"));
    if !boots {
        let input = input.display();
        return Err(
            format!("{input} has no default.xbe, so the Xbox couldn't start the disc").into(),
        );
    }
    let entries: Vec<Entry> = sources
        .iter()
        .map(|s| Entry {
            path: &s.path,
            size: s.size,
        })
        .collect();
    let layout = Layout::new(&entries, 0)?;
    let size = layout.image_size();

    let failed = |e: &dyn std::fmt::Display| format!("{}: {e}", output.display());
    let file = File::create_new(output).map_err(|e| failed(&e))?;
    if let Err(e) = write(layout, &sources, file) {
        let _ = fs::remove_file(output);
        return Err(failed(&e).into());
    }
    Ok(size)
}

fn write(layout: Layout, sources: &[Source], out: File) -> Result<(), Error> {
    let mut writer = XisoWriter::new(layout, BufWriter::new(out))?;
    let mut buffer = vec![0; 1 << 20];
    while let Some(i) = writer.next_file() {
        let path = &sources[i].file;
        let failed = |e: io::Error| format!("{}: {e}", path.display());
        let changed = || format!("{}: changed while being read", path.display());
        let mut file = File::open(path).map_err(failed)?;
        let mut left = writer.remaining();
        while left > 0 {
            let want = left.min(buffer.len() as u64) as usize;
            let n = file.read(&mut buffer[..want]).map_err(failed)?;
            if n == 0 {
                return Err(changed().into());
            }
            writer.write(&buffer[..n])?;
            left -= n as u64;
        }
        if file.read(&mut buffer[..1]).map_err(failed)? != 0 {
            return Err(changed().into());
        }
    }
    let out = writer.finish()?.into_inner().map_err(|e| e.into_error())?;
    // Report a full disk or a pulled drive now, not after saying "done".
    out.sync_all()?;
    Ok(())
}

fn walk(folder: &Path, prefix: &str, out: &mut Vec<Source>) -> Result<(), Error> {
    let failed = |e| format!("{}: {e}", folder.display());
    for item in fs::read_dir(folder).map_err(failed)? {
        let item = item.map_err(failed)?;
        let file = item.path();
        let name = item.file_name();
        let Some(name) = name.to_str() else {
            return Err(format!("{}: the Xbox can't use this name", file.display()).into());
        };
        if is_host_litter(name) {
            eprintln!("skipped {}", file.display());
            continue;
        }
        let path = format!("{prefix}{name}");
        let meta = fs::symlink_metadata(&file).map_err(failed)?;
        if meta.is_dir() {
            // Checked here too, so a very deep tree stops early.
            if path.len() > gxprep_core::xiso::MAX_PATH {
                return Err(format!("{}: path is too long for the Xbox", file.display()).into());
            }
            walk(&file, &format!("{path}/"), out)?;
            out.push(Source {
                file,
                path,
                size: None,
            });
        } else if meta.is_file() {
            out.push(Source {
                file,
                path,
                size: Some(meta.len()),
            });
        } else {
            return Err(format!("{}: not a plain file or folder", file.display()).into());
        }
    }
    Ok(())
}
