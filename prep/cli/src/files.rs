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

/// Writes parts into a folder. Never replaces a file, and removes what it wrote unless [`FileSink::keep`] is called.
pub struct FileSink {
    folder: PathBuf,
    /// The last part written, and where its next write lands without a seek.
    open: Option<(u32, File, u64)>,
    created: Vec<PathBuf>,
}

impl FileSink {
    /// Fails if the folder already holds a pack: parts left over from it would sit beside the new ones.
    pub fn new(folder: &Path) -> Result<Self, Error> {
        fs::create_dir_all(folder)?;
        for item in fs::read_dir(folder)? {
            let name = item?.file_name();
            let name = name.to_string_lossy().to_ascii_uppercase();
            let is_part = name.strip_prefix("GALAXY.").is_some_and(|e| {
                e == "GXP" || (e.len() == 3 && e.bytes().all(|b| b.is_ascii_digit()))
            });
            if is_part {
                let folder = folder.display();
                return Err(
                    format!("{folder} already holds a pack ({name}). Remove it first").into(),
                );
            }
        }
        Ok(FileSink {
            folder: folder.to_path_buf(),
            open: None,
            created: Vec::new(),
        })
    }

    pub fn keep(mut self) -> io::Result<()> {
        if let Some((_, f, _)) = self.open.take() {
            f.sync_all()?;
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
        let path = part_path(&self.folder, part);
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
