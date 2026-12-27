//! Why a dump can't be used, worded for the player: what is wrong, then what to do next.

use std::fmt;
use std::io;

use super::Format;

const DUMP_AGAIN: &str = "Copy it again from where you saved it, or make a new dump of your disc.";
const CONVERT: &str =
    "Open it in Dolphin, right-click it, choose Convert File, pick RVZ, and drop that in instead.";

#[derive(Debug)]
pub enum DiscError {
    /// The computer couldn't read the file.
    Io(io::Error),

    // What was dropped in
    /// Nothing this tool knows.
    NotADisc,
    /// A known file that isn't a disc image this tool reads. Holds what it is.
    OtherFormat(&'static str),
    GameCube,
    NotAnExtractedDisc,
    /// A disc image with its encryption taken off, or without a game on it.
    UnusualDisc(&'static str),
    UnsupportedCompression(u32),
    UnsupportedVersion(u32),

    // The key
    NeedsKey(Format),
    BadKeyFile,
    WrongKey,

    // The wrong disc
    WrongRegion(&'static str),
    WrongGame {
        id: String,
        title: String,
    },
    WrongRevision {
        found: u8,
        wanted: u8,
    },
    WrongDol {
        revision: u8,
    },

    // The right disc, but not as it left the factory
    /// Holds the part of the dump that is damaged.
    Damaged(String),
    Truncated,
    /// Data that something needs was erased from the image. Holds what needs it.
    Wiped(String),
    MissingFile(String),
    ExtraFile(String),
    FileSize {
        path: String,
        found: u64,
        wanted: u64,
    },
    FileHash(String),

    /// The manifest that comes with the tool can't be read.
    BadManifest(&'static str),
}

impl DiscError {
    pub(super) fn damaged(what: &str) -> Self {
        Self::Damaged(what.into())
    }

    /// Names the file that was being read, in place of a vaguer description.
    pub(super) fn reading(self, path: &str) -> Self {
        match self {
            Self::Damaged(_) => Self::Damaged(path.into()),
            Self::Wiped(_) => Self::Wiped(path.into()),
            other => other,
        }
    }
}

impl fmt::Display for DiscError {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        const WANTED: &str = "This tool needs the USA disc, RMGE01.";
        match self {
            Self::Io(e) => write!(
                f,
                "Your computer couldn't read the dump ({e}). Check that the drive it is on is still connected, then try again."
            ),
            Self::NotADisc => write!(
                f,
                "This isn't a Wii disc image. Drop in an RVZ, ISO or WBFS file, or a folder from Dolphin's Extract Entire Disc."
            ),
            Self::OtherFormat("archive") => write!(
                f,
                "This is a compressed archive. Unpack it first, then drop in the disc image from inside it."
            ),
            Self::OtherFormat(what) => write!(f, "This is a {what} file, which this tool doesn't read. {CONVERT}"),
            Self::GameCube => write!(f, "This is a GameCube disc. {WANTED}"),
            Self::NotAnExtractedDisc => write!(
                f,
                "This folder isn't a complete extracted disc. In Dolphin, right-click the game, choose Properties, then \
                 Filesystem, right-click the disc, choose Extract Entire Disc, and drop in the folder it makes."
            ),
            Self::UnusualDisc(what) => write!(f, "This disc image {what}. Make a new dump of your disc."),
            Self::UnsupportedCompression(n) => write!(
                f,
                "This file uses a compression method this tool doesn't know (number {n}). {CONVERT}"
            ),
            Self::UnsupportedVersion(v) => write!(
                f,
                "This file was made by a newer program than this tool knows (format {:x}.{:02x}). Look for a newer Galaxy-Box, \
                 or convert it again with Dolphin.",
                v >> 24,
                v >> 16 & 0xFF
            ),
            Self::NeedsKey(format) => write!(
                f,
                "This {format} file is encrypted, and no key was given. Add your own Wii's common key, or do without one: {}{}",
                CONVERT[..1].to_ascii_lowercase(),
                &CONVERT[1..]
            ),
            Self::BadKeyFile => write!(
                f,
                "That isn't a key. A key is 32 characters, each from 0 to 9 or A to F. A key file holds those or the 16 bytes they stand for, \
                 or it is the keys.bin of your own console's backup."
            ),
            Self::WrongKey => write!(
                f,
                "That key doesn't open this disc. Use the right one, or do without one: {}{}",
                CONVERT[..1].to_ascii_lowercase(),
                &CONVERT[1..]
            ),
            Self::WrongRegion(region) => write!(f, "This is the {region} version of the game. {WANTED}"),
            Self::WrongGame { id, title } if title.is_empty() => {
                write!(f, "This is a different game ({id}). {WANTED}")
            }
            Self::WrongGame { id, title } => write!(f, "This is a different game: {title} ({id}). {WANTED}"),
            Self::WrongRevision { found, wanted } => write!(
                f,
                "This is revision {found} of the disc, and this tool needs revision {wanted}. Another copy of the game may have it: \
                 the revision depends on when the disc was made."
            ),
            Self::WrongDol { revision } => write!(
                f,
                "The game's program (main.dol) isn't the one this tool needs. The dump is modified, damaged, or from another \
                 pressing (this one is revision {revision}). Make a new dump of your own disc, without patches or mods."
            ),
            Self::Damaged(what) => write!(f, "The dump is damaged at: {what}. {DUMP_AGAIN}"),
            Self::Truncated => write!(
                f,
                "The dump is cut short: the end of the file is missing. {DUMP_AGAIN} If it is in several parts (.wbf1, .part1), \
                 keep them in one folder, open the first in Dolphin, and use Convert File to make one RVZ."
            ),
            Self::Wiped(what) => write!(
                f,
                "This image was scrubbed (parts of it were erased to save space), and that took data the game needs: {what}. \
                 Make a new, full dump of your disc."
            ),
            Self::MissingFile(path) => write!(f, "A file is missing: {path}. {DUMP_AGAIN}"),
            Self::ExtraFile(path) => write!(
                f,
                "There is a file that isn't on the original disc: {path}. Make a new dump of your own disc, without patches or mods."
            ),
            Self::FileSize { path, found, wanted } => write!(
                f,
                "A file has the wrong size: {path} is {found} bytes and should be {wanted}. {DUMP_AGAIN}"
            ),
            Self::FileHash(path) => write!(
                f,
                "A file isn't the same as on the original disc: {path}. The dump is damaged or modified. {DUMP_AGAIN}"
            ),
            Self::BadManifest(what) => write!(f, "The list of the disc's files can't be read: {what}."),
        }
    }
}

impl std::error::Error for DiscError {}

impl From<io::Error> for DiscError {
    fn from(e: io::Error) -> Self {
        Self::Io(e)
    }
}
