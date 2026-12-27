//! The pack format, version 4, as constants and structs. `docs/prep-tool.md` describes the same thing for the
//! C++ reader; change both together, and raise [`FORMAT_VERSION`].
//!
//! The structs are `repr(C)`, little-endian and naturally aligned, so the console uses them in place. Here they are
//! encoded and decoded field by field, which works on any host.

use std::mem::{offset_of, size_of};

use super::sha1::{sha1, Digest, DIGEST_SIZE};

pub const MAGIC: [u8; 8] = *b"GXBPACK\0";
/// 2: [`FLAG_IN_ARCHIVE`] and [`TocHead::in_archive_count`]. No version 1 pack was ever given out. 3: archives share pictures, fonts and
/// effects are packed. 4: they share pictures that bend others too, which a program for version 3 takes for damage when it checks them.
pub const FORMAT_VERSION: u32 = 4;

pub const HEADER_SIZE: usize = 4096;
/// Bytes of a part header covered by its own SHA-1, which fills the rest.
pub const HEADER_HASHED: usize = HEADER_SIZE - DIGEST_SIZE;

/// Files start on this boundary. Also the unit of every offset in the table.
pub const SECTOR: u32 = 2048;
pub const CHUNK_SIZE: u32 = 1 << 20;
pub const CHUNK_SECTORS: u32 = CHUNK_SIZE / SECTOR;

/// The size no part may pass: 1.9 GiB, rounded down.
pub const PART_LIMIT: u64 = (1u64 << 30) * 19 / 10;
/// Data in a full part. A whole number of chunks, with room left for the table and names in the last part.
pub const PART_DATA_SECTORS: u32 = 1936 * CHUNK_SECTORS;
pub const MAX_PARTS: u32 = 1000;

/// Caps that keep a damaged size field from asking for a lot of memory.
pub const MAX_TOC_SIZE: u32 = 4 << 20;
pub const MAX_NAMES_SIZE: u32 = 4 << 20;
pub const MAX_PATH: usize = 255;

pub const COMPRESSION_NONE: u8 = 0;
/// Reserved for card M06. Version 2 writers don't write it and readers refuse it.
pub const COMPRESSION_LZ4: u8 = 1;

/// The GPU reads this file, so it must be loaded into the contiguous block.
pub const FLAG_GPU: u8 = 1 << 0;
/// The file is inside an archive that was unpacked into the pack, so the archive's own list has its place and size and
/// the console needs no entry for it. The writer sets this by itself; callers never pass it.
pub const FLAG_IN_ARCHIVE: u8 = 1 << 1;
pub const FLAGS_KNOWN: u8 = FLAG_GPU | FLAG_IN_ARCHIVE;

const _: () = {
    assert!(PART_DATA_SECTORS % CHUNK_SECTORS == 0);
    let tail = MAX_TOC_SIZE as u64 + MAX_NAMES_SIZE as u64;
    let data = PART_DATA_SECTORS as u64 * SECTOR as u64;
    assert!(HEADER_SIZE as u64 + data + tail <= PART_LIMIT);
};

/// What a file holds after conversion. Zero is never valid. Numbers are part of the format: add, don't reuse.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
#[repr(transparent)]
pub struct Kind(pub u16);

macro_rules! kinds {
    ($($(#[$doc:meta])* $name:ident = $value:literal, $text:literal;)*) => {
        impl Kind {
            $($(#[$doc])* pub const $name: Kind = Kind($value);)*

            /// Short name for listings.
            pub fn name(self) -> Option<&'static str> {
                match self.0 {
                    $($value => Some($text),)*
                    _ => None,
                }
            }
        }
    };
}

kinds! {
    /// Bytes with no known meaning. Test packs only.
    RAW = 1, "raw";
    /// File list of one source archive.
    ARCHIVE = 2, "archive";
    TABLE = 3, "table";
    TEXTURE = 4, "texture";
    MODEL = 5, "model";
    ANIMATION = 6, "animation";
    COLLISION = 7, "collision";
    PARTICLES = 8, "particles";
    TEXT = 9, "text";
    LAYOUT = 10, "layout";
    FONT = 11, "font";
    CAMERA = 12, "camera";
    MOVIE = 13, "movie";
    SOUND_BANK = 14, "sound-bank";
    SEQUENCE = 15, "sequence";
    STREAM = 16, "stream";
    /// Extracted from `main.dol`.
    PROGRAM_DATA = 17, "program-data";
}

/// First 4 KiB of every part. All parts hold the same values except `part_index` and `header_sha1`.
#[derive(Clone, Debug, PartialEq, Eq)]
#[repr(C)]
pub struct PartHeader {
    pub magic: [u8; 8],
    pub format_version: u32,
    pub part_index: u32,
    pub part_count: u32,
    /// Data sectors in every part but the last. A multiple of [`CHUNK_SECTORS`].
    pub part_data_sectors: u32,
    /// Data sectors in the whole pack.
    pub data_sectors: u32,
    pub toc_size: u32,
    pub names_size: u32,
    /// SHA-1 of the table of contents: the root hash.
    pub root_sha1: Digest,
    /// ASCII, zero padded. For messages only; the root hash doesn't cover it.
    pub tool_version: [u8; 16],
    pub disc_id: [u8; 8],
    pub reserved: [u8; HEADER_HASHED - 80],
    /// SHA-1 of everything above.
    pub header_sha1: Digest,
}

/// Start of the table of contents.
#[derive(Clone, Debug, PartialEq, Eq)]
#[repr(C)]
pub struct TocHead {
    pub format_version: u32,
    pub file_count: u32,
    pub scene_count: u32,
    pub chunk_count: u32,
    pub data_sectors: u32,
    pub names_size: u32,
    pub disc_id: [u8; 8],
    pub names_sha1: Digest,
    /// Files with [`FLAG_IN_ARCHIVE`], so the console knows the size of its table before it reads the entries.
    pub in_archive_count: u32,
    pub reserved: [u8; 8],
}

/// One file. The table is sorted by `path_hash`, with no two equal.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(C)]
pub struct FileEntry {
    pub path_hash: u64,
    /// From the start of the data, in sectors.
    pub first_sector: u32,
    /// Bytes in the pack, without padding.
    pub stored_size: u32,
    /// Bytes once loaded. Equal to `stored_size` when not compressed.
    pub loaded_size: u32,
    pub kind: Kind,
    pub flags: u8,
    pub compression: u8,
}

/// One scene's files, next to each other in the data. Sorted by `scene`.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(C)]
pub struct SceneEntry {
    pub scene: u32,
    pub first_sector: u32,
    pub sector_count: u32,
    pub file_count: u32,
}

pub const TOC_HEAD_SIZE: usize = 64;
pub const FILE_ENTRY_SIZE: usize = 24;
pub const SCENE_ENTRY_SIZE: usize = 16;

const _: () = {
    assert!(size_of::<PartHeader>() == HEADER_SIZE);
    assert!(offset_of!(PartHeader, format_version) == 0x08);
    assert!(offset_of!(PartHeader, part_index) == 0x0C);
    assert!(offset_of!(PartHeader, part_count) == 0x10);
    assert!(offset_of!(PartHeader, part_data_sectors) == 0x14);
    assert!(offset_of!(PartHeader, data_sectors) == 0x18);
    assert!(offset_of!(PartHeader, toc_size) == 0x1C);
    assert!(offset_of!(PartHeader, names_size) == 0x20);
    assert!(offset_of!(PartHeader, root_sha1) == 0x24);
    assert!(offset_of!(PartHeader, tool_version) == 0x38);
    assert!(offset_of!(PartHeader, disc_id) == 0x48);
    assert!(offset_of!(PartHeader, reserved) == 0x50);
    assert!(offset_of!(PartHeader, header_sha1) == 0xFEC);

    assert!(size_of::<TocHead>() == TOC_HEAD_SIZE);
    assert!(offset_of!(TocHead, disc_id) == 0x18);
    assert!(offset_of!(TocHead, names_sha1) == 0x20);
    assert!(offset_of!(TocHead, in_archive_count) == 0x34);
    assert!(offset_of!(TocHead, reserved) == 0x38);

    assert!(size_of::<FileEntry>() == FILE_ENTRY_SIZE);
    assert!(offset_of!(FileEntry, first_sector) == 0x08);
    assert!(offset_of!(FileEntry, stored_size) == 0x0C);
    assert!(offset_of!(FileEntry, loaded_size) == 0x10);
    assert!(offset_of!(FileEntry, kind) == 0x14);
    assert!(offset_of!(FileEntry, flags) == 0x16);
    assert!(offset_of!(FileEntry, compression) == 0x17);

    assert!(size_of::<SceneEntry>() == SCENE_ENTRY_SIZE);
};

impl PartHeader {
    /// Encodes with a fresh `header_sha1`; the field's own value is ignored.
    pub fn encode(&self) -> Vec<u8> {
        let mut b = Vec::with_capacity(HEADER_SIZE);
        b.extend(self.magic);
        for v in [
            self.format_version,
            self.part_index,
            self.part_count,
            self.part_data_sectors,
            self.data_sectors,
            self.toc_size,
            self.names_size,
        ] {
            b.extend(v.to_le_bytes());
        }
        b.extend(self.root_sha1);
        b.extend(self.tool_version);
        b.extend(self.disc_id);
        b.extend(self.reserved);
        let hash = sha1(&b);
        b.extend(hash);
        b
    }

    pub fn decode(b: &[u8; HEADER_SIZE]) -> Self {
        PartHeader {
            magic: bytes(b, 0),
            format_version: le32(b, 0x08),
            part_index: le32(b, 0x0C),
            part_count: le32(b, 0x10),
            part_data_sectors: le32(b, 0x14),
            data_sectors: le32(b, 0x18),
            toc_size: le32(b, 0x1C),
            names_size: le32(b, 0x20),
            root_sha1: bytes(b, 0x24),
            tool_version: bytes(b, 0x38),
            disc_id: bytes(b, 0x48),
            reserved: bytes(b, 0x50),
            header_sha1: bytes(b, 0xFEC),
        }
    }
}

impl TocHead {
    pub fn encode(&self) -> [u8; TOC_HEAD_SIZE] {
        let mut b = [0; TOC_HEAD_SIZE];
        for (o, v) in b.chunks_exact_mut(4).zip([
            self.format_version,
            self.file_count,
            self.scene_count,
            self.chunk_count,
            self.data_sectors,
            self.names_size,
        ]) {
            o.copy_from_slice(&v.to_le_bytes());
        }
        b[0x18..0x20].copy_from_slice(&self.disc_id);
        b[0x20..0x34].copy_from_slice(&self.names_sha1);
        b[0x34..0x38].copy_from_slice(&self.in_archive_count.to_le_bytes());
        b[0x38..].copy_from_slice(&self.reserved);
        b
    }

    pub fn decode(b: &[u8; TOC_HEAD_SIZE]) -> Self {
        TocHead {
            format_version: le32(b, 0x00),
            file_count: le32(b, 0x04),
            scene_count: le32(b, 0x08),
            chunk_count: le32(b, 0x0C),
            data_sectors: le32(b, 0x10),
            names_size: le32(b, 0x14),
            disc_id: bytes(b, 0x18),
            names_sha1: bytes(b, 0x20),
            in_archive_count: le32(b, 0x34),
            reserved: bytes(b, 0x38),
        }
    }

    /// Size of the whole table with these counts.
    pub fn toc_size(&self) -> u64 {
        TOC_HEAD_SIZE as u64
            + self.file_count as u64 * FILE_ENTRY_SIZE as u64
            + self.scene_count as u64 * SCENE_ENTRY_SIZE as u64
            + self.chunk_count as u64 * DIGEST_SIZE as u64
    }
}

impl FileEntry {
    pub fn encode(&self) -> [u8; FILE_ENTRY_SIZE] {
        let mut b = [0; FILE_ENTRY_SIZE];
        b[0x00..0x08].copy_from_slice(&self.path_hash.to_le_bytes());
        b[0x08..0x0C].copy_from_slice(&self.first_sector.to_le_bytes());
        b[0x0C..0x10].copy_from_slice(&self.stored_size.to_le_bytes());
        b[0x10..0x14].copy_from_slice(&self.loaded_size.to_le_bytes());
        b[0x14..0x16].copy_from_slice(&self.kind.0.to_le_bytes());
        b[0x16] = self.flags;
        b[0x17] = self.compression;
        b
    }

    /// `b` must hold at least [`FILE_ENTRY_SIZE`] bytes.
    pub fn decode(b: &[u8]) -> Self {
        FileEntry {
            path_hash: u64::from_le_bytes(bytes(b, 0)),
            first_sector: le32(b, 0x08),
            stored_size: le32(b, 0x0C),
            loaded_size: le32(b, 0x10),
            kind: Kind(u16::from_le_bytes(bytes(b, 0x14))),
            flags: b[0x16],
            compression: b[0x17],
        }
    }

    pub fn sector_count(&self) -> u32 {
        self.stored_size.div_ceil(SECTOR)
    }

    /// First byte in the data.
    pub fn offset(&self) -> u64 {
        self.first_sector as u64 * SECTOR as u64
    }
}

impl SceneEntry {
    pub fn encode(&self) -> [u8; SCENE_ENTRY_SIZE] {
        let mut b = [0; SCENE_ENTRY_SIZE];
        for (o, v) in b.chunks_exact_mut(4).zip([
            self.scene,
            self.first_sector,
            self.sector_count,
            self.file_count,
        ]) {
            o.copy_from_slice(&v.to_le_bytes());
        }
        b
    }

    /// `b` must hold at least [`SCENE_ENTRY_SIZE`] bytes.
    pub fn decode(b: &[u8]) -> Self {
        SceneEntry {
            scene: le32(b, 0),
            first_sector: le32(b, 4),
            sector_count: le32(b, 8),
            file_count: le32(b, 12),
        }
    }
}

/// Where a pack's pieces are, worked out from the sizes in a header the caller has checked.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Layout {
    pub part_data_sectors: u32,
    pub data_sectors: u32,
    pub toc_size: u32,
    pub names_size: u32,
}

impl Layout {
    pub fn part_count(&self) -> u32 {
        self.data_sectors.div_ceil(self.part_data_sectors).max(1)
    }

    pub fn chunk_count(&self) -> u32 {
        self.data_sectors.div_ceil(CHUNK_SECTORS)
    }

    fn part_data_bytes(&self) -> u64 {
        self.part_data_sectors as u64 * SECTOR as u64
    }

    pub fn data_bytes(&self) -> u64 {
        self.data_sectors as u64 * SECTOR as u64
    }

    /// Part and offset in that part of a byte of data.
    pub fn locate(&self, data_offset: u64) -> (u32, u64) {
        let per_part = self.part_data_bytes();
        (
            (data_offset / per_part) as u32,
            HEADER_SIZE as u64 + data_offset % per_part,
        )
    }

    /// Offset of the table of contents in the last part.
    pub fn toc_offset(&self) -> u64 {
        let before = (self.part_count() as u64 - 1) * self.part_data_bytes();
        HEADER_SIZE as u64 + self.data_bytes() - before
    }

    /// Offset of the names in the last part.
    pub fn names_offset(&self) -> u64 {
        self.toc_offset() + pad_to_sector(self.toc_size as u64)
    }

    /// Exact file size of a part.
    pub fn part_size(&self, part: u32) -> u64 {
        if part + 1 < self.part_count() {
            HEADER_SIZE as u64 + self.part_data_bytes()
        } else {
            self.names_offset() + pad_to_sector(self.names_size as u64)
        }
    }
}

pub fn pad_to_sector(bytes: u64) -> u64 {
    bytes.next_multiple_of(SECTOR as u64)
}

/// `GALAXY.GXP`, `GALAXY.001`, `GALAXY.002`...
pub fn part_extension(part: u32) -> String {
    if part == 0 {
        "GXP".into()
    } else {
        format!("{part:03}")
    }
}

/// 64-bit FNV-1a of the path, with ASCII letters lowercased.
pub fn path_hash(path: &str) -> u64 {
    path.bytes().fold(0xcbf2_9ce4_8422_2325, |h, b| {
        (h ^ b.to_ascii_lowercase() as u64).wrapping_mul(0x0000_0100_0000_01b3)
    })
}

/// The console keeps this much of a path's hash (docs/prep-tool.md, "Memory"), so it must be enough to tell files apart.
pub fn console_hash(path_hash: u64) -> u64 {
    path_hash >> 16
}

/// The one accepted spelling of a path: printable ASCII in lowercase, `/` between names, none of them empty, `.`
/// or `..`. Returns `None` for anything else.
pub fn canonical_path(path: &str) -> Option<String> {
    let ok = path.len() <= MAX_PATH
        && path
            .bytes()
            .all(|b| (0x20..0x7F).contains(&b) && b != b'\\')
        && path.split('/').all(|n| !matches!(n, "" | "." | ".."));
    ok.then(|| path.to_ascii_lowercase())
}

/// Callers check lengths first; every offset here is a constant inside a fixed-size struct.
fn bytes<const N: usize>(b: &[u8], at: usize) -> [u8; N] {
    let mut out = [0; N];
    out.copy_from_slice(&b[at..at + N]);
    out
}

fn le32(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(bytes(b, at))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fnv_vectors() {
        assert_eq!(path_hash(""), 0xcbf29ce484222325);
        assert_eq!(path_hash("a"), 0xaf63dc4c8601ec8c);
        assert_eq!(path_hash("foobar"), 0x85944171f73967e8);
        assert_eq!(path_hash("FooBar"), path_hash("foobar"));
    }

    #[test]
    fn paths() {
        assert_eq!(canonical_path("A/b C.arc").as_deref(), Some("a/b c.arc"));
        for bad in [
            "", "/a", "a/", "a//b", "./a", "a/../b", "a\\b", "a\n", "a\0", "é",
        ] {
            assert_eq!(canonical_path(bad), None, "{bad:?}");
        }
        assert_eq!(canonical_path(&"a".repeat(MAX_PATH + 1)), None);
    }

    #[test]
    fn default_split() {
        let l = Layout {
            part_data_sectors: PART_DATA_SECTORS,
            data_sectors: PART_DATA_SECTORS,
            toc_size: MAX_TOC_SIZE,
            names_size: MAX_NAMES_SIZE,
        };
        assert_eq!(l.part_count(), 1);
        assert!(l.part_size(0) <= PART_LIMIT);
        let l = Layout {
            data_sectors: PART_DATA_SECTORS + 1,
            ..l
        };
        assert_eq!(l.part_count(), 2);
        assert_eq!(l.locate(l.data_bytes() - 2048), (1, 4096));
        assert_eq!(l.toc_offset(), 4096 + 2048);
    }
}
