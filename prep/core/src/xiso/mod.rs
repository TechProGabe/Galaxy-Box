//! Xbox ISO output (card P11): an XDVDFS ("xiso") image.
//!
//! The image is planned from names and sizes alone ([`Layout`]), then written front to back in one pass
//! ([`XisoWriter`]). File data is pushed in by the caller and never held, so a browser can drain the output
//! after every call.
//!
//! Layout: 32 empty sectors, the volume descriptor, the directory tables (root first), the files, then zeros up
//! to a multiple of 64 KiB. Integers are little-endian.

mod layout;
mod pack;
#[cfg(test)]
mod tests;

use std::fmt;
use std::io::{self, Write};

pub use layout::Layout;
pub use pack::PackImage;

/// Longest name the Xbox takes.
pub const MAX_NAME: usize = 42;
/// Longest path, `/` included. The Xbox can't open much longer ones.
pub const MAX_PATH: usize = 255;

const SECTOR: u64 = 2048;

/// A file or folder to put in the image. `path` is relative, with `/` between names. The folders above it are
/// implied, so only empty folders need an entry of their own.
#[derive(Clone, Copy, Debug)]
pub struct Entry<'a> {
    pub path: &'a str,
    /// `None` for a folder.
    pub size: Option<u64>,
}

impl<'a> Entry<'a> {
    pub fn file(path: &'a str, size: u64) -> Self {
        Entry {
            path,
            size: Some(size),
        }
    }

    pub fn folder(path: &'a str) -> Self {
        Entry { path, size: None }
    }
}

/// Anything that can go wrong with an image, worded for the person running the tool.
#[derive(Debug)]
pub enum XisoError {
    Io(io::Error),
    BadName(String),
    /// Given twice, spelled two ways, or both a file and a folder.
    Duplicate(String),
    FileTooBig(String),
    FolderFull(String),
    ImageTooBig,
    /// More data than the file was declared to hold.
    TooMuchData(String),
    /// Finished before this file got all its data.
    MissingData(String),
    /// An earlier write failed, so the image can't be finished.
    WriterFailed,
}

impl fmt::Display for XisoError {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        match self {
            Self::Io(e) => write!(f, "{e}"),
            Self::BadName(p) => write!(
                f,
                "{p:?}: the Xbox can't use this name. Names are up to {MAX_NAME} letters, digits, spaces or \
                 !#$%&'()-.@[]^_`{{}}~ and a path up to {MAX_PATH}"
            ),
            Self::Duplicate(p) => write!(f, "{p}: two things have this name (capitals don't count)"),
            Self::FileTooBig(p) => write!(f, "{p}: too big for an Xbox ISO (4 GB or more)"),
            Self::FolderFull(p) => write!(f, "{p:?}: too many files in one folder"),
            Self::ImageTooBig => write!(f, "too much data for one Xbox ISO"),
            Self::TooMuchData(p) => write!(f, "{p}: got more data than its size"),
            Self::MissingData(p) => write!(f, "{p}: got less data than its size"),
            Self::WriterFailed => write!(f, "an earlier write to this image failed"),
        }
    }
}

impl std::error::Error for XisoError {}

impl From<io::Error> for XisoError {
    fn from(e: io::Error) -> Self {
        Self::Io(e)
    }
}

/// Writes a planned image to `out`, strictly front to back.
///
/// [`new`](Self::new) writes everything before the first file. Then, while [`next_file`](Self::next_file) names
/// a file, pass its data to [`write`](Self::write) in pieces of any size. [`finish`](Self::finish) adds the
/// padding at the end.
pub struct XisoWriter<W: Write> {
    out: W,
    layout: Layout,
    /// Index into `layout.files` of the file being filled.
    current: usize,
    /// Bytes it still needs.
    remaining: u64,
    position: u64,
    failed: bool,
}

impl<W: Write> XisoWriter<W> {
    pub fn new(mut layout: Layout, out: W) -> Result<Self, XisoError> {
        let head = std::mem::take(&mut layout.head);
        let mut writer = XisoWriter {
            out,
            layout,
            current: 0,
            remaining: 0,
            position: 0,
            failed: false,
        };
        writer.pad_to(layout::DESCRIPTOR_SECTOR * SECTOR)?;
        writer.put(&head)?;
        writer.start_file()?;
        Ok(writer)
    }

    /// Which entry (index into the slice given to [`Layout::new`]) the next data belongs to, or `None` when
    /// every file is complete. Empty files are never named.
    pub fn next_file(&self) -> Option<usize> {
        self.layout.files.get(self.current).map(|f| f.entry)
    }

    /// Bytes [`next_file`](Self::next_file) still needs.
    pub fn remaining(&self) -> u64 {
        self.remaining
    }

    /// The sink, so a caller that collects output in memory can drain it between calls.
    pub fn get_mut(&mut self) -> &mut W {
        &mut self.out
    }

    /// Data of the current file. It can't run into the next one.
    pub fn write(&mut self, data: &[u8]) -> Result<(), XisoError> {
        if self.failed {
            return Err(XisoError::WriterFailed);
        }
        if data.len() as u64 > self.remaining {
            let name = self.layout.files.get(self.current);
            return Err(XisoError::TooMuchData(
                name.map_or_else(|| "the image".into(), |f| f.path.clone()),
            ));
        }
        if data.is_empty() {
            return Ok(());
        }
        self.put(data)?;
        self.remaining -= data.len() as u64;
        if self.remaining == 0 {
            self.current += 1;
            self.start_file()?;
        }
        Ok(())
    }

    pub fn finish(mut self) -> Result<W, XisoError> {
        if self.failed {
            return Err(XisoError::WriterFailed);
        }
        if let Some(f) = self.layout.files.get(self.current) {
            return Err(XisoError::MissingData(f.path.clone()));
        }
        self.pad_to(self.layout.image_size())?;
        self.out.flush()?;
        Ok(self.out)
    }

    /// Moves past empty files and pads up to where the next one with data starts.
    fn start_file(&mut self) -> Result<(), XisoError> {
        while let Some(f) = self.layout.files.get(self.current) {
            if f.size != 0 {
                let (start, size) = (f.sector as u64 * SECTOR, f.size as u64);
                self.pad_to(start)?;
                self.remaining = size;
                break;
            }
            self.current += 1;
        }
        Ok(())
    }

    fn pad_to(&mut self, offset: u64) -> Result<(), XisoError> {
        const ZEROS: [u8; SECTOR as usize] = [0; SECTOR as usize];
        while self.position < offset {
            let n = (offset - self.position).min(SECTOR) as usize;
            self.put(&ZEROS[..n])?;
        }
        Ok(())
    }

    fn put(&mut self, data: &[u8]) -> Result<(), XisoError> {
        if let Err(e) = self.out.write_all(data) {
            self.failed = true;
            return Err(e.into());
        }
        self.position += data.len() as u64;
        Ok(())
    }
}
