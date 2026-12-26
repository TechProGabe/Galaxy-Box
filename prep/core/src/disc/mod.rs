//! Reads the player's dump, whatever format it is in, and checks that it is the right disc (card P02).
//!
//! [`Found::open`] looks at what was dropped in, [`Found::load`] opens the game in it, and [`Disc`] then gives its files.
//! [`validate`] does all that with every check in between; the page and the command line use that.
//!
//! Everything in a dump is checked before use: a damaged or hostile file gives a [`DiscError`], never a panic, and never
//! makes the tool take more memory than its real size explains.

mod codec;
mod crypt;
mod error;
mod folder;
mod fst;
mod image;
mod manifest;
mod source;
#[cfg(test)]
mod tests;
mod validate;
mod wia;

use std::fmt;

use crate::pack::sha1::{Digest, Sha1};

pub use crypt::Key;
pub use error::DiscError;
pub use fst::FileEntry;
pub use manifest::{Manifest, Sum};
pub use source::{Folder, ReadAt};
pub use validate::{validate, Note, Report, Target};

use folder::FolderDisc;
use fst::{dol_size, parse_boot, parse_fst, Boot, BOOT, DOL_HEAD};
use image::{Image, Partition};
use source::be32;

/// What the player dropped in.
pub enum Input {
    Image(Box<dyn ReadAt>),
    Folder(Box<dyn Folder>),
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Format {
    Iso,
    Wbfs,
    Rvz,
    Wia,
    Folder,
}

impl fmt::Display for Format {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        f.write_str(match self {
            Self::Iso => "ISO",
            Self::Wbfs => "WBFS",
            Self::Rvz => "RVZ",
            Self::Wia => "WIA",
            Self::Folder => "extracted folder",
        })
    }
}

/// What the disc says about itself. Printable ASCII only, whatever the dump holds.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Info {
    pub format: Format,
    /// Six characters: game, region, publisher.
    pub id: String,
    pub revision: u8,
    pub title: String,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Progress {
    pub done: u64,
    pub total: u64,
}

/// A dump whose header has been read. Nothing in it needed a key so far.
pub struct Found {
    info: Info,
    data: Data,
}

enum Data {
    Image(Box<Image>),
    Folder(Box<FolderDisc>, Box<[u8; BOOT]>),
}

impl Found {
    pub fn open(input: Input) -> Result<Self, DiscError> {
        let (data, format, head) = match input {
            Input::Image(file) => {
                let mut image = Image::open(file)?;
                let mut head = [0; 0x80];
                match image.read(0, &mut head) {
                    // Too short for a header, so it never was a disc.
                    Err(DiscError::Truncated) => return Err(DiscError::NotADisc),
                    other => other?,
                }
                if image.format == Format::Iso {
                    let mut mark = [0; 4];
                    if image.read(0x200, &mut mark).is_ok() && &mark == b"NKIT" {
                        return Err(DiscError::UnusualDisc(
                            "was rebuilt by NKit, which leaves things out",
                        ));
                    }
                }
                let format = image.format;
                (Data::Image(Box::new(image)), format, head)
            }
            Input::Folder(folder) => {
                let (disc, boot) = FolderDisc::open(folder)?;
                let mut head = [0; 0x80];
                head.copy_from_slice(&boot[..0x80]);
                let data = Data::Folder(Box::new(disc), Box::new(boot));
                (data, Format::Folder, head)
            }
        };
        if be32(&head, 0x18) != 0x5D1C_9EA3 {
            return Err(match (be32(&head, 0x1C), format) {
                (0xC233_9F3D, _) => DiscError::GameCube,
                (_, Format::Iso) => DiscError::NotADisc,
                (_, Format::Folder) => DiscError::NotAnExtractedDisc,
                _ => DiscError::damaged("disc header"),
            });
        }
        let info = Info {
            format,
            id: printable(&head[..6]),
            revision: head[7],
            title: printable(&head[0x20..0x60]),
        };
        Ok(Found { info, data })
    }

    pub fn info(&self) -> &Info {
        &self.info
    }

    /// Whether [`Found::load`] needs the player's key.
    pub fn needs_key(&self) -> bool {
        matches!(self.info.format, Format::Iso | Format::Wbfs)
    }

    /// Opens the game partition and reads its file table.
    pub fn load(self, key: Option<&Key>) -> Result<Disc, DiscError> {
        let (content, files) = match self.data {
            Data::Folder(mut disc, boot) => {
                let files = disc.load(&boot)?;
                (Content::Folder(disc), files)
            }
            Data::Image(mut image) => {
                let mut partition = Partition::open(&mut image, key)?;
                let mut head = [0; BOOT];
                partition.read(&mut image, 0, &mut head)?;
                let boot = parse_boot(&head)?;
                let mut fst = vec![0; boot.fst_size];
                partition
                    .read(&mut image, boot.fst, &mut fst)
                    .map_err(|e| e.reading("file table"))?;
                let files = parse_fst(&fst)?;
                let end = files.iter().map(|f| f.offset + f.size as u64).max();
                let end = end.unwrap_or(0);
                if end > partition.size {
                    return Err(DiscError::damaged("file table"));
                }
                partition.check_present(&image, end)?;
                (Content::Image(image, Box::new(partition), boot), files)
            }
        };
        Ok(Disc {
            info: self.info,
            content,
            files,
        })
    }
}

fn printable(text: &[u8]) -> String {
    let text = text.split(|b| *b == 0).next().unwrap_or_default();
    let shown = text.iter().map(|b| match b {
        0x20..=0x7E => *b as char,
        _ => '?',
    });
    shown.collect::<String>().trim().to_string()
}

/// A dump with its game open.
pub struct Disc {
    info: Info,
    content: Content,
    files: Vec<FileEntry>,
}

enum Content {
    Image(Box<Image>, Box<Partition>, Boot),
    Folder(Box<FolderDisc>),
}

/// Files are hashed in pieces of this size.
const PIECE: usize = 64 << 10;

impl Disc {
    pub fn info(&self) -> &Info {
        &self.info
    }

    /// Every file of the game, sorted by path without regard to capitals.
    pub fn files(&self) -> &[FileEntry] {
        &self.files
    }

    /// Reads part of a file, given its place in [`Disc::files`]. Fills `buf` or fails. Data that doesn't match the
    /// disc's own hashes is an error, except in a folder, which has none.
    ///
    /// Any order works, but reading in the order of [`Disc::disc_order`] is much faster.
    pub fn read_file(&mut self, file: usize, offset: u64, buf: &mut [u8]) -> Result<(), DiscError> {
        let f = &self.files[file];
        let end = offset.checked_add(buf.len() as u64);
        if end.is_none_or(|end| end > f.size as u64) {
            return Err(DiscError::Io(std::io::ErrorKind::UnexpectedEof.into()));
        }
        match &mut self.content {
            Content::Folder(disc) => disc.read(file, offset, buf),
            Content::Image(image, partition, _) => partition.read(image, f.offset + offset, buf),
        }
        .map_err(|e| e.reading(&f.path))
    }

    /// The game's program.
    pub fn main_dol(&mut self) -> Result<Vec<u8>, DiscError> {
        let name = |e: DiscError| e.reading("main.dol");
        match &mut self.content {
            Content::Folder(disc) => disc.main_dol(),
            Content::Image(image, partition, boot) => {
                let mut head = [0; DOL_HEAD];
                partition.read(image, boot.dol, &mut head).map_err(name)?;
                let mut dol = vec![0; dol_size(&head)? as usize];
                partition.read(image, boot.dol, &mut dol).map_err(name)?;
                Ok(dol)
            }
        }
    }

    /// Places in [`Disc::files`] in the order the files are on the disc.
    pub fn disc_order(&self) -> Vec<usize> {
        let mut order: Vec<usize> = (0..self.files.len()).collect();
        order.sort_by_key(|i| (self.files[*i].offset, *i));
        order
    }

    /// Reads every file once and gives their hashes, in the order of [`Disc::files`]. `each` sees a hash as soon as it
    /// is known and can stop the rest.
    pub fn hash_files(
        &mut self,
        each: &mut dyn FnMut(usize, &Digest) -> Result<(), DiscError>,
        progress: &mut dyn FnMut(u64),
    ) -> Result<Vec<Digest>, DiscError> {
        let mut hashes = vec![Digest::default(); self.files.len()];
        let mut piece = vec![0; PIECE];
        let mut done = 0;
        for i in self.disc_order() {
            let size = self.files[i].size as u64;
            let mut sha1 = Sha1::new();
            let mut at = 0;
            while at < size {
                let n = (size - at).min(PIECE as u64) as usize;
                self.read_file(i, at, &mut piece[..n])?;
                sha1.update(&piece[..n]);
                at += n as u64;
                done += n as u64;
                progress(done);
            }
            hashes[i] = sha1.finish();
            each(i, &hashes[i])?;
        }
        Ok(hashes)
    }
}
