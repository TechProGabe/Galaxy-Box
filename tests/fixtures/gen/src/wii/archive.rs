//! RARC archives, and Yaz0 and Yay0 around any file.

use super::{short, Big};

pub enum Item {
    File(String, Vec<u8>),
    Folder(String, Vec<Item>),
}

impl Item {
    fn name(&self) -> &str {
        match self {
            Item::File(n, _) | Item::Folder(n, _) => n,
        }
    }
}

/// Paths and contents.
pub type Files = Vec<(String, Vec<u8>)>;

/// Puts files with `/` in their names into folders, in the order the folders are first named.
pub fn tree(files: Files) -> Vec<Item> {
    let mut out: Vec<Item> = Vec::new();
    let mut folders: Vec<(String, Files)> = Vec::new();
    for (path, data) in files {
        match path.split_once('/') {
            None => out.push(Item::File(path, data)),
            Some((folder, rest)) => {
                let i = folders.iter().position(|(f, _)| f == folder);
                let i = i.unwrap_or_else(|| {
                    folders.push((folder.into(), Vec::new()));
                    folders.len() - 1
                });
                // `x/` alone is an empty folder.
                if !rest.is_empty() {
                    folders[i].1.push((rest.into(), data));
                }
            }
        }
    }
    let folders = folders.into_iter();
    out.extend(folders.map(|(name, files)| Item::Folder(name, tree(files))));
    out
}

fn hash16(name: &str) -> u16 {
    name.bytes().fold(0u16, |h, b| {
        h.wrapping_mul(3)
            .wrapping_add(b.to_ascii_lowercase().into())
    })
}

#[derive(Default)]
struct Builder {
    folders: Vec<Big>,
    entries: Vec<Big>,
    names: Big,
    data: Big,
}

impl Builder {
    fn name(&mut self, name: &str) -> u32 {
        let at = self.names.len() as u32;
        self.names.text(name);
        at
    }

    fn entry(&mut self, name: &str, id: u16, attributes: u8, a: u32, b: u32) -> Big {
        let mut e = Big::new();
        e.u16s(&[id, hash16(name)]);
        let name = self.name(name);
        e.u32(u32::from(attributes) << 24 | name).u32s(&[a, b, 0]);
        e
    }

    fn folder(&mut self, name: &str, parent: u32, items: &[Item]) -> u32 {
        let number = self.folders.len() as u32;
        let first = self.entries.len();
        let count = items.len() + 2;
        let tag: String = match number {
            0 => "ROOT".into(),
            _ => name.to_ascii_uppercase().chars().take(4).collect(),
        };
        let mut f = Big::new();
        f.name(&format!("{tag:<4}"), 4);
        let at = self.name(name);
        f.u32(at)
            .u16s(&[hash16(name), short(count)])
            .u32(first as u32);
        self.folders.push(f);
        self.entries.resize(first + count, Big::new());
        for (i, item) in items.iter().enumerate() {
            let at = first + i;
            self.entries[at] = match item {
                Item::File(name, data) => {
                    let offset = self.data.len() as u32;
                    self.data.bytes(data).align(32);
                    self.entry(name, short(at), 0x11, offset, data.len() as u32)
                }
                Item::Folder(name, items) => {
                    let f = self.folder(name, number, items);
                    self.entry(name, 0xFFFF, 2, f, 16)
                }
            };
        }
        self.entries[first + count - 2] = self.entry(".", 0xFFFF, 2, number, 16);
        self.entries[first + count - 1] = self.entry("..", 0xFFFF, 2, parent, 16);
        number
    }
}

pub fn rarc(root: &str, items: &[Item]) -> Vec<u8> {
    for (i, item) in items.iter().enumerate() {
        let same = |other: &Item| other.name().eq_ignore_ascii_case(item.name());
        assert!(
            !items[..i].iter().any(same),
            "{root}: {} is there twice",
            item.name()
        );
    }
    let mut b = Builder::default();
    b.folder(root, u32::MAX, items);
    let join = |parts: &[Big]| parts.iter().flat_map(|p| p.0.clone()).collect::<Vec<u8>>();
    let (folders, entries) = (join(&b.folders), join(&b.entries));
    let entries_at = 32 + folders.len();
    let names_at = entries_at + entries.len();
    let data_at = (names_at + b.names.len()).next_multiple_of(32);
    let data = b.data.len();
    let mut out = Big::new();
    let words = |out: &mut Big, words: &[usize]| {
        words.iter().for_each(|w| {
            out.u32(*w as u32);
        });
    };
    out.name("RARC", 4);
    words(&mut out, &[32 + data_at + data, 32, data_at, data, 0, 0, 0]);
    let (folder_count, entry_count) = (b.folders.len(), b.entries.len());
    words(&mut out, &[folder_count, 32, entry_count, entries_at]);
    words(&mut out, &[b.names.len(), names_at]);
    out.u16s(&[short(entry_count), 0x100]).u32(0);
    out.bytes(&folders).bytes(&entries).bytes(&b.names.0);
    out.align(32);
    assert_eq!(out.len(), 32 + data_at);
    out.bytes(&b.data.0);
    out.0
}

enum Step {
    Byte(u8),
    /// Distance less one, length.
    Copy(usize, usize),
}

/// Looks back 32 bytes and at the last place the same three bytes were. Not the smallest result, but a fast one.
fn steps(data: &[u8]) -> Vec<Step> {
    let mut last = std::collections::BTreeMap::new();
    let mut out = Vec::new();
    let mut at = 0;
    while at < data.len() {
        let most = (data.len() - at).min(0x111);
        let length = |d: usize| {
            (0..most)
                .take_while(|i| data[at + i] == data[at + i - d])
                .count()
        };
        let seen = data.get(at..at + 3).and_then(|k| last.get(k).copied());
        let far = seen
            .map(|p: usize| at - p)
            .filter(|d| (33..=0x1000).contains(d));
        let best = (1..=at.min(32))
            .chain(far)
            .map(|d| (length(d), d))
            .max_by_key(|(n, d)| (*n, usize::MAX - d));
        let step = match best {
            Some((n, d)) if n >= 3 => (Step::Copy(d - 1, n), n),
            _ => (Step::Byte(data[at]), 1),
        };
        for i in at..at + step.1 {
            if let Some(k) = data.get(i..i + 3) {
                last.insert(k.to_vec(), i);
            }
        }
        out.push(step.0);
        at += step.1;
    }
    out
}

fn link(distance: usize, count: usize) -> ([u8; 2], Option<u8>) {
    match count {
        0x12.. => (short(distance).to_be_bytes(), Some((count - 0x12) as u8)),
        _ => (short((count - 2) << 12 | distance).to_be_bytes(), None),
    }
}

pub fn yaz0(data: &[u8]) -> Vec<u8> {
    let mut out = Big::new();
    out.name("Yaz0", 4).u32(data.len() as u32).zeros(8);
    let mut out = out.0;
    for group in steps(data).chunks(8) {
        let at = out.len();
        out.push(0);
        for (i, step) in group.iter().enumerate() {
            match step {
                Step::Byte(b) => {
                    out[at] |= 0x80 >> i;
                    out.push(*b);
                }
                Step::Copy(d, n) => {
                    let (l, extra) = link(*d, *n);
                    out.extend(l);
                    out.extend(extra);
                }
            }
        }
    }
    out
}

pub fn yay0(data: &[u8]) -> Vec<u8> {
    let (mut flags, mut links, mut bytes) = (Big::new(), Vec::new(), Vec::new());
    for group in steps(data).chunks(32) {
        let mut word = 0u32;
        for (i, step) in group.iter().enumerate() {
            match step {
                Step::Byte(b) => {
                    word |= 1 << (31 - i);
                    bytes.push(*b);
                }
                Step::Copy(d, n) => {
                    let (l, extra) = link(*d, *n);
                    links.extend(l);
                    bytes.extend(extra);
                }
            }
        }
        flags.u32(word);
    }
    let links_at = 16 + flags.len() as u32;
    let mut out = Big::new();
    out.name("Yay0", 4)
        .u32s(&[data.len() as u32, links_at, links_at + links.len() as u32]);
    out.bytes(&flags.0).bytes(&links).bytes(&bytes);
    out.0
}
