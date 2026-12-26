//! A disc image as one address space, whatever file it is in, and the game partition inside it.

use std::ops::Range;

use super::crypt::{
    group_hash, hash_group, open_sector, Key, SectorFault, SectorKey, GROUP_DATA, GROUP_SECTORS,
    H3_SIZE, HASHES, SECTOR, SECTOR_DATA,
};
use super::source::{be16, be32, be32x4, ReadAt, Source};
use super::wia::Wia;
use super::{DiscError, Format};
use crate::pack::sha1::sha1;

/// Sectors on a two-layer disc. WBFS sizes its tables for it, whatever is on the disc.
const MOST_SECTORS: u64 = 143_432 * 2;

pub(super) struct Image {
    pub source: Source,
    pub format: Format,
    container: Container,
}

enum Container {
    Plain,
    /// The disc in blocks of `1 << shift` bytes. Holds each block's place in the file; 0 means it was left out.
    Wbfs {
        shift: u32,
        blocks: Vec<u16>,
    },
    Wia(Box<Wia>),
}

/// Files people are likely to have that aren't one of ours.
const OTHERS: [(&[u8], &str); 8] = [
    (b"\x01\xC0\x0B\xB1", "GCZ"),
    (b"CISO", "CISO"),
    (b"\x00\x00\x00\x20Is", "WAD"),
    (b"\xAE\x0F\x38\xA2", "TGC"),
    (b"PK\x03\x04", "archive"),
    (b"Rar!", "archive"),
    (b"7z\xBC\xAF", "archive"),
    (b"\x1F\x8B", "archive"),
];

impl Image {
    pub fn open(inner: Box<dyn ReadAt>) -> Result<Self, DiscError> {
        let mut source = Source::new(inner)?;
        let mut magic = [0; 8];
        let n = source.size().min(8) as usize;
        source.read(0, &mut magic[..n])?;
        if let Some((_, name)) = OTHERS.iter().find(|(m, _)| magic.starts_with(m)) {
            return Err(DiscError::OtherFormat(name));
        }
        let (format, container) = match &magic[..4] {
            b"RVZ\x01" => (
                Format::Rvz,
                Container::Wia(Box::new(Wia::open(&mut source)?)),
            ),
            b"WIA\x01" => (
                Format::Wia,
                Container::Wia(Box::new(Wia::open(&mut source)?)),
            ),
            b"WBFS" => (Format::Wbfs, open_wbfs(&mut source)?),
            _ => (Format::Iso, Container::Plain),
        };
        Ok(Image {
            source,
            format,
            container,
        })
    }

    /// Reads the disc as it is on the disc, still encrypted where it was. RVZ and WIA only have what isn't.
    pub fn read(&mut self, offset: u64, buf: &mut [u8]) -> Result<(), DiscError> {
        match &mut self.container {
            Container::Plain => self.source.read(offset, buf),
            Container::Wia(wia) => wia.read_raw(&mut self.source, offset, buf),
            Container::Wbfs { shift, blocks } => {
                let mut offset = offset;
                let mut rest = buf;
                while !rest.is_empty() {
                    let inside = offset & ((1 << *shift) - 1);
                    let n = (rest.len() as u64).min((1 << *shift) - inside) as usize;
                    let (now, later) = rest.split_at_mut(n);
                    let block = usize::try_from(offset >> *shift).ok();
                    match block.and_then(|b| blocks.get(b)) {
                        None => return Err(DiscError::damaged("disc header")),
                        Some(0) => now.fill(0),
                        Some(b) => self.source.read(((*b as u64) << *shift) + inside, now)?,
                    }
                    offset += n as u64;
                    rest = later;
                }
                Ok(())
            }
        }
    }

    fn vec(&mut self, offset: u64, len: usize) -> Result<Vec<u8>, DiscError> {
        let mut v = vec![0; len];
        self.read(offset, &mut v)?;
        Ok(v)
    }

    /// The size of the disc, where the file says it.
    pub fn disc_size(&self) -> Option<u64> {
        match &self.container {
            Container::Plain => Some(self.source.size()),
            Container::Wbfs { .. } => None,
            Container::Wia(wia) => Some(wia.image_size),
        }
    }

    /// Whether the file leaves out any of this stretch of disc.
    pub fn leaves_out(&self, range: &Range<u64>) -> bool {
        match &self.container {
            Container::Wbfs { shift, blocks } => blocks.iter().enumerate().any(|(i, b)| {
                let start = (i as u64) << *shift;
                *b == 0 && start < range.end && start + (1 << *shift) > range.start
            }),
            _ => false,
        }
    }
}

fn open_wbfs(source: &mut Source) -> Result<Container, DiscError> {
    let damaged = || DiscError::damaged("file header");
    let head = source.vec(0, 0x200)?;
    let (sector, shift) = (head[8] as u32, head[9] as u32);
    if !(9..=16).contains(&sector) || !(15..=30).contains(&shift) {
        return Err(damaged());
    }
    // One byte per disc the file can hold. Files have one, whole drives had more: the first is taken.
    let slots = source.vec(0xC, (1 << sector) - 0xC)?;
    let slot = slots.iter().position(|s| *s != 0).ok_or_else(damaged)?;
    let count = (MOST_SECTORS >> (shift - 15)) as usize;
    let info_size = (0x100 + count as u64 * 2).next_multiple_of(1 << sector);
    let info = source.vec((1 << sector) + slot as u64 * info_size + 0x100, count * 2)?;
    let blocks: Vec<u16> = info.chunks_exact(2).map(|b| be16(b, 0)).collect();
    let last = blocks.iter().max().map_or(0, |b| *b as u64);
    if last == 0 {
        return Err(damaged());
    }
    // The last block may be cut to what is used of it, but it has to be there.
    if last << shift >= source.size() {
        return Err(DiscError::Truncated);
    }
    Ok(Container::Wbfs { shift, blocks })
}

/// The partition the game is in, read as if it were neither encrypted nor hashed.
pub(super) struct Partition {
    /// Where its sectors are on the disc.
    pub sectors: Range<u64>,
    /// Bytes of data, hashes not counted.
    pub size: u64,
    h3: Vec<u8>,
    access: Access,
    /// The last sector or group read, as data.
    cache: Vec<u8>,
    cached: Option<u64>,
    /// Set when some of the data read so far couldn't be checked against the disc's own hashes.
    pub unproven: bool,
}

enum Access {
    /// Sector by sector.
    Encrypted(Box<SectorKey>),
    /// Group by group, because the hashes have to be worked out again. Holds the partition's number in the file.
    Wia(usize),
}

impl Partition {
    pub fn open(image: &mut Image, key: Option<&Key>) -> Result<Self, DiscError> {
        let damaged = || DiscError::damaged("partition header");
        let start = find_game(image)?;
        let head = image.vec(start, 0x2C0)?;
        let data = start + be32x4(&head, 0x2B8);

        let (access, size) = if let Container::Wia(wia) = &image.container {
            let (part, size) = wia.part_at(data).ok_or_else(damaged)?;
            (Access::Wia(part), size)
        } else {
            let mut plain = [0; 2];
            image.read(0x60, &mut plain)?;
            if plain != [0, 0] {
                return Err(DiscError::UnusualDisc(
                    "isn't encrypted the way a real disc is",
                ));
            }
            let key = key.ok_or(DiscError::NeedsKey(image.format))?;
            let (mut locked, mut title) = ([0; 16], [0; 8]);
            locked.copy_from_slice(&head[0x1BF..0x1CF]);
            title.copy_from_slice(&head[0x1DC..0x1E4]);
            let sectors = be32x4(&head, 0x2BC) / SECTOR as u64;
            let access = Access::Encrypted(Box::new(key.open_ticket(&locked, &title)));
            (access, sectors * SECTOR_DATA as u64)
        };

        let tmd_size = be32(&head, 0x2A4) as usize;
        if !(0x208..=0x10000).contains(&tmd_size) {
            return Err(damaged());
        }
        let tmd = image.vec(start + be32x4(&head, 0x2A8), 0x208)?;
        let h3 = image.vec(start + be32x4(&head, 0x2B4), H3_SIZE)?;
        if sha1(&h3) != tmd[0x1F4..0x208] {
            return Err(damaged());
        }
        let span = size / SECTOR_DATA as u64 * SECTOR as u64;
        let mut partition = Partition {
            sectors: data..data.checked_add(span).ok_or_else(damaged)?,
            size,
            h3,
            access,
            cache: Vec::new(),
            cached: None,
            unproven: false,
        };
        // Tells a wrong key from a damaged disc before anything else is read.
        partition.read(image, 0, &mut [0])?;
        Ok(partition)
    }

    pub fn read(
        &mut self,
        image: &mut Image,
        mut offset: u64,
        mut buf: &mut [u8],
    ) -> Result<(), DiscError> {
        let end = offset.checked_add(buf.len() as u64);
        if end.is_none_or(|end| end > self.size) {
            return Err(DiscError::damaged("game data"));
        }
        let unit = match self.access {
            Access::Encrypted(_) => SECTOR_DATA as u64,
            Access::Wia(_) => GROUP_DATA as u64,
        };
        while !buf.is_empty() {
            let index = offset / unit;
            if self.cached != Some(index) {
                self.cached = None;
                self.load(image, index)?;
                self.cached = Some(index);
            }
            let from = (offset % unit) as usize;
            let n = buf.len().min(unit as usize - from);
            let (now, later) = buf.split_at_mut(n);
            // An encrypted sector keeps its hashes in front.
            let from = from + self.cache.len() - unit as usize;
            now.copy_from_slice(&self.cache[from..from + n]);
            offset += n as u64;
            buf = later;
        }
        Ok(())
    }

    fn load(&mut self, image: &mut Image, index: u64) -> Result<(), DiscError> {
        let game_data = || "game data".to_string();
        match &self.access {
            Access::Encrypted(key) => {
                self.cache.resize(HASHES + SECTOR_DATA, 0);
                image.read(self.sectors.start + index * SECTOR as u64, &mut self.cache)?;
                let sector = self.cache.as_mut_slice().try_into();
                let sector = sector.map_err(|_| DiscError::Damaged(game_data()))?;
                open_sector(key, sector, index, &self.h3).map_err(|fault| match fault {
                    SectorFault::Wiped => DiscError::Wiped(game_data()),
                    SectorFault::Unreadable if index == 0 => DiscError::WrongKey,
                    _ => DiscError::Damaged(game_data()),
                })
            }
            Access::Wia(part) => {
                let Container::Wia(wia) = &mut image.container else {
                    return Err(DiscError::Damaged(game_data()));
                };
                if self.cache.is_empty() {
                    self.cache = vec![0; GROUP_DATA];
                }
                let exceptions =
                    wia.read_group(&mut image.source, *part, index, &mut self.cache)?;
                if group_hash(&self.h3, index) == Some(hash_group(&self.cache)) {
                    return Ok(());
                }
                // Expected when unused space was erased before converting; damage doesn't add exceptions.
                if !exceptions {
                    return Err(DiscError::Damaged(game_data()));
                }
                self.unproven = true;
                Ok(())
            }
        }
    }

    /// Fails if the image ends before the partition's byte `end`.
    pub fn check_present(&self, image: &Image, end: u64) -> Result<(), DiscError> {
        let sectors = end.div_ceil(SECTOR_DATA as u64) * SECTOR as u64;
        match image.container {
            Container::Plain if self.sectors.start + sectors > image.source.size() => {
                Err(DiscError::Truncated)
            }
            _ => Ok(()),
        }
    }
}

const _: () = assert!(GROUP_DATA == GROUP_SECTORS * SECTOR_DATA);

/// Disc offset of the first partition of the kind games are in.
fn find_game(image: &mut Image) -> Result<u64, DiscError> {
    let groups = image.vec(0x4_0000, 32)?;
    for g in groups.chunks_exact(8) {
        let count = be32(g, 0);
        if count > 64 {
            return Err(DiscError::damaged("partition table"));
        }
        if count == 0 {
            continue;
        }
        let entries = image.vec(be32x4(g, 4), count as usize * 8)?;
        if let Some(e) = entries.chunks_exact(8).find(|e| be32(e, 4) == 0) {
            return Ok(be32x4(e, 0));
        }
    }
    Err(DiscError::UnusualDisc("has no game on it"))
}
