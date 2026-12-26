//! Makes up a small Wii disc and writes it in every format the readers know. All of it, the key included, comes from
//! the names below and a hash function.

use std::collections::BTreeMap;
use std::io::{self, Write};

use lzma_rust2::{Lzma2Options, Lzma2Writer, LzmaOptions, LzmaWriter};

use crate::disc::crypt::seal::{cbc_encrypt, seal_group};
use crate::disc::crypt::{GROUP_DATA, H3_SIZE, SECTOR, SECTOR_DATA};
use crate::disc::{Folder, Input, Key};
use crate::pack::sha1::sha1;

/// Where things are on the made-up disc.
pub const PARTITION: usize = 0x5_0000;
pub const DATA: usize = PARTITION + 0x2_0000;
/// Disc after the partition.
const TAIL: usize = 0x1_8000;

/// Bytes that look random and are always the same for one name.
pub fn noise(name: &str, len: usize) -> Vec<u8> {
    let blocks = (0..len.div_ceil(20)).flat_map(|i| sha1(format!("{name} {i}").as_bytes()));
    blocks.take(len).collect()
}

fn sixteen(name: &str) -> [u8; 16] {
    noise(name, 16).try_into().unwrap()
}

pub struct Disc {
    pub files: Vec<(&'static str, Vec<u8>)>,
    pub dol: Vec<u8>,
    pub fst: Vec<u8>,
    /// The partition without hashes and encryption.
    pub data: Vec<u8>,
    /// The disc from its start to the partition's data, and after it.
    pub front: Vec<u8>,
    pub tail: Vec<u8>,
    /// Generated junk in `data`: start, end, seed. None crosses a sector.
    junk: Vec<(usize, usize, Vec<u8>)>,
}

pub fn put32(b: &mut [u8], at: usize, v: u32) {
    b[at..at + 4].copy_from_slice(&v.to_be_bytes());
}

fn put64(b: &mut [u8], at: usize, v: u64) {
    b[at..at + 8].copy_from_slice(&v.to_be_bytes());
}

/// The junk generator as the format's description has it, one byte after another from the start of a sector.
pub fn junk_by_the_book(seed: &[u8], skip: usize, len: usize) -> Vec<u8> {
    let mut buffer = [0u32; 521];
    for i in 0..17 {
        buffer[i] = u32::from_be_bytes(seed[i * 4..i * 4 + 4].try_into().unwrap());
    }
    for i in 17..521 {
        buffer[i] = (buffer[i - 17] << 23) ^ (buffer[i - 16] >> 9) ^ buffer[i - 1];
    }
    let advance = |buffer: &mut [u32; 521]| {
        for i in 0..32 {
            buffer[i] ^= buffer[i + 521 - 32];
        }
        for i in 32..521 {
            buffer[i] ^= buffer[i - 32];
        }
    };
    (0..4).for_each(|_| advance(&mut buffer));
    let mut out = Vec::new();
    while out.len() < skip + len {
        for w in buffer {
            out.extend([(w >> 24) as u8, (w >> 18) as u8, (w >> 8) as u8, w as u8]);
        }
        advance(&mut buffer);
    }
    out[skip..skip + len].to_vec()
}

/// Sorted as in the table: folders hold what follows them. Directories end in `/`.
fn make_fst(files: &[(&'static str, Vec<u8>)], offsets: &[usize]) -> Vec<u8> {
    struct Entry {
        folder: bool,
        name: String,
        a: u32,
        b: u32,
    }
    fn folder(
        prefix: &str,
        parent: u32,
        files: &[(&'static str, Vec<u8>)],
        offsets: &[usize],
        out: &mut Vec<Entry>,
    ) {
        let me = out.len() as u32 - 1;
        let mut done = Vec::new();
        for (i, (path, data)) in files.iter().enumerate() {
            let Some(rest) = path.strip_prefix(prefix) else {
                continue;
            };
            match rest.split_once('/') {
                None => out.push(Entry {
                    folder: false,
                    name: rest.into(),
                    a: offsets[i] as u32 / 4,
                    b: data.len() as u32,
                }),
                Some((name, _)) if !done.contains(&name) => {
                    done.push(name);
                    let at = out.len();
                    out.push(Entry {
                        folder: true,
                        name: name.into(),
                        a: parent,
                        b: 0,
                    });
                    folder(&format!("{prefix}{name}/"), me, files, offsets, out);
                    out[at].b = out.len() as u32;
                }
                _ => {}
            }
        }
    }
    let mut entries = vec![Entry {
        folder: true,
        name: String::new(),
        a: 0,
        b: 0,
    }];
    folder("", 0, files, offsets, &mut entries);
    entries[0].b = entries.len() as u32;
    let (mut table, mut names) = (Vec::new(), Vec::new());
    for e in entries {
        table.extend(((e.folder as u32) << 24 | names.len() as u32).to_be_bytes());
        table.extend(e.a.to_be_bytes());
        table.extend(e.b.to_be_bytes());
        names.extend(e.name.as_bytes());
        names.push(0);
    }
    table.extend(names);
    table.resize(table.len().next_multiple_of(4), 0);
    table
}

impl Disc {
    /// Two whole groups and a piece of a third.
    pub fn new() -> Self {
        let files = vec![
            ("Alpha.txt", b"first".to_vec()),
            ("empty", Vec::new()),
            ("Sub/Long.dat", noise("long", 1_000_001)),
            ("Sub/deeper/zeros", vec![0; 200_000]),
            ("Sub/deeper/words", b"the same words again, ".repeat(40_000)),
            ("sub.arc", noise("arc", 33_333)),
        ];
        Self::with(files, 2 * 64 + 10)
    }

    /// Small enough to damage in thousands of ways.
    pub fn small() -> Self {
        let files = vec![
            ("A.txt", b"first".to_vec()),
            ("Sub/b.dat", noise("b", 40_000)),
            ("Sub/c", b"words, ".repeat(5_000)),
        ];
        Self::with(files, 5)
    }

    pub fn with(files: Vec<(&'static str, Vec<u8>)>, sectors: usize) -> Self {
        let mut dol = noise("program", 0x2000);
        dol[..0x100].fill(0);
        for (section, (at, size)) in [(0, (0x100, 0x1000)), (7, (0x1100, 0xF00))] {
            put32(&mut dol, section * 4, at);
            put32(&mut dol, 0x48 + section * 4, 0x8000_4000 + at);
            put32(&mut dol, 0x90 + section * 4, size);
        }
        let dol_at = 0x3000;
        let fst_at = dol_at + dol.len();
        // Its size doesn't depend on where the files are.
        let fst_size = make_fst(&files, &vec![0; files.len()]).len();
        let mut next = fst_at + fst_size.next_multiple_of(0x1000);
        let mut offsets = Vec::new();
        for (_, data) in &files {
            offsets.push(next);
            next = (next + data.len()).next_multiple_of(0x40);
        }
        let fst = make_fst(&files, &offsets);
        assert!(next < sectors * SECTOR_DATA);

        let mut data = vec![0; sectors * SECTOR_DATA];
        data[..6].copy_from_slice(b"RMGE01");
        put32(&mut data, 0x18, 0x5D1C_9EA3);
        data[0x20..0x2C].copy_from_slice(b"Made-up disc");
        put32(&mut data, 0x420, dol_at as u32 / 4);
        put32(&mut data, 0x424, fst_at as u32 / 4);
        put32(&mut data, 0x428, fst.len() as u32 / 4);
        put32(&mut data, 0x42C, fst.len() as u32 / 4);
        data[dol_at..dol_at + dol.len()].copy_from_slice(&dol);
        data[fst_at..fst_at + fst.len()].copy_from_slice(&fst);
        for ((_, d), at) in files.iter().zip(&offsets) {
            data[*at..at + d.len()].copy_from_slice(d);
        }
        // Junk to the end, but for one sector of nothing.
        let mut junk = Vec::new();
        let mut at = next;
        while at < data.len() - SECTOR_DATA {
            let end = (at / SECTOR_DATA + 1) * SECTOR_DATA;
            let seed = noise(&format!("seed {at}"), 68);
            let made = junk_by_the_book(&seed, at % 0x8000, end - at);
            data[at..end].copy_from_slice(&made);
            junk.push((at, end, seed));
            at = end;
        }

        let mut front = vec![0; DATA];
        front[..0x60].copy_from_slice(&data[..0x60]);
        // The update partition comes first and has to be passed over.
        put32(&mut front, 0x4_0000, 2);
        put32(&mut front, 0x4_0004, 0x4_0020 / 4);
        put32(&mut front, 0x4_0020, 0x4_8000 / 4);
        put32(&mut front, 0x4_0024, 1);
        put32(&mut front, 0x4_0028, PARTITION as u32 / 4);

        let mut h3 = Vec::new();
        for group in data.chunks(GROUP_DATA) {
            h3.extend(seal_group(&sixteen("inner"), &padded(group), 0).1);
        }
        h3.resize(H3_SIZE, 0);
        let p = &mut front[PARTITION..];
        let title_id = b"\0\x01\0\0TEST";
        let mut iv = [0; 16];
        iv[..8].copy_from_slice(title_id);
        let mut locked = sixteen("inner");
        cbc_encrypt(&sixteen("outer"), iv, &mut locked);
        p[0x1BF..0x1CF].copy_from_slice(&locked);
        p[0x1DC..0x1E4].copy_from_slice(title_id);
        put32(p, 0x2A4, 0x208);
        put32(p, 0x2A8, 0x2C0 / 4);
        put32(p, 0x2B4, 0x8000 / 4);
        put32(p, 0x2B8, 0x2_0000 / 4);
        put32(p, 0x2BC, (sectors * SECTOR) as u32 / 4);
        p[0x2C0 + 0x1F4..0x2C0 + 0x208].copy_from_slice(&sha1(&h3));
        p[0x8000..0x8000 + H3_SIZE].copy_from_slice(&h3);

        Disc {
            files,
            dol,
            fst,
            data,
            front,
            tail: noise("tail", TAIL),
            junk,
        }
    }

    pub fn iso(&self) -> Vec<u8> {
        let mut out = Vec::new();
        self.write_iso(&mut out).unwrap();
        out
    }

    pub fn write_iso(&self, out: &mut dyn std::io::Write) -> std::io::Result<()> {
        out.write_all(&self.front)?;
        for group in self.data.chunks(GROUP_DATA) {
            let sectors = group.len() / SECTOR_DATA;
            out.write_all(&seal_group(&sixteen("inner"), &padded(group), sectors).0)?;
        }
        out.write_all(&self.tail)
    }

    /// `drop` says which 128 KiB blocks of the disc to leave out.
    pub fn wbfs(&self, drop: &dyn Fn(usize) -> bool) -> Vec<u8> {
        const SHIFT: usize = 17;
        let iso = self.iso();
        let mut out = vec![0; 2 << SHIFT];
        out[..4].copy_from_slice(b"WBFS");
        out[8] = 9;
        out[9] = SHIFT as u8;
        out[0xC] = 1;
        out[0x200..0x300].copy_from_slice(&iso[..0x100]);
        for (i, block) in iso
            .chunks(1 << SHIFT)
            .enumerate()
            .filter(|(i, _)| !drop(*i))
        {
            let place = out.len().div_ceil(1 << SHIFT);
            out.resize(place << SHIFT, 0);
            out[0x300 + i * 2..][..2].copy_from_slice(&(place as u16).to_be_bytes());
            out.extend(block);
        }
        out
    }

    pub fn folder(&self) -> MemoryFolder {
        let mut f = BTreeMap::new();
        let mut add = |path: &str, data: &[u8]| f.insert(path.to_string(), data.to_vec());
        add("DATA/sys/boot.bin", &self.data[..0x440]);
        add("DATA/sys/fst.bin", &self.fst);
        add("DATA/sys/main.dol", &self.dol);
        add("DATA/files/.DS_Store", b"litter");
        add("UPDATE/sys/boot.bin", b"other");
        for (path, data) in &self.files {
            add(&format!("DATA/files/{path}"), data);
        }
        MemoryFolder(f)
    }

    pub fn wia(&self, how: &Wia) -> Vec<u8> {
        let mut out = vec![0; 0x48 + 0xDC];
        let mut groups = Vec::new();
        let chunk = how.chunk as usize;
        let data_sectors = self.data.len() / SECTOR_DATA;
        let size = self.front.len() + data_sectors * SECTOR + self.tail.len();

        let mut raws = Vec::new();
        let tail_at = DATA + data_sectors * SECTOR;
        for (start, end, data) in [(0x80, DATA, &self.front), (tail_at, size, &self.tail)] {
            let mut r = [0; 24];
            put64(&mut r, 0, start as u64);
            put64(&mut r, 8, (end - start) as u64);
            put32(&mut r, 16, groups.len() as u32);
            data.chunks(chunk).for_each(|c| {
                let whole: Vec<u8> = (c.len() as u32)
                    .to_be_bytes()
                    .iter()
                    .chain(c)
                    .copied()
                    .collect();
                how.group(
                    &mut out,
                    &mut groups,
                    Vec::new(),
                    c,
                    how.packed.then_some(whole),
                );
            });
            let first = be(&r, 16);
            put32(&mut r, 20, groups.len() as u32 - first);
            raws.extend(r);
        }

        let mut part = [0; 0x30];
        let per_chunk = chunk / SECTOR * SECTOR_DATA;
        let split = data_sectors.min(64);
        for (i, sectors) in [(0..split), (split..data_sectors)].into_iter().enumerate() {
            let pd = &mut part[0x10 + i * 16..];
            put32(pd, 0, (DATA / SECTOR + sectors.start) as u32);
            put32(pd, 4, sectors.len() as u32);
            put32(pd, 8, groups.len() as u32);
            let range = sectors.start * SECTOR_DATA..sectors.end * SECTOR_DATA;
            for (n, c) in self.data[range.clone()].chunks(per_chunk).enumerate() {
                let at = range.start + n * per_chunk;
                let mut lists = vec![0, how.exceptions as u8];
                lists.resize(2 + how.exceptions * 22, 0);
                lists.resize(lists.len() + ((chunk >> 21).max(1) - 1) * 2, 0);
                let packed = how.packed.then(|| self.pack(at, c.len()));
                how.group(&mut out, &mut groups, lists, c, packed);
            }
            let first = be(pd, 8);
            put32(pd, 12, groups.len() as u32 - first);
        }

        let mut disc = [0; 0xDC];
        put32(&mut disc, 0, 2);
        put32(&mut disc, 4, how.method as u32);
        put32(&mut disc, 0xC, how.chunk);
        disc[0x10..0x90].copy_from_slice(&self.front[..0x80]);
        put32(&mut disc, 0x90, 1);
        put32(&mut disc, 0x94, 0x30);
        put64(&mut disc, 0x98, out.len() as u64);
        out.extend(part);
        disc[0xA0..0xB4].copy_from_slice(&sha1(&part));
        let entry = if how.rvz { 12 } else { 8 };
        let table: Vec<u8> = groups.iter().flat_map(|g| g[..entry].to_vec()).collect();
        for (at, count, table) in [(0xB4, 2, raws), (0xC4, groups.len(), table)] {
            put32(&mut disc, at, count as u32);
            out.resize(out.len().next_multiple_of(4), 0);
            put64(&mut disc, at + 4, out.len() as u64);
            let stored = how.compress(&table);
            put32(&mut disc, at + 12, stored.len() as u32);
            out.extend(stored);
        }
        let settings = how.settings();
        disc[0xD4] = settings.len() as u8;
        disc[0xD5..0xD5 + settings.len()].copy_from_slice(&settings);

        out[..4].copy_from_slice(if how.rvz { b"RVZ\x01" } else { b"WIA\x01" });
        put32(&mut out, 4, 0x0100_0000);
        put32(&mut out, 8, 0x0003_0000);
        put32(&mut out, 0xC, 0xDC);
        put64(&mut out, 0x24, size as u64);
        let len = out.len() as u64;
        put64(&mut out, 0x2C, len);
        out[0x48..0x48 + 0xDC].copy_from_slice(&disc);
        rehash(&mut out);
        out
    }

    /// RVZ packing: junk as its seed, everything else as it is.
    fn pack(&self, start: usize, len: usize) -> Vec<u8> {
        let mut out = Vec::new();
        let mut at = start;
        let plain = |from: usize, to: usize, out: &mut Vec<u8>| {
            if to > from {
                out.extend(((to - from) as u32).to_be_bytes());
                out.extend(&self.data[from..to]);
            }
        };
        for (from, to, seed) in &self.junk {
            if *from >= at && *to <= start + len {
                plain(at, *from, &mut out);
                out.extend(((to - from) as u32 | 1 << 31).to_be_bytes());
                out.extend(seed);
                at = *to;
            }
        }
        plain(at, start + len, &mut out);
        out
    }
}

fn padded(group: &[u8]) -> Vec<u8> {
    let mut g = group.to_vec();
    g.resize(GROUP_DATA, 0);
    g
}

fn be(b: &[u8], at: usize) -> u32 {
    u32::from_be_bytes(b[at..at + 4].try_into().unwrap())
}

/// Makes the header's hashes fit after changing it, so that a test gets past them.
pub fn rehash(wia: &mut [u8]) {
    let part_at = u64::from_be_bytes(wia[0x48 + 0x98..0x48 + 0xA0].try_into().unwrap()) as usize;
    let part = sha1(&wia[part_at..part_at + 0x30]);
    wia[0x48 + 0xA0..0x48 + 0xB4].copy_from_slice(&part);
    let disc = sha1(&wia[0x48..0x48 + 0xDC]);
    wia[0x10..0x24].copy_from_slice(&disc);
    let head = sha1(&wia[..0x34]);
    wia[0x34..0x48].copy_from_slice(&head);
}

/// How to write an RVZ or WIA.
#[derive(Clone, Copy, Debug)]
pub struct Wia {
    pub rvz: bool,
    /// As numbered in the header.
    pub method: u8,
    pub chunk: u32,
    pub packed: bool,
    /// Made-up hash exceptions for each chunk.
    pub exceptions: usize,
}

const LZMA_DICT: u32 = 1 << 16;

impl Wia {
    fn settings(&self) -> Vec<u8> {
        match self.method {
            3 => [vec![93], LZMA_DICT.to_le_bytes().to_vec()].concat(),
            4 => vec![10],
            _ => Vec::new(),
        }
    }

    fn compress(&self, data: &[u8]) -> Vec<u8> {
        let mut options = LzmaOptions::with_preset(1);
        options.dict_size = LZMA_DICT;
        match self.method {
            0 => data.to_vec(),
            1 => {
                let mut out = Vec::new();
                let mut at = 0;
                for run in data.chunk_by(|a, b| (*a == 0) == (*b == 0)) {
                    if run[0] != 0 {
                        out.extend((at as u32).to_be_bytes());
                        out.extend((run.len() as u32).to_be_bytes());
                        out.extend(run);
                    }
                    at += run.len();
                }
                let hash = sha1(&out);
                out.extend(hash);
                out
            }
            2 => {
                let mut w = bzip2::write::BzEncoder::new(Vec::new(), bzip2::Compression::fast());
                w.write_all(data).unwrap();
                w.finish().unwrap()
            }
            3 => {
                let mut w = LzmaWriter::new_no_header(Vec::new(), &options, true).unwrap();
                w.write_all(data).unwrap();
                w.finish().unwrap()
            }
            4 => {
                let mut o = Lzma2Options::with_preset(1);
                o.lzma_options = options;
                let mut w = Lzma2Writer::new(Vec::new(), o);
                w.write_all(data).unwrap();
                w.finish().unwrap()
            }
            _ => {
                ruzstd::encoding::compress_to_vec(data, ruzstd::encoding::CompressionLevel::Fastest)
            }
        }
    }

    fn group(
        &self,
        out: &mut Vec<u8>,
        groups: &mut Vec<[u8; 12]>,
        lists: Vec<u8>,
        data: &[u8],
        packed: Option<Vec<u8>>,
    ) {
        out.resize(out.len().next_multiple_of(4), 0);
        let mut g = [0; 12];
        put32(&mut g, 0, out.len() as u32 / 4);
        // Not everything a real file leaves out is left out here, but some is.
        if data.iter().all(|b| *b == 0) && self.exceptions == 0 {
            groups.push(g);
            return;
        }
        let body = packed.as_deref().unwrap_or(data);
        let mut stored = if self.method == 1 {
            let mut s = lists.clone();
            s.resize(s.len().next_multiple_of(4), 0);
            s.extend(self.compress(body));
            s
        } else {
            self.compress(&[&lists, body].concat())
        };
        let mut flag = 1 << 31;
        if self.method == 0 || (self.rvz && stored.len() >= lists.len() + body.len()) {
            stored = lists;
            stored.resize(stored.len().next_multiple_of(4), 0);
            stored.extend(body);
            flag = 0;
        }
        let flag = if self.rvz { flag } else { 0 };
        put32(&mut g, 4, stored.len() as u32 | flag);
        put32(&mut g, 8, packed.map_or(0, |p| p.len() as u32));
        out.extend(stored);
        groups.push(g);
    }
}

pub fn key() -> Key {
    Key::from_file(&sixteen("outer")).unwrap()
}

#[derive(Clone)]
pub struct MemoryFolder(pub BTreeMap<String, Vec<u8>>);

impl Folder for MemoryFolder {
    fn list(&mut self) -> io::Result<Vec<(String, u64)>> {
        Ok(self
            .0
            .iter()
            .map(|(p, d)| (p.clone(), d.len() as u64))
            .collect())
    }

    fn read_at(&mut self, path: &str, offset: u64, buf: &mut [u8]) -> io::Result<()> {
        let data = self.0.get(path).ok_or(io::ErrorKind::NotFound)?;
        let data = data.get(offset as usize..offset as usize + buf.len());
        buf.copy_from_slice(data.ok_or(io::ErrorKind::UnexpectedEof)?);
        Ok(())
    }
}

pub fn image(data: Vec<u8>) -> Input {
    Input::Image(Box::new(data))
}
