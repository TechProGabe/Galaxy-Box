use std::collections::btree_map::{BTreeMap, Entry};
use std::io::{self, Read};

use super::format::*;
use super::sha1::{sha1, Digest, Sha1};
use super::{PackError, PartSink};

const READ_BUFFER: usize = 64 << 10;

#[derive(Clone, Debug)]
pub struct WriterOptions {
    /// Six characters, such as `RMGE01`.
    pub disc_id: String,
    /// Up to 16 ASCII characters. Written to the part headers; doesn't affect the root hash.
    pub tool_version: String,
    /// Data bytes per part: a multiple of 1 MiB. Doesn't affect the root hash.
    pub part_data_bytes: u64,
}

impl Default for WriterOptions {
    fn default() -> Self {
        WriterOptions {
            disc_id: "RMGE01".into(),
            tool_version: env!("CARGO_PKG_VERSION").into(),
            part_data_bytes: PART_DATA_SECTORS as u64 * SECTOR as u64,
        }
    }
}

#[derive(Clone, Copy, Debug)]
pub struct FileMeta<'a> {
    pub path: &'a str,
    /// Scene whose files this one is stored with. 0 is for files not tied to one scene.
    pub scene: u32,
    pub kind: Kind,
    /// 0 or [`FLAG_GPU`]. The writer adds [`FLAG_IN_ARCHIVE`] below any path that was added as [`Kind::ARCHIVE`].
    pub flags: u8,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Summary {
    pub root: Digest,
    pub files: u32,
    pub parts: u32,
    /// All parts together.
    pub bytes: u64,
}

/// Streams a pack to a [`PartSink`]. File data is never held: it goes from the 64 KiB read buffer to the sink.
/// What stays in memory until [`finish`](Self::finish) is each file's table entry and path, and 20 bytes per MiB of
/// data; `finish` then builds the table and names, at most 4 MiB each.
pub struct PackWriter<S: PartSink> {
    sink: S,
    disc_id: [u8; 8],
    tool_version: [u8; 16],
    part_data_sectors: u32,
    /// By path hash, so it is already in table order.
    files: BTreeMap<u64, (String, FileEntry)>,
    names_size: u64,
    scenes: Vec<SceneEntry>,
    chunks: Vec<Digest>,
    chunk: Sha1,
    /// Bytes of data written.
    position: u64,
    buffer: Vec<u8>,
    failed: bool,
}

impl<S: PartSink> PackWriter<S> {
    pub fn new(sink: S, options: &WriterOptions) -> Result<Self, PackError> {
        let chunk = CHUNK_SIZE as u64;
        let max = PART_DATA_SECTORS as u64 * SECTOR as u64;
        let size = options.part_data_bytes;
        if size == 0 || size % chunk != 0 || size > max {
            return Err(PackError::BadOption(
                "part size must be a multiple of 1 MiB, up to 1936 MiB",
            ));
        }
        let id = &options.disc_id;
        if id.len() != 6 || !id.bytes().all(|b| b.is_ascii_alphanumeric()) {
            return Err(PackError::BadOption("disc ID must be 6 letters or digits"));
        }
        let version = &options.tool_version;
        if version.is_empty()
            || version.len() > 16
            || !version.bytes().all(|b| b.is_ascii_graphic())
        {
            return Err(PackError::BadOption(
                "tool version must be 1 to 16 ASCII characters",
            ));
        }
        Ok(PackWriter {
            sink,
            disc_id: padded(id),
            tool_version: padded(version),
            part_data_sectors: (size / SECTOR as u64) as u32,
            files: BTreeMap::new(),
            names_size: 0,
            scenes: Vec::new(),
            chunks: Vec::new(),
            chunk: Sha1::new(),
            position: 0,
            buffer: vec![0; READ_BUFFER],
            failed: false,
        })
    }

    /// Adds one file, read to its end. Files land in the pack in the order they are added, which should be the order
    /// the scene loads them. After an error the pack can't be continued.
    pub fn add(&mut self, meta: &FileMeta, data: &mut dyn Read) -> Result<(), PackError> {
        if self.failed {
            return Err(PackError::WriterFailed);
        }
        self.failed = true;
        self.add_inner(meta, data)?;
        self.failed = false;
        Ok(())
    }

    fn add_inner(&mut self, meta: &FileMeta, data: &mut dyn Read) -> Result<(), PackError> {
        let path =
            canonical_path(meta.path).ok_or_else(|| PackError::BadPath(meta.path.to_string()))?;
        if meta.kind.0 == 0 || meta.flags & !FLAG_GPU != 0 {
            return Err(PackError::BadOption("unknown file type or flag"));
        }
        let first_sector = self.sector()?;
        match self.scenes.last() {
            Some(s) if s.scene == meta.scene => {}
            Some(s) if s.scene > meta.scene => {
                return Err(PackError::SceneOrder {
                    path,
                    scene: meta.scene,
                    after: s.scene,
                })
            }
            _ => self.scenes.push(SceneEntry {
                scene: meta.scene,
                first_sector,
                sector_count: 0,
                file_count: 0,
            }),
        }
        self.names_size += path.len() as u64 + 1;
        // Checked per file, before its data, so a hopeless pack fails early and the table can't outgrow memory.
        self.head()?;
        let hash = path_hash(&path);
        let in_archive = if self.in_archive(&path) {
            FLAG_IN_ARCHIVE
        } else {
            0
        };
        let entry = FileEntry {
            path_hash: hash,
            first_sector,
            stored_size: 0,
            loaded_size: 0,
            kind: meta.kind,
            flags: meta.flags | in_archive,
            compression: COMPRESSION_NONE,
        };
        insert(&mut self.files, hash, path, entry)?;

        let size = self.copy(data)?;
        let padding = pad_to_sector(self.position) - self.position;
        self.write_data(&[0; SECTOR as usize][..padding as usize])?;
        let end = self.sector()?;
        if let Some((_, e)) = self.files.get_mut(&hash) {
            e.stored_size = size;
            e.loaded_size = size;
        }
        if let Some(s) = self.scenes.last_mut() {
            s.sector_count = end - s.first_sector;
            s.file_count += 1;
        }
        Ok(())
    }

    /// Whether a folder in `path` is really an archive. Its list always comes before its files.
    fn in_archive(&self, path: &str) -> bool {
        path.match_indices('/').any(|(at, _)| {
            self.files
                .get(&path_hash(&path[..at]))
                .is_some_and(|(_, e)| e.kind == Kind::ARCHIVE)
        })
    }

    fn copy(&mut self, data: &mut dyn Read) -> Result<u32, PackError> {
        let mut buffer = std::mem::take(&mut self.buffer);
        let mut size = 0u32;
        loop {
            let n = match data.read(&mut buffer) {
                Ok(0) => break,
                Ok(n) => n,
                Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                Err(e) => return Err(e.into()),
            };
            size = size
                .checked_add(n as u32)
                .ok_or(PackError::TooBig("a file over 4 GiB"))?;
            self.write_data(&buffer[..n])?;
        }
        self.buffer = buffer;
        Ok(size)
    }

    fn write_data(&mut self, mut data: &[u8]) -> Result<(), PackError> {
        let chunk = CHUNK_SIZE as u64;
        let part_data = self.part_data_sectors as u64 * SECTOR as u64;
        while !data.is_empty() {
            // Parts hold whole chunks, so stopping at chunk ends also stops at part ends.
            let room = chunk - self.position % chunk;
            let n = room.min(data.len() as u64) as usize;
            let part = u32::try_from(self.position / part_data)
                .ok()
                .filter(|p| *p < MAX_PARTS)
                .ok_or(PackError::TooBig("more than 1000 parts"))?;
            let at = self.position % part_data;
            if at == 0 {
                self.sink.write_at(part, 0, &[0; HEADER_SIZE])?;
            }
            self.sink
                .write_at(part, HEADER_SIZE as u64 + at, &data[..n])?;
            self.chunk.update(&data[..n]);
            self.position += n as u64;
            if self.position % chunk == 0 {
                self.chunks.push(std::mem::take(&mut self.chunk).finish());
            }
            data = &data[n..];
        }
        Ok(())
    }

    fn sector(&self) -> Result<u32, PackError> {
        u32::try_from(self.position / SECTOR as u64)
            .map_err(|_| PackError::TooBig("over 8 TiB of data"))
    }

    /// The table's head as it stands, with its size checked.
    fn head(&self) -> Result<TocHead, PackError> {
        let head = TocHead {
            format_version: FORMAT_VERSION,
            file_count: self.files.len() as u32,
            scene_count: self.scenes.len() as u32,
            chunk_count: self.chunks.len() as u32,
            data_sectors: self.sector()?,
            names_size: u32::try_from(self.names_size)
                .ok()
                .filter(|n| *n <= MAX_NAMES_SIZE)
                .ok_or(PackError::TooBig("over 4 MiB of names"))?,
            disc_id: self.disc_id,
            names_sha1: [0; 20],
            in_archive_count: 0,
            reserved: [0; 8],
        };
        if head.toc_size() > MAX_TOC_SIZE as u64 {
            return Err(PackError::TooBig("over 4 MiB of table of contents"));
        }
        Ok(head)
    }

    /// Writes the table, the names and then the headers. Returns the sink too, so the caller can close it.
    pub fn finish(mut self) -> Result<(Summary, S), PackError> {
        if self.failed {
            return Err(PackError::WriterFailed);
        }
        if self.position % CHUNK_SIZE as u64 != 0 {
            self.chunks.push(std::mem::take(&mut self.chunk).finish());
        }
        let mut head = self.head()?;

        let mut names = Vec::with_capacity(head.names_size as usize);
        for (path, _) in self.files.values() {
            names.extend(path.as_bytes());
            names.push(0);
        }
        head.names_sha1 = sha1(&names);
        let archived = |f: &&(String, FileEntry)| f.1.flags & FLAG_IN_ARCHIVE != 0;
        head.in_archive_count = self.files.values().filter(archived).count() as u32;
        check_console_hashes(&self.files)?;

        let mut toc = Vec::with_capacity(head.toc_size() as usize);
        toc.extend(head.encode());
        for (_, e) in self.files.values() {
            toc.extend(e.encode());
        }
        for s in &self.scenes {
            toc.extend(s.encode());
        }
        for c in &self.chunks {
            toc.extend(c);
        }
        let root = sha1(&toc);

        let layout = Layout {
            part_data_sectors: self.part_data_sectors,
            data_sectors: head.data_sectors,
            toc_size: toc.len() as u32,
            names_size: head.names_size,
        };
        let parts = layout.part_count();
        let last = parts - 1;
        if self.position == 0 {
            self.sink.write_at(0, 0, &[0; HEADER_SIZE])?;
        }
        for (offset, mut block) in [(layout.toc_offset(), toc), (layout.names_offset(), names)] {
            block.resize(pad_to_sector(block.len() as u64) as usize, 0);
            if !block.is_empty() {
                self.sink.write_at(last, offset, &block)?;
            }
        }
        for part_index in 0..parts {
            let header = PartHeader {
                magic: MAGIC,
                format_version: FORMAT_VERSION,
                part_index,
                part_count: parts,
                part_data_sectors: layout.part_data_sectors,
                data_sectors: layout.data_sectors,
                toc_size: layout.toc_size,
                names_size: layout.names_size,
                root_sha1: root,
                tool_version: self.tool_version,
                disc_id: self.disc_id,
                reserved: [0; HEADER_HASHED - 80],
                header_sha1: [0; 20],
            };
            self.sink.write_at(part_index, 0, &header.encode())?;
        }
        let summary = Summary {
            root,
            files: head.file_count,
            parts,
            bytes: (0..parts).map(|p| layout.part_size(p)).sum(),
        };
        Ok((summary, self.sink))
    }
}

/// The console only has hashes, so two paths with one hash can't both be found. Never let that into a pack.
fn insert(
    files: &mut BTreeMap<u64, (String, FileEntry)>,
    hash: u64,
    path: String,
    entry: FileEntry,
) -> Result<(), PackError> {
    match files.entry(hash) {
        Entry::Vacant(v) => {
            v.insert((path, entry));
            Ok(())
        }
        Entry::Occupied(o) if o.get().0 == path => Err(PackError::DuplicatePath(path)),
        Entry::Occupied(o) => Err(PackError::HashCollision(o.get().0.clone(), path)),
    }
}

/// The same for the shorter hash that the console keeps. The files are in hash order, so equal ones are neighbors.
fn check_console_hashes(files: &BTreeMap<u64, (String, FileEntry)>) -> Result<(), PackError> {
    for ((a, x), (b, y)) in files.iter().zip(files.iter().skip(1)) {
        if console_hash(*a) == console_hash(*b) {
            return Err(PackError::HashCollision(x.0.clone(), y.0.clone()));
        }
    }
    Ok(())
}

/// `s` is no longer than `N`; the callers check.
fn padded<const N: usize>(s: &str) -> [u8; N] {
    let mut out = [0; N];
    out[..s.len()].copy_from_slice(s.as_bytes());
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn same_hash_is_caught() {
        // A real 64-bit collision is too slow to search for, so give two paths one hash by hand.
        let entry = FileEntry::decode(&[1; FILE_ENTRY_SIZE]);
        let mut files = BTreeMap::new();
        insert(&mut files, 7, "a".into(), entry).unwrap();
        let e = insert(&mut files, 7, "b".into(), entry).unwrap_err();
        assert!(matches!(e, PackError::HashCollision(a, b) if a == "a" && b == "b"));
        let e = insert(&mut files, 7, "a".into(), entry).unwrap_err();
        assert!(matches!(e, PackError::DuplicatePath(_)));

        insert(&mut files, 7 + (1 << 16), "c".into(), entry).unwrap();
        check_console_hashes(&files).unwrap();
        insert(&mut files, 8, "d".into(), entry).unwrap();
        let e = check_console_hashes(&files).unwrap_err();
        assert!(matches!(e, PackError::HashCollision(a, d) if a == "a" && d == "d"));
    }
}
