use std::io::Write;

use super::format::*;
use super::sha1::{sha1, Digest, DIGEST_SIZE};
use super::{PackError, PartSource};

/// An open pack whose headers, table and names have been checked. The data has not; see [`Pack::verify`].
///
/// Nothing read from the file is trusted: sizes are capped and compared with the real part sizes before anything is
/// allocated, so opening takes at most 4 MiB for the table and 4 MiB for the names, plus the decoded entries.
#[derive(Debug)]
pub struct Pack<S: PartSource> {
    source: S,
    header: PartHeader,
    layout: Layout,
    files: Vec<FileEntry>,
    names: Vec<String>,
    /// Indices into `files`, in data order.
    order: Vec<u32>,
    scenes: Vec<SceneEntry>,
    chunks: Vec<Digest>,
}

/// A chunk whose SHA-1 is wrong.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct BadChunk {
    pub chunk: u32,
    pub part: u32,
    /// Where the chunk starts in that part.
    pub offset: u64,
    /// Paths of the files with bytes in the chunk. Empty if only padding is there.
    pub files: Vec<String>,
}

impl<S: PartSource> Pack<S> {
    pub fn open(mut source: S) -> Result<Self, PackError> {
        let header = read_header(&mut source, 0)?;
        let layout = check_header(&header)?;
        for part in 0..header.part_count {
            let expected = layout.part_size(part);
            let found = source
                .part_size(part)?
                .ok_or(PackError::MissingPart(part))?;
            if found != expected {
                return Err(PackError::PartSize {
                    part,
                    expected,
                    found,
                });
            }
            let mut other = read_header(&mut source, part)?;
            if other.part_index != part {
                return Err(PackError::ForeignPart(part));
            }
            other.part_index = header.part_index;
            other.header_sha1 = header.header_sha1;
            if other != header {
                return Err(PackError::ForeignPart(part));
            }
        }

        let last = header.part_count - 1;
        let toc = read_block(&mut source, last, layout.toc_offset(), header.toc_size)?
            .ok_or(PackError::DamagedToc)?;
        if sha1(&toc) != header.root_sha1 {
            return Err(PackError::DamagedToc);
        }
        let names = read_block(&mut source, last, layout.names_offset(), header.names_size)?
            .ok_or(PackError::DamagedNames)?;

        let head = toc
            .first_chunk::<TOC_HEAD_SIZE>()
            .map(TocHead::decode)
            .ok_or(PackError::Invalid("table too short"))?;
        if head.format_version != header.format_version
            || head.data_sectors != header.data_sectors
            || head.names_size != header.names_size
            || head.disc_id != header.disc_id
            || head.chunk_count != layout.chunk_count()
            || head.reserved != [0; 8]
        {
            return Err(PackError::Invalid("table and header disagree"));
        }
        if head.toc_size() != header.toc_size as u64 {
            return Err(PackError::Invalid("table size doesn't fit its counts"));
        }
        if sha1(&names) != head.names_sha1 {
            return Err(PackError::DamagedNames);
        }

        // The size check above means these splits are exact.
        let (files, rest) =
            toc[TOC_HEAD_SIZE..].split_at(head.file_count as usize * FILE_ENTRY_SIZE);
        let (scenes, chunks) = rest.split_at(head.scene_count as usize * SCENE_ENTRY_SIZE);
        let files: Vec<_> = files
            .chunks_exact(FILE_ENTRY_SIZE)
            .map(FileEntry::decode)
            .collect();
        let scenes: Vec<_> = scenes
            .chunks_exact(SCENE_ENTRY_SIZE)
            .map(SceneEntry::decode)
            .collect();
        let chunks = chunks
            .chunks_exact(DIGEST_SIZE)
            .map(|c| {
                let mut d = [0; DIGEST_SIZE];
                d.copy_from_slice(c);
                d
            })
            .collect();

        let order = check_files(&files, head.data_sectors)?;
        check_scenes(&scenes, &head)?;
        let names = check_names(&names, &files)?;
        check_archived(&files, &names, head.in_archive_count)?;
        Ok(Pack {
            source,
            header,
            layout,
            files,
            names,
            order,
            scenes,
            chunks,
        })
    }

    pub fn root(&self) -> &Digest {
        &self.header.root_sha1
    }

    pub fn header(&self) -> &PartHeader {
        &self.header
    }

    pub fn chunk_count(&self) -> u32 {
        self.chunks.len() as u32
    }

    /// In table order: by path hash.
    pub fn files(&self) -> &[FileEntry] {
        &self.files
    }

    pub fn scenes(&self) -> &[SceneEntry] {
        &self.scenes
    }

    /// Files with their paths, in data order.
    pub fn files_in_data_order(&self) -> impl Iterator<Item = (&str, &FileEntry)> {
        self.order
            .iter()
            .map(|&i| (self.names[i as usize].as_str(), &self.files[i as usize]))
    }

    pub fn find(&self, path: &str) -> Option<&FileEntry> {
        let hash = path_hash(path);
        let i = self.files.binary_search_by_key(&hash, |e| e.path_hash);
        // The console can't make this comparison. Here the names are at hand.
        i.ok()
            .filter(|&i| self.names[i].eq_ignore_ascii_case(path))
            .map(|i| &self.files[i])
    }

    /// Copies a file out. Doesn't check it: that is [`Pack::verify`]'s job.
    pub fn read(&mut self, entry: &FileEntry, out: &mut dyn Write) -> Result<(), PackError> {
        let mut at = entry.offset();
        let end = at + entry.stored_size as u64;
        if end > self.layout.data_bytes() {
            return Err(PackError::Invalid("file outside the data"));
        }
        let chunk = CHUNK_SIZE as u64;
        let mut buffer = vec![0; entry.stored_size.min(CHUNK_SIZE) as usize];
        while at < end {
            // One chunk at a time, because a chunk is always inside one part.
            let n = (chunk - at % chunk).min(end - at);
            let buffer = &mut buffer[..n as usize];
            let (part, offset) = self.layout.locate(at);
            self.source.read_at(part, offset, buffer)?;
            out.write_all(buffer)?;
            at += n;
        }
        Ok(())
    }

    /// Checks every chunk, holding one at a time. `progress` gets the chunks done so far.
    pub fn verify(&mut self, progress: &mut dyn FnMut(u32)) -> Result<Vec<BadChunk>, PackError> {
        let mut bad = Vec::new();
        let total = self.layout.data_bytes();
        let mut buffer = vec![0; total.min(CHUNK_SIZE as u64) as usize];
        for chunk in 0..self.chunk_count() {
            let start = chunk as u64 * CHUNK_SIZE as u64;
            let end = total.min(start + CHUNK_SIZE as u64);
            let buffer = &mut buffer[..(end - start) as usize];
            let (part, offset) = self.layout.locate(start);
            self.source.read_at(part, offset, buffer)?;
            if sha1(buffer) != self.chunks[chunk as usize] {
                let files = self
                    .files_in_data_order()
                    .filter(|(_, e)| e.offset() < end && e.offset() + e.stored_size as u64 > start)
                    .map(|(name, _)| name.to_string())
                    .collect();
                bad.push(BadChunk {
                    chunk,
                    part,
                    offset,
                    files,
                });
            }
            progress(chunk + 1);
        }
        Ok(bad)
    }
}

fn read_header(source: &mut impl PartSource, part: u32) -> Result<PartHeader, PackError> {
    let found = source
        .part_size(part)?
        .ok_or(PackError::MissingPart(part))?;
    if found < HEADER_SIZE as u64 {
        return Err(PackError::PartSize {
            part,
            expected: HEADER_SIZE as u64,
            found,
        });
    }
    let mut b = [0; HEADER_SIZE];
    source.read_at(part, 0, &mut b)?;
    let header = PartHeader::decode(&b);
    if header.magic != MAGIC {
        return Err(PackError::NotAPack { part });
    }
    // Before the version, so that a flipped bit isn't reported as a pack from another release.
    if sha1(&b[..HEADER_HASHED]) != header.header_sha1 {
        return Err(PackError::DamagedHeader { part });
    }
    if header.format_version != FORMAT_VERSION {
        return Err(PackError::WrongVersion(header.format_version));
    }
    Ok(header)
}

fn check_header(h: &PartHeader) -> Result<Layout, PackError> {
    if h.part_index != 0 {
        return Err(PackError::ForeignPart(0));
    }
    if h.part_data_sectors == 0
        || h.part_data_sectors % CHUNK_SECTORS != 0
        || h.part_data_sectors > PART_DATA_SECTORS
    {
        return Err(PackError::Invalid("part size"));
    }
    if h.toc_size > MAX_TOC_SIZE || h.names_size > MAX_NAMES_SIZE {
        return Err(PackError::Invalid("table or names over 4 MiB"));
    }
    if h.reserved.iter().any(|&b| b != 0) {
        return Err(PackError::Invalid("reserved bytes in use"));
    }
    let layout = Layout {
        part_data_sectors: h.part_data_sectors,
        data_sectors: h.data_sectors,
        toc_size: h.toc_size,
        names_size: h.names_size,
    };
    if h.part_count != layout.part_count() || h.part_count > MAX_PARTS {
        return Err(PackError::Invalid("part count"));
    }
    Ok(layout)
}

/// Reads a block and the zeros after it. `None` if they aren't zeros.
fn read_block(
    source: &mut impl PartSource,
    part: u32,
    offset: u64,
    size: u32,
) -> Result<Option<Vec<u8>>, PackError> {
    let mut b = vec![0; pad_to_sector(size as u64) as usize];
    source.read_at(part, offset, &mut b)?;
    let clean = b[size as usize..].iter().all(|&b| b == 0);
    b.truncate(size as usize);
    Ok(clean.then_some(b))
}

/// Checks each entry, and that the files fill the data with no gap or overlap. Returns them in data order.
fn check_files(files: &[FileEntry], data_sectors: u32) -> Result<Vec<u32>, PackError> {
    if files.windows(2).any(|w| w[0].path_hash >= w[1].path_hash) {
        return Err(PackError::Invalid("table not sorted by path hash"));
    }
    for e in files {
        if e.kind.0 == 0 || e.flags & !FLAGS_KNOWN != 0 {
            return Err(PackError::Invalid("unknown file type or flag"));
        }
        if e.compression != COMPRESSION_NONE || e.loaded_size != e.stored_size {
            return Err(PackError::Invalid("compression isn't supported yet"));
        }
    }
    let mut order: Vec<u32> = (0..files.len() as u32).collect();
    order.sort_by_key(|&i| {
        let e = &files[i as usize];
        // An empty file shares its offset with the next one and has to come first.
        (e.first_sector, e.stored_size, e.path_hash)
    });
    let mut next = 0u64;
    for &i in &order {
        let e = &files[i as usize];
        if e.first_sector as u64 != next {
            return Err(PackError::Invalid("files overlap or leave a gap"));
        }
        next += e.sector_count() as u64;
    }
    if next != data_sectors as u64 {
        return Err(PackError::Invalid("files don't fill the data"));
    }
    Ok(order)
}

fn check_scenes(scenes: &[SceneEntry], head: &TocHead) -> Result<(), PackError> {
    if scenes.windows(2).any(|w| w[0].scene >= w[1].scene) {
        return Err(PackError::Invalid("scenes not sorted"));
    }
    let (mut sectors, mut files) = (0u64, 0u64);
    for s in scenes {
        if s.first_sector as u64 != sectors || s.file_count == 0 {
            return Err(PackError::Invalid("scenes overlap or leave a gap"));
        }
        sectors += s.sector_count as u64;
        files += s.file_count as u64;
    }
    if sectors != head.data_sectors as u64 || files != head.file_count as u64 {
        return Err(PackError::Invalid("scenes don't cover the files"));
    }
    Ok(())
}

/// The console drops every entry with [`FLAG_IN_ARCHIVE`], so a wrong one would be a file that can't be found.
fn check_archived(files: &[FileEntry], names: &[String], count: u32) -> Result<(), PackError> {
    let is_archive = |path: &str| {
        let hash = path_hash(path);
        let i = files.binary_search_by_key(&hash, |e| e.path_hash);
        i.is_ok_and(|i| files[i].kind == Kind::ARCHIVE)
    };
    let mut found = 0;
    for (e, name) in files.iter().zip(names) {
        let inside = name
            .match_indices('/')
            .any(|(at, _)| is_archive(&name[..at]));
        if inside != (e.flags & FLAG_IN_ARCHIVE != 0) {
            return Err(PackError::Invalid("wrong mark for a file in an archive"));
        }
        found += inside as u32;
    }
    if found != count {
        return Err(PackError::Invalid("wrong count of files in archives"));
    }
    Ok(())
}

fn check_names(names: &[u8], files: &[FileEntry]) -> Result<Vec<String>, PackError> {
    let bad = PackError::Invalid("names don't match the table");
    let text = match std::str::from_utf8(names) {
        Ok("") if files.is_empty() => return Ok(Vec::new()),
        Ok(t) => t,
        Err(_) => return Err(bad),
    };
    let Some(text) = text.strip_suffix('\0') else {
        return Err(bad);
    };
    if text.split('\0').count() != files.len() {
        return Err(bad);
    }
    let mut out = Vec::with_capacity(files.len());
    for (name, e) in text.split('\0').zip(files) {
        if canonical_path(name).as_deref() != Some(name) || path_hash(name) != e.path_hash {
            return Err(bad);
        }
        out.push(name.to_string());
    }
    Ok(out)
}
