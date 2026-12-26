//! Pack writer and reader. The layout is in [`format`] and in `docs/prep-tool.md`.

pub mod format;
mod reader;
mod scenes;
pub mod sha1;
mod writer;

use std::fmt;
use std::io;

pub use reader::{BadChunk, Pack};
pub use scenes::{SceneList, SceneListError};
pub use writer::{FileMeta, PackWriter, Summary, WriterOptions};

/// Where a pack is written. Parts are numbered from 0 (`GALAXY.GXP`).
///
/// Writes run front to back, one part after another, and then return once to offset 0 of each part for its header.
/// Until that last step a part starts with zeros, so an interrupted pack is never mistaken for a good one.
pub trait PartSink {
    fn write_at(&mut self, part: u32, offset: u64, data: &[u8]) -> io::Result<()>;
}

/// Where a pack is read from.
pub trait PartSource {
    /// Size of a part, or `None` if it doesn't exist.
    fn part_size(&mut self, part: u32) -> io::Result<Option<u64>>;
    /// Fills `buf` or fails.
    fn read_at(&mut self, part: u32, offset: u64, buf: &mut [u8]) -> io::Result<()>;
}

/// A pack held in memory, for tests and small packs.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct MemoryParts(pub Vec<Vec<u8>>);

impl PartSink for MemoryParts {
    fn write_at(&mut self, part: u32, offset: u64, data: &[u8]) -> io::Result<()> {
        let (part, start) = (part as usize, to_usize(offset)?);
        let end = start
            .checked_add(data.len())
            .ok_or(io::ErrorKind::InvalidInput)?;
        if self.0.len() <= part {
            self.0.resize(part + 1, Vec::new());
        }
        let p = &mut self.0[part];
        if p.len() < end {
            p.resize(end, 0);
        }
        p[start..end].copy_from_slice(data);
        Ok(())
    }
}

impl PartSource for MemoryParts {
    fn part_size(&mut self, part: u32) -> io::Result<Option<u64>> {
        Ok(self.0.get(part as usize).map(|p| p.len() as u64))
    }

    fn read_at(&mut self, part: u32, offset: u64, buf: &mut [u8]) -> io::Result<()> {
        let start = to_usize(offset)?;
        let data = self
            .0
            .get(part as usize)
            .and_then(|p| p.get(start..start.checked_add(buf.len())?))
            .ok_or(io::ErrorKind::UnexpectedEof)?;
        buf.copy_from_slice(data);
        Ok(())
    }
}

fn to_usize(v: u64) -> io::Result<usize> {
    usize::try_from(v).map_err(|_| io::ErrorKind::InvalidInput.into())
}

/// Anything that can go wrong with a pack, worded for the person running the tool.
#[derive(Debug)]
pub enum PackError {
    Io(io::Error),

    // Writing
    BadPath(String),
    DuplicatePath(String),
    /// Two different paths with the same hash. One of them has to be renamed by its converter.
    HashCollision(String, String),
    /// Files must be added scene by scene, lowest number first.
    SceneOrder {
        path: String,
        scene: u32,
        after: u32,
    },
    BadOption(&'static str),
    TooBig(&'static str),
    /// An earlier write failed, so the pack can't be finished.
    WriterFailed,

    // Reading
    MissingPart(u32),
    PartSize {
        part: u32,
        expected: u64,
        found: u64,
    },
    NotAPack {
        part: u32,
    },
    DamagedHeader {
        part: u32,
    },
    WrongVersion(u32),
    /// The part is sound but belongs to another pack or another position.
    ForeignPart(u32),
    DamagedToc,
    DamagedNames,
    /// Hashes match but the contents make no sense: a bug in the tool that wrote it, or a forged pack.
    Invalid(&'static str),
}

impl fmt::Display for PackError {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        let name = |part: &u32| format!("part {part} (.{})", format::part_extension(*part));
        match self {
            Self::Io(e) => write!(f, "{e}"),
            Self::BadPath(p) => write!(f, "{p:?}: this path can't be stored in a pack"),
            Self::DuplicatePath(p) => write!(f, "{p}: added twice (capitals don't count)"),
            Self::HashCollision(a, b) => write!(f, "{a} and {b} have the same path hash"),
            Self::SceneOrder { path, scene, after } => {
                write!(f, "{path}: scene {scene} added after scene {after}")
            }
            Self::BadOption(what) => write!(f, "bad option: {what}"),
            Self::TooBig(what) => write!(f, "too big for the pack format: {what}"),
            Self::WriterFailed => write!(f, "an earlier write to this pack failed"),
            Self::MissingPart(p) => write!(f, "{} is missing", name(p)),
            Self::PartSize {
                part,
                expected,
                found,
            } => write!(
                f,
                "{} is {found} bytes, expected {expected}. Copy it again",
                name(part)
            ),
            Self::NotAPack { part } => write!(f, "{} is not a Galaxy-Box pack", name(part)),
            Self::DamagedHeader { part } => {
                write!(f, "{}: damaged header. Copy it again", name(part))
            }
            Self::WrongVersion(v) => write!(
                f,
                "pack format {v}, but this tool reads format {}",
                format::FORMAT_VERSION
            ),
            Self::ForeignPart(p) => write!(f, "{} belongs to a different pack", name(p)),
            Self::DamagedToc => write!(f, "damaged table of contents. Copy the last part again"),
            Self::DamagedNames => write!(f, "damaged name list. Copy the last part again"),
            Self::Invalid(what) => write!(f, "invalid pack: {what}"),
        }
    }
}

impl std::error::Error for PackError {}

impl From<io::Error> for PackError {
    fn from(e: io::Error) -> Self {
        Self::Io(e)
    }
}
