//! Where the bytes of a dump come from. The caller implements these: files natively, file slices in the browser.

use std::io::{self, Read};

use super::DiscError;
use crate::pack::sha1::{Digest, Sha1};

/// One file, read at any offset.
pub trait ReadAt {
    fn size(&mut self) -> io::Result<u64>;
    /// Fills `buf` or fails. Only called for bytes inside `size`.
    fn read_at(&mut self, offset: u64, buf: &mut [u8]) -> io::Result<()>;
}

/// A folder, as a flat list of files.
pub trait Folder {
    /// Every file in it with its size. Paths have `/` between names and start inside the folder; the order doesn't matter.
    fn list(&mut self) -> io::Result<Vec<(String, u64)>>;
    /// Fills `buf` or fails. `path` is spelled as [`Folder::list`] gave it.
    fn read_at(&mut self, path: &str, offset: u64, buf: &mut [u8]) -> io::Result<()>;
}

impl ReadAt for Vec<u8> {
    fn size(&mut self) -> io::Result<u64> {
        Ok(self.len() as u64)
    }

    fn read_at(&mut self, offset: u64, buf: &mut [u8]) -> io::Result<()> {
        let data = usize::try_from(offset)
            .ok()
            .and_then(|start| self.get(start..start.checked_add(buf.len())?))
            .ok_or(io::ErrorKind::UnexpectedEof)?;
        buf.copy_from_slice(data);
        Ok(())
    }
}

/// Reads go to the file in pieces of this size: small reads are slow, most of all in a browser.
const WINDOW: usize = 1 << 20;
const SECTOR: u64 = 0x8000;

/// A [`ReadAt`] with a buffer in front, which can hash the whole file on the side.
pub(super) struct Source {
    inner: Box<dyn ReadAt>,
    size: u64,
    window: Vec<u8>,
    /// File offset of `window`. Always on a sector.
    at: u64,
    hash: Option<WholeHash>,
}

/// Hashes the file front to back while others read from it. What they skip is read here, what they read again isn't
/// hashed again, so checking every file and the whole image takes one pass.
struct WholeHash {
    sha1: Sha1,
    done: u64,
    /// Sectors that hold nothing but zeros are counted in here. Encrypted data never looks like that.
    watch: std::ops::Range<u64>,
    wiped: u64,
}

pub(super) struct WholeFile {
    pub sha1: Digest,
    pub wiped_sectors: u64,
}

impl Source {
    pub fn new(mut inner: Box<dyn ReadAt>) -> io::Result<Self> {
        Ok(Source {
            size: inner.size()?,
            inner,
            window: Vec::new(),
            at: 0,
            hash: None,
        })
    }

    pub fn size(&self) -> u64 {
        self.size
    }

    pub fn read(&mut self, offset: u64, buf: &mut [u8]) -> Result<(), DiscError> {
        let end = offset.checked_add(buf.len() as u64);
        if end.is_none_or(|end| end > self.size) {
            return Err(DiscError::Truncated);
        }
        let mut offset = offset;
        let mut rest = buf;
        while !rest.is_empty() {
            let window = self.at..self.at + self.window.len() as u64;
            if !window.contains(&offset) {
                self.move_to(offset)?;
            }
            let from = (offset - self.at) as usize;
            let n = rest.len().min(self.window.len() - from);
            let (now, later) = rest.split_at_mut(n);
            now.copy_from_slice(&self.window[from..from + n]);
            offset += n as u64;
            rest = later;
        }
        Ok(())
    }

    pub fn vec(&mut self, offset: u64, len: usize) -> Result<Vec<u8>, DiscError> {
        // Checked before the memory is taken, so a made-up length can't ask for more than the file holds.
        if len as u64 > self.size {
            return Err(DiscError::Truncated);
        }
        let mut v = vec![0; len];
        self.read(offset, &mut v)?;
        Ok(v)
    }

    pub fn start_whole_hash(&mut self, watch: std::ops::Range<u64>) {
        // The window's contents went by unseen.
        self.window.clear();
        self.hash = Some(WholeHash {
            sha1: Sha1::new(),
            done: 0,
            watch,
            wiped: 0,
        });
    }

    /// Reads the rest of the file. `progress` gets the bytes hashed so far.
    pub fn finish_whole_hash(
        &mut self,
        progress: &mut dyn FnMut(u64),
    ) -> Result<Option<WholeFile>, DiscError> {
        while let Some(done) = self.hash.as_ref().map(|h| h.done) {
            progress(done);
            if done >= self.size {
                break;
            }
            self.fill(done)?;
        }
        Ok(self.hash.take().map(|h| WholeFile {
            sha1: h.sha1.finish(),
            wiped_sectors: h.wiped,
        }))
    }

    fn move_to(&mut self, offset: u64) -> io::Result<()> {
        let start = offset / SECTOR * SECTOR;
        while let Some(done) = self.hash.as_ref().map(|h| h.done).filter(|d| *d < start) {
            self.fill(done)?;
        }
        if !(self.at..self.at + self.window.len() as u64).contains(&offset) {
            self.fill(start)?;
        }
        Ok(())
    }

    /// `start` is on a sector and inside the file.
    fn fill(&mut self, start: u64) -> io::Result<()> {
        let len = (self.size - start).min(WINDOW as u64) as usize;
        if self.window.len() != len {
            self.window = vec![0; len];
        }
        self.at = start;
        if let Err(e) = self.inner.read_at(start, &mut self.window) {
            self.window.clear();
            return Err(e);
        }
        if let Some(h) = &mut self.hash {
            // `done` is on a sector or at the end of the file, and never past what was read in order.
            if let Some(new) = h
                .done
                .checked_sub(start)
                .and_then(|skip| self.window.get(skip as usize..))
            {
                h.sha1.update(new);
                for (i, sector) in new.chunks(SECTOR as usize).enumerate() {
                    let at = h.done + i as u64 * SECTOR;
                    if h.watch.contains(&at) && is_zero(sector) {
                        h.wiped += 1;
                    }
                }
                h.done += new.len() as u64;
            }
        }
        Ok(())
    }

    /// Part of the file as a stream, for the decompressors.
    pub fn section(&mut self, offset: u64, len: u64) -> Result<Section<'_>, DiscError> {
        let end = offset.checked_add(len).filter(|end| *end <= self.size);
        Ok(Section {
            end: end.ok_or(DiscError::Truncated)?,
            source: self,
            at: offset,
            failed: None,
        })
    }
}

pub(super) struct Section<'a> {
    source: &'a mut Source,
    at: u64,
    end: u64,
    /// A real read error. The decompressors wrap errors in their own, and a lost drive isn't a damaged file.
    pub failed: Option<io::Error>,
}

impl Read for Section<'_> {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        let n = (buf.len() as u64).min(self.end - self.at) as usize;
        match self.source.read(self.at, &mut buf[..n]) {
            Ok(()) => {
                self.at += n as u64;
                Ok(n)
            }
            Err(DiscError::Io(e)) => {
                let kind = e.kind();
                self.failed = Some(e);
                // `Interrupted` would be tried again for ever.
                Err(match kind {
                    io::ErrorKind::Interrupted => io::ErrorKind::Other.into(),
                    kind => kind.into(),
                })
            }
            Err(_) => Err(io::ErrorKind::UnexpectedEof.into()),
        }
    }
}

pub(super) fn is_zero(data: &[u8]) -> bool {
    data.iter().all(|b| *b == 0)
}

pub(super) fn be16(b: &[u8], at: usize) -> u16 {
    u16::from_be_bytes([b[at], b[at + 1]])
}

pub(super) fn be32(b: &[u8], at: usize) -> u32 {
    u32::from_be_bytes([b[at], b[at + 1], b[at + 2], b[at + 3]])
}

pub(super) fn be64(b: &[u8], at: usize) -> u64 {
    (be32(b, at) as u64) << 32 | be32(b, at + 4) as u64
}

/// Offsets on a Wii disc are stored divided by 4.
pub(super) fn be32x4(b: &[u8], at: usize) -> u64 {
    be32(b, at) as u64 * 4
}
