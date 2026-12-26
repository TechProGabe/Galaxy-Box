//! A disc image: an RVZ without compression. Its hashes are right, so nothing has to be encrypted and no key is needed.

use gxprep_core::pack::sha1::sha1;

use super::Big;

const PARTITION: usize = 0x5_0000;
const DATA: usize = PARTITION + 0x2_0000;
const SECTOR: usize = 0x8000;
/// Data in a sector, next to its hashes.
const SECTOR_DATA: usize = 0x7C00;
const GROUP_SECTORS: usize = 64;
const H3_SIZE: usize = 0x1_8000;
const CHUNK: usize = 0x2_0000;

struct Folder {
    name: String,
    folders: Vec<Folder>,
    /// Name and number.
    files: Vec<(String, usize)>,
}

impl Folder {
    fn new(name: &str) -> Self {
        Folder {
            name: name.into(),
            folders: Vec::new(),
            files: Vec::new(),
        }
    }

    fn add(&mut self, path: &str, number: usize) {
        match path.split_once('/') {
            None => self.files.push((path.into(), number)),
            Some((folder, rest)) => {
                let at = self.folders.iter().position(|f| f.name == folder);
                let at = at.unwrap_or_else(|| {
                    self.folders.push(Folder::new(folder));
                    self.folders.len() - 1
                });
                self.folders[at].add(rest, number);
            }
        }
    }

    /// Entries as folder or not, name, offset or parent, size or end.
    fn list(&self, parent: u32, places: &[(u32, u32)], out: &mut Vec<(bool, String, u32, u32)>) {
        let me = out.len();
        out.push((true, self.name.clone(), parent, 0));
        for f in &self.folders {
            f.list(me as u32, places, out);
        }
        for (name, number) in &self.files {
            let (at, size) = places[*number];
            out.push((false, name.clone(), at / 4, size));
        }
        out[me].3 = out.len() as u32;
    }
}

/// The file table. `places` are offset and size of each file.
fn file_table(files: &[(String, Vec<u8>)], places: &[(u32, u32)]) -> Vec<u8> {
    let mut root = Folder::new("");
    for (i, (path, _)) in files.iter().enumerate() {
        root.add(path, i);
    }
    let mut entries = Vec::new();
    root.list(0, places, &mut entries);
    let (mut table, mut names) = (Big::new(), Big::new());
    for (folder, name, a, b) in entries {
        table.u32s(&[u32::from(folder) << 24 | names.len() as u32, a, b]);
        names.text(&name);
    }
    table.bytes(&names.0).align(4);
    table.0
}

/// The partition's data, without hashes.
fn partition(files: &[(String, Vec<u8>)], dol: &[u8]) -> Vec<u8> {
    let dol_at = 0x3000;
    let table_at = dol_at + dol.len().next_multiple_of(0x100);
    // Its size doesn't depend on the places.
    let table_size = file_table(files, &vec![(0, 0); files.len()]).len();
    let mut next = (table_at + table_size).next_multiple_of(0x40);
    let mut places = Vec::new();
    for (_, data) in files {
        places.push((next as u32, data.len() as u32));
        next = (next + data.len()).next_multiple_of(0x40);
    }
    let table = file_table(files, &places);
    let mut b = Big::new();
    b.zeros(next.next_multiple_of(SECTOR_DATA));
    let mut put = |at: usize, data: &[u8]| b.0[at..at + data.len()].copy_from_slice(data);
    // The console's disc has this name, and the readers ask for it. Everything else says what this is.
    put(0, b"RMGE01");
    put(0x20, b"Galaxy-Box made-up test disc");
    put(dol_at, dol);
    put(table_at, &table);
    for ((_, data), (at, _)) in files.iter().zip(&places) {
        put(*at as usize, data);
    }
    b.set(0x18, 0x5D1C_9EA3);
    b.set(0x420, dol_at as u32 / 4)
        .set(0x424, table_at as u32 / 4);
    let size = table.len() as u32 / 4;
    b.set(0x428, size).set(0x42C, size);
    b.0
}

/// The hash of 64 sectors as the disc's table has it: of hashes of hashes of hashes.
fn hash_group(group: &[u8]) -> [u8; 20] {
    let hash_all = |parts: Vec<[u8; 20]>| sha1(&parts.concat());
    let mut group = group.to_vec();
    group.resize(GROUP_SECTORS * SECTOR_DATA, 0);
    let sector = |s: &[u8]| hash_all(s.chunks(0x400).map(sha1).collect());
    let eight = |s: &[u8]| hash_all(s.chunks(SECTOR_DATA).map(sector).collect());
    hash_all(group.chunks(SECTOR_DATA * 8).map(eight).collect())
}

fn put64(b: &mut Big, at: usize, v: usize) {
    b.set(at, (v as u64 >> 32) as u32).set(at + 4, v as u32);
}

pub fn rvz(files: &[(String, Vec<u8>)], dol: &[u8]) -> Vec<u8> {
    let data = partition(files, dol);
    let sectors = data.len() / SECTOR_DATA;
    let mut h3 = Vec::new();
    for group in data.chunks(GROUP_SECTORS * SECTOR_DATA) {
        h3.extend(hash_group(group));
    }
    h3.resize(H3_SIZE, 0);

    // The disc up to the partition's data.
    let mut front = Big::new();
    front.bytes(&data[..0x60]).zeros(DATA - 0x60);
    // One partition, of type 0: the game's.
    front.set(0x4_0000, 1).set(0x4_0004, 0x4_0020 / 4);
    front.set(0x4_0020, PARTITION as u32 / 4);
    front.set(PARTITION + 0x2A4, 0x208);
    front.set(PARTITION + 0x2A8, 0x2C0 / 4);
    front.set(PARTITION + 0x2B4, 0x8000 / 4);
    front.set(PARTITION + 0x2B8, 0x2_0000 / 4);
    front.set(PARTITION + 0x2BC, (sectors * SECTOR / 4) as u32);
    let at = PARTITION + 0x2C0 + 0x1F4;
    front.0[at..at + 20].copy_from_slice(&sha1(&h3));
    let at = PARTITION + 0x8000;
    front.0[at..at + H3_SIZE].copy_from_slice(&h3);

    const DISC: usize = 0x48;
    const DISC_SIZE: usize = 0xDC;
    let mut out = Big::new();
    out.zeros(DISC + DISC_SIZE);
    let mut groups = Big::new();
    let mut store = |out: &mut Big, chunk: &[u8], lists: bool| {
        if chunk.iter().all(|b| *b == 0) {
            groups.u32s(&[0, 0, 0]);
            return;
        }
        out.align(4);
        let at = out.len();
        // An empty list of hashes that differ from the calculated ones.
        out.zeros(if lists { 4 } else { 0 }).bytes(chunk);
        groups.u32s(&[at as u32 / 4, (out.len() - at) as u32, 0]);
    };
    let mut parts = Big::new();
    let front_chunks = front.0.chunks(CHUNK);
    let front_count = front_chunks.len() as u32;
    front_chunks.for_each(|c| store(&mut out, c, false));
    let per_chunk = CHUNK / SECTOR * SECTOR_DATA;
    parts.zeros(16);
    // In two pieces like the originals: the first group, and the rest.
    let split = sectors.min(GROUP_SECTORS);
    let mut first = front_count;
    for piece in [0..split, split..sectors] {
        let bytes = &data[piece.start * SECTOR_DATA..piece.end * SECTOR_DATA];
        let count = bytes.chunks(per_chunk).len() as u32;
        parts.u32s(&[
            (DATA / SECTOR + piece.start) as u32,
            piece.len() as u32,
            first,
            count,
        ]);
        first += count;
        bytes
            .chunks(per_chunk)
            .for_each(|c| store(&mut out, c, true));
    }
    let mut raw = Big::new();
    raw.zeros(24);
    // The first 0x80 bytes are in the header.
    put64(&mut raw, 0, 0x80);
    put64(&mut raw, 8, DATA - 0x80);
    raw.set(16, 0).set(20, front_count);

    let mut disc = Big::new();
    disc.zeros(DISC_SIZE);
    // A Wii disc, no compression.
    disc.set(0, 2).set(4, 0).set(0xC, CHUNK as u32);
    disc.0[0x10..0x90].copy_from_slice(&front.0[..0x80]);
    disc.set(0x90, 1).set(0x94, parts.len() as u32);
    out.align(4);
    put64(&mut disc, 0x98, out.len());
    disc.0[0xA0..0xB4].copy_from_slice(&sha1(&parts.0));
    out.bytes(&parts.0);
    for (at, count, table) in [(0xB4, 1, &raw), (0xC4, first, &groups)] {
        out.align(4);
        disc.set(at, count);
        put64(&mut disc, at + 4, out.len());
        disc.set(at + 12, table.len() as u32);
        out.bytes(&table.0);
    }

    out.0[..4].copy_from_slice(b"RVZ\x01");
    out.set(4, 0x0100_0000).set(8, 0x0003_0000);
    out.set(0xC, DISC_SIZE as u32);
    out.0[0x10..0x24].copy_from_slice(&sha1(&disc.0));
    put64(&mut out, 0x24, DATA + sectors * SECTOR);
    let size = out.len();
    put64(&mut out, 0x2C, size);
    let head = sha1(&out.0[..0x34]);
    out.0[0x34..0x48].copy_from_slice(&head);
    out.0[DISC..DISC + DISC_SIZE].copy_from_slice(&disc.0);
    out.0
}
