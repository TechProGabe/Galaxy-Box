//! The start of a game partition: disc header, file table and `main.dol`.

use super::source::{be32, be32x4};
use super::DiscError;
use crate::pack::format::canonical_path;

/// `boot.bin`: the disc header, then where the program and the file table are.
pub(super) const BOOT: usize = 0x440;
pub(super) const DOL_HEAD: usize = 0x100;

const MAX_FST: u64 = 4 << 20;
const MAX_FILES: usize = 1 << 16;
pub(super) const MAX_DOL: u64 = 32 << 20;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct FileEntry {
    /// As on the disc: capitals kept, `/` between names, no leading `/`.
    pub path: String,
    /// Where it starts in the partition's data.
    pub offset: u64,
    pub size: u32,
}

#[derive(Clone, Copy)]
pub(super) struct Boot {
    pub dol: u64,
    pub fst: u64,
    pub fst_size: usize,
}

pub(super) fn parse_boot(boot: &[u8; BOOT]) -> Result<Boot, DiscError> {
    let fst_size = be32x4(boot, 0x428);
    if !(12..=MAX_FST).contains(&fst_size) {
        return Err(DiscError::damaged("file table"));
    }
    Ok(Boot {
        dol: be32x4(boot, 0x420),
        fst: be32x4(boot, 0x424),
        fst_size: fst_size as usize,
    })
}

/// The size of a DOL, which only its header knows: 18 sections, the end of the last one is the end of the file.
pub(super) fn dol_size(head: &[u8; DOL_HEAD]) -> Result<u32, DiscError> {
    let ends = (0..18).map(|i| be32(head, i * 4) as u64 + be32(head, 0x90 + i * 4) as u64);
    let size = ends.max().unwrap_or(0);
    if !(DOL_HEAD as u64..=MAX_DOL).contains(&size) {
        return Err(DiscError::damaged("main.dol"));
    }
    Ok(size as u32)
}

/// The files in the table, sorted by path without regard to capitals, which is the order packs use.
pub(super) fn parse_fst(fst: &[u8]) -> Result<Vec<FileEntry>, DiscError> {
    let bad = || DiscError::damaged("file table");
    let count = fst
        .get(8..12)
        .map(|b| be32(b, 0) as usize)
        .ok_or_else(bad)?;
    let names_at = count
        .checked_mul(12)
        .filter(|n| *n <= fst.len() && count > 0);
    let (entries, names) = fst.split_at(names_at.ok_or_else(bad)?);
    if entries[0] != 1 {
        return Err(bad());
    }

    let mut files = Vec::new();
    // Folders we are inside: where each ends, and the length of its path.
    let mut folders = vec![(count, 0)];
    let mut path = String::new();
    for (i, e) in entries.chunks_exact(12).enumerate().skip(1) {
        while folders.last().is_some_and(|(end, _)| *end <= i) {
            folders.pop();
        }
        let (end, prefix) = *folders.last().ok_or_else(bad)?;
        path.truncate(prefix);
        let name = names.get((be32(e, 0) & 0xFF_FFFF) as usize..);
        let name = name
            .and_then(|n| n.split(|b| *b == 0).next())
            .ok_or_else(bad)?;
        let name = std::str::from_utf8(name).map_err(|_| bad())?;
        path.push_str(name);
        // A name the pack can't hold isn't on this disc.
        if name.contains('/') || canonical_path(&path).is_none() {
            return Err(bad());
        }
        match e[0] {
            0 if files.len() < MAX_FILES => files.push(FileEntry {
                path: path.clone(),
                offset: be32x4(e, 4),
                size: be32(e, 8),
            }),
            1 => {
                let inner_end = be32(e, 8) as usize;
                if inner_end <= i || inner_end > end {
                    return Err(bad());
                }
                path.push('/');
                folders.push((inner_end, path.len()));
            }
            _ => return Err(bad()),
        }
    }
    files.sort_by_cached_key(|f| f.path.to_ascii_lowercase());
    let twice = |w: &[FileEntry]| w[0].path.eq_ignore_ascii_case(&w[1].path);
    if files.windows(2).any(twice) {
        return Err(bad());
    }
    Ok(files)
}
