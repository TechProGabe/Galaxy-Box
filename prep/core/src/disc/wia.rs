//! RVZ and WIA files, written from the format description in Dolphin's `docs/WiaAndRvz.md`.
//!
//! Both keep a partition's data decrypted and without its hashes, so no key is needed. The disc is cut into chunks, each
//! compressed on its own; the group table says where each one is.

use super::codec::{decode, Method, Piece};
use super::crypt::{GROUP_DATA, SECTOR, SECTOR_DATA};
use super::source::{be32, be32x4, be64, Source};
use super::DiscError;
use crate::pack::sha1::sha1;

const HEAD: usize = 0x48;
/// Up to and including the compression settings.
const DISC: usize = 0xDC;
const GROUP_SPAN: u32 = 0x20_0000;
/// `wit` makes chunks of 40 MiB at its highest settings. The limit keeps the tool inside a browser's memory.
const MAX_CHUNK: u32 = 64 << 20;
/// Twice the size of a two-layer disc in the smallest chunks.
const MAX_GROUPS: usize = 1 << 19;
const MAX_REGIONS: usize = 1 << 12;
/// The newest format this was written from, for WIA and RVZ alike.
const NEWEST: u32 = 0x0100_0000;

pub(super) struct Wia {
    pub image_size: u64,
    method: Method,
    rvz: bool,
    chunk: u32,
    /// The disc's first bytes, which are kept in the header.
    start: [u8; 0x80],
    parts: Vec<Part>,
    raws: Vec<Region>,
    groups: Vec<Group>,
    /// The last chunk unpacked, and what it was.
    chunk_data: Vec<u8>,
    chunk_id: Option<(usize, u64, bool)>,
    chunk_exceptions: bool,
}

/// A stretch of disc and the chunks that hold it. For game data `start` and `size` don't count the hashes, and start
/// at the partition's data.
#[derive(Clone, Copy)]
struct Region {
    start: u64,
    size: u64,
    first_group: usize,
}

pub(super) struct Part {
    first_sector: u32,
    regions: [Region; 2],
}

struct Group {
    offset: u64,
    /// As stored, with the flag RVZ keeps in the top bit.
    size: u32,
    packed: bool,
}

impl Wia {
    pub fn open(source: &mut Source) -> Result<Self, DiscError> {
        let damaged = || DiscError::damaged("file header");
        let head = source.vec(0, HEAD)?;
        if sha1(&head[..HEAD - 20]) != head[HEAD - 20..] {
            return Err(damaged());
        }
        let rvz = head.starts_with(b"RVZ");
        let compatible = be32(&head, 8);
        if compatible > NEWEST {
            return Err(DiscError::UnsupportedVersion(compatible));
        }
        if source.size() < be64(&head, 0x2C) {
            return Err(DiscError::Truncated);
        }
        let disc_size = be32(&head, 0xC) as usize;
        if !(DISC - 7..=0x1000).contains(&disc_size) {
            return Err(damaged());
        }
        let mut disc = source.vec(HEAD as u64, disc_size)?;
        if sha1(&disc) != head[0x10..0x24] {
            return Err(damaged());
        }
        // A writer may leave out settings bytes it doesn't use.
        disc.resize(disc.len().max(DISC), 0);

        let method = Method::from_header(be32(&disc, 4), rvz, &disc[0xD4..DISC])?;
        let chunk = be32(&disc, 0xC);
        let small = rvz && chunk.is_power_of_two() && (0x8000..GROUP_SPAN).contains(&chunk);
        let large = chunk > 0 && chunk % GROUP_SPAN == 0 && chunk <= MAX_CHUNK;
        if !small && !large {
            return Err(damaged());
        }
        let mut start = [0; 0x80];
        start.copy_from_slice(&disc[0x10..0x90]);

        let mut wia = Wia {
            image_size: be64(&head, 0x24),
            method,
            rvz,
            chunk,
            start,
            parts: Vec::new(),
            raws: Vec::new(),
            groups: Vec::new(),
            chunk_data: Vec::new(),
            chunk_id: None,
            chunk_exceptions: false,
        };
        wia.read_groups(source, &disc)?;
        wia.read_raws(source, &disc)?;
        wia.read_parts(source, &disc)?;
        Ok(wia)
    }

    fn table(
        &self,
        source: &mut Source,
        offset: u64,
        stored: u32,
        size: usize,
    ) -> Result<Vec<u8>, DiscError> {
        let mut table = vec![0; size];
        if size > 0 {
            let piece = Piece {
                method: self.method,
                offset,
                len: stored as u64,
                exception_lists: 0,
                packed: None,
            };
            decode(source, &piece, &mut table, "file header")?;
        }
        Ok(table)
    }

    fn read_groups(&mut self, source: &mut Source, disc: &[u8]) -> Result<(), DiscError> {
        let entry = if self.rvz { 12 } else { 8 };
        let count = count(be32(disc, 0xC4), MAX_GROUPS)?;
        let table = self.table(source, be64(disc, 0xC8), be32(disc, 0xD0), count * entry)?;
        self.groups = table
            .chunks_exact(entry)
            .map(|g| Group {
                offset: be32x4(g, 0),
                size: be32(g, 4),
                packed: self.rvz && be32(g, 8) != 0,
            })
            .collect();
        Ok(())
    }

    fn read_raws(&mut self, source: &mut Source, disc: &[u8]) -> Result<(), DiscError> {
        let count = count(be32(disc, 0xB4), MAX_REGIONS)?;
        let table = self.table(source, be64(disc, 0xB8), be32(disc, 0xC0), count * 24)?;
        for r in table.chunks_exact(24) {
            // The first region claims to start after the bytes in the header, but its chunks don't leave them out.
            let start = be64(r, 0) / SECTOR as u64 * SECTOR as u64;
            let end = be64(r, 0).checked_add(be64(r, 8));
            let size = end.map(|end| end - start).ok_or_else(bad_table)?;
            let region = self.region(start, size, self.chunk as u64, be32(r, 16), be32(r, 20))?;
            self.raws.push(region);
        }
        Ok(())
    }

    fn read_parts(&mut self, source: &mut Source, disc: &[u8]) -> Result<(), DiscError> {
        let count = count(be32(disc, 0x90), MAX_REGIONS)?;
        let size = be32(disc, 0x94) as usize;
        if count == 0 {
            return Ok(());
        }
        if size == 0 || size > 0x1000 {
            return Err(bad_table());
        }
        let table = source.vec(be64(disc, 0x98), count * size)?;
        if sha1(&table) != disc[0xA0..0xB4] {
            return Err(bad_table());
        }
        for entry in table.chunks_exact(size) {
            let mut p = entry.to_vec();
            p.resize(p.len().max(0x30), 0);
            // The key at the start is only for making an encrypted image again.
            let first_sector = be32(&p, 0x10);
            let mut regions = [Region {
                start: 0,
                size: 0,
                first_group: 0,
            }; 2];
            for (region, p) in regions.iter_mut().zip(p[0x10..0x30].chunks_exact(16)) {
                let sectors = be32(p, 4) as u64;
                if sectors == 0 {
                    continue;
                }
                let skipped = be32(p, 0).checked_sub(first_sector).ok_or_else(bad_table)?;
                let data = SECTOR_DATA as u64;
                let chunk = self.chunk as u64 / SECTOR as u64 * data;
                *region = self.region(
                    skipped as u64 * data,
                    sectors * data,
                    chunk,
                    be32(p, 8),
                    be32(p, 12),
                )?;
            }
            self.parts.push(Part {
                first_sector,
                regions,
            });
        }
        Ok(())
    }

    fn region(
        &self,
        start: u64,
        size: u64,
        chunk: u64,
        first_group: u32,
        groups: u32,
    ) -> Result<Region, DiscError> {
        let first_group = first_group as usize;
        let end = first_group.checked_add(groups as usize);
        if size.div_ceil(chunk) > groups as u64 || end.is_none_or(|end| end > self.groups.len()) {
            return Err(bad_table());
        }
        Ok(Region {
            start,
            size,
            first_group,
        })
    }

    /// Disc data outside partitions, which also covers a partition's ticket and other headers.
    pub fn read_raw(
        &mut self,
        source: &mut Source,
        mut offset: u64,
        mut buf: &mut [u8],
    ) -> Result<(), DiscError> {
        while !buf.is_empty() {
            let n = if let Some(start) = self.start.get(offset as usize..).filter(|s| !s.is_empty())
            {
                let n = buf.len().min(start.len());
                buf[..n].copy_from_slice(&start[..n]);
                n
            } else {
                let region =
                    find(&self.raws, offset).ok_or_else(|| DiscError::damaged("disc header"))?;
                self.read_chunk(source, region, false, offset, buf, "disc header")?
            };
            offset += n as u64;
            buf = &mut buf[n..];
        }
        Ok(())
    }

    /// The partition whose data starts at this disc offset, and how many bytes of it there are without hashes.
    pub fn part_at(&self, disc_offset: u64) -> Option<(usize, u64)> {
        let i = self
            .parts
            .iter()
            .position(|p| p.first_sector as u64 * SECTOR as u64 == disc_offset)?;
        let size = self.parts[i]
            .regions
            .iter()
            .map(|r| r.start + r.size)
            .max()?;
        Some((i, size))
    }

    /// One group of 2 MiB, hashes left out. What lies past the partition's end is zero. Returns whether the file says
    /// that some of the group's hashes aren't what its data gives.
    pub fn read_group(
        &mut self,
        source: &mut Source,
        part: usize,
        group: u64,
        out: &mut [u8],
    ) -> Result<bool, DiscError> {
        let regions = self.parts[part].regions;
        let end = regions.iter().map(|r| r.start + r.size).max().unwrap_or(0);
        let mut offset = group * GROUP_DATA as u64;
        let mut rest = out;
        let mut exceptions = false;
        while !rest.is_empty() && offset < end {
            let region = find(&regions, offset).ok_or_else(|| DiscError::damaged("game data"))?;
            let n = self.read_chunk(source, region, true, offset, rest, "game data")?;
            exceptions |= self.chunk_exceptions;
            offset += n as u64;
            rest = &mut rest[n..];
        }
        rest.fill(0);
        Ok(exceptions)
    }

    /// Copies what one chunk has of `offset..`. Returns how much that was, at least 1.
    fn read_chunk(
        &mut self,
        source: &mut Source,
        region: Region,
        game: bool,
        offset: u64,
        buf: &mut [u8],
        what: &str,
    ) -> Result<usize, DiscError> {
        let chunk = match game {
            true => self.chunk as u64 / SECTOR as u64 * SECTOR_DATA as u64,
            false => self.chunk as u64,
        };
        let inside = offset - region.start;
        let index = (inside / chunk) as usize;
        let chunk_start = region.start + index as u64 * chunk;
        let size = chunk.min(region.start + region.size - chunk_start) as usize;
        let id = (region.first_group + index, chunk_start, game);
        if self.chunk_id != Some(id) || self.chunk_data.len() != size {
            self.chunk_id = None;
            self.chunk_data.resize(size, 0);
            let g = &self.groups[id.0];
            let (method, stored) = match self.rvz {
                true if g.size >> 31 == 0 => (Method::None, g.size),
                true => (self.method, g.size & 0x7FFF_FFFF),
                false => (self.method, g.size),
            };
            self.chunk_exceptions = false;
            if stored == 0 {
                self.chunk_data.fill(0);
            } else {
                let lists = (self.chunk / GROUP_SPAN).max(1) as usize;
                let piece = Piece {
                    method,
                    offset: g.offset,
                    len: stored as u64,
                    exception_lists: if game { lists } else { 0 },
                    packed: g.packed.then_some(chunk_start),
                };
                self.chunk_exceptions = decode(source, &piece, &mut self.chunk_data, what)?;
            }
            self.chunk_id = Some(id);
        }
        let from = (offset - chunk_start) as usize;
        let n = buf.len().min(size - from);
        buf[..n].copy_from_slice(&self.chunk_data[from..from + n]);
        Ok(n)
    }
}

fn find(regions: &[Region], offset: u64) -> Option<Region> {
    let holds = |r: &&Region| offset >= r.start && offset - r.start < r.size;
    regions.iter().find(holds).copied()
}

fn count(n: u32, most: usize) -> Result<usize, DiscError> {
    let n = usize::try_from(n).ok().filter(|n| *n <= most);
    n.ok_or_else(bad_table)
}

fn bad_table() -> DiscError {
    DiscError::damaged("file header")
}
