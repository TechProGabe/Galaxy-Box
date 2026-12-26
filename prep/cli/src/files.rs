//! Pack parts as files on disk.

use std::fs::{self, File, OpenOptions};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};

use gxprep_core::pack::format::part_extension;
use gxprep_core::pack::{Pack, PartSink, PartSource};

use crate::Error;

const NAME: &str = "GALAXY.GXP";

/// Path of a part, given the pack's first file or its folder.
pub fn part_path(pack: &Path, part: u32) -> PathBuf {
    let first = if pack.is_dir() {
        pack.join(NAME)
    } else {
        pack.to_path_buf()
    };
    if part == 0 {
        first
    } else {
        first.with_extension(part_extension(part))
    }
}

pub fn open(path: &Path) -> Result<Pack<FileSource>, Error> {
    let source = FileSource {
        pack: path.to_path_buf(),
        open: None,
    };
    Pack::open(source).map_err(|e| format!("{}: {e}", path.display()).into())
}

/// Reads parts, keeping the last one used open.
pub struct FileSource {
    pack: PathBuf,
    open: Option<(u32, File)>,
}

impl PartSource for FileSource {
    fn part_size(&mut self, part: u32) -> io::Result<Option<u64>> {
        match fs::metadata(part_path(&self.pack, part)) {
            Ok(m) => Ok(Some(m.len())),
            Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(None),
            Err(e) => Err(e),
        }
    }

    fn read_at(&mut self, part: u32, offset: u64, buf: &mut [u8]) -> io::Result<()> {
        let file = match &mut self.open {
            Some((p, f)) if *p == part => f,
            slot => {
                let f = File::open(part_path(&self.pack, part))?;
                &mut slot.insert((part, f)).1
            }
        };
        file.seek(SeekFrom::Start(offset))?;
        file.read_exact(buf)
    }
}

/// What a part's name ends in until the whole pack is written, when it takes the place of another.
const NEW: &str = ".new";

/// The parts of a pack in a folder, whatever the capitals of their names. With `new`, those that never got their names.
fn parts_in(folder: &Path, new: bool) -> io::Result<Vec<PathBuf>> {
    let mut found = Vec::new();
    for item in fs::read_dir(folder)? {
        let path = item?.path();
        let name = path.file_name().unwrap_or_default().to_string_lossy();
        let name = match (name.strip_suffix(NEW), new) {
            (Some(name), true) => name.to_ascii_uppercase(),
            (None, false) => name.to_ascii_uppercase(),
            _ => continue,
        };
        let is_part = name
            .strip_prefix("GALAXY.")
            .is_some_and(|e| e == "GXP" || (e.len() == 3 && e.bytes().all(|b| b.is_ascii_digit())));
        if is_part {
            found.push(path);
        }
    }
    Ok(found)
}

/// Fails if the folder already holds a pack: parts left over from it would sit beside the new ones.
pub fn check_free(folder: &Path) -> Result<(), Error> {
    if !folder.exists() {
        return Ok(());
    }
    let failed = |e: io::Error| format!("{}: {e}", folder.display());
    match parts_in(folder, false).map_err(failed)?.first() {
        None => Ok(()),
        Some(part) => Err(format!(
            "{} already holds a pack ({}). Pick another folder, or put a new pack in its place with --replace",
            folder.display(),
            part.file_name().unwrap_or_default().to_string_lossy()
        )
        .into()),
    }
}

/// Writes parts into a folder, and removes what it wrote unless [`FileSink::keep`] is called. Only with `replace` does it touch
/// a pack that is there, and then not before the new one is complete.
pub struct FileSink {
    folder: PathBuf,
    replace: bool,
    /// The last part written, and where its next write lands without a seek.
    open: Option<(u32, File, u64)>,
    created: Vec<PathBuf>,
}

impl FileSink {
    pub fn new(folder: &Path, replace: bool) -> Result<Self, Error> {
        fs::create_dir_all(folder).map_err(|e| format!("{}: {e}", folder.display()))?;
        if replace {
            // Of a run that was stopped.
            for path in parts_in(folder, true)? {
                fs::remove_file(path)?;
            }
        } else {
            check_free(folder)?;
        }
        Ok(FileSink {
            folder: folder.to_path_buf(),
            replace,
            open: None,
            created: Vec::new(),
        })
    }

    pub fn keep(mut self) -> io::Result<()> {
        if let Some((_, f, _)) = self.open.take() {
            f.sync_all()?;
        }
        if self.replace {
            for path in parts_in(&self.folder, false)? {
                fs::remove_file(path)?;
            }
            // From here on the new pack is the only one, so what goes wrong doesn't remove it.
            for path in std::mem::take(&mut self.created) {
                fs::rename(&path, path.with_extension(""))?;
            }
        }
        self.created.clear();
        Ok(())
    }

    fn part(&mut self, part: u32) -> io::Result<(File, u64)> {
        if let Some((p, f, at)) = self.open.take() {
            if p == part {
                return Ok((f, at));
            }
            // Report a full disk or a pulled drive now, not after saying "done".
            f.sync_all()?;
        }
        let mut path = part_path(&self.folder, part);
        if self.replace {
            path.as_mut_os_string().push(NEW);
        }
        if self.created.contains(&path) {
            return Ok((OpenOptions::new().write(true).open(path)?, 0));
        }
        let f = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&path)?;
        self.created.push(path);
        Ok((f, 0))
    }
}

impl PartSink for FileSink {
    fn write_at(&mut self, part: u32, offset: u64, data: &[u8]) -> io::Result<()> {
        let (mut f, at) = self.part(part)?;
        if at != offset {
            f.seek(SeekFrom::Start(offset))?;
        }
        f.write_all(data)?;
        self.open = Some((part, f, offset + data.len() as u64));
        Ok(())
    }
}

impl Drop for FileSink {
    fn drop(&mut self) {
        self.open = None;
        for path in &self.created {
            let _ = fs::remove_file(path);
        }
    }
}
