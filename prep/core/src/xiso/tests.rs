//! The images are read back by a reader that shares nothing with the writer: it finds files by searching the
//! tree, as the console does.

use std::cmp::Ordering;
use std::io::{self, Write};

use super::*;
use crate::pack::format::Kind;
use crate::pack::sha1::{hex, sha1};
use crate::pack::{FileMeta, MemoryParts, PackWriter, PartSink, WriterOptions};

fn u16_at(d: &[u8], at: usize) -> usize {
    u16::from_le_bytes(d[at..at + 2].try_into().unwrap()) as usize
}

fn u32_at(d: &[u8], at: usize) -> usize {
    u32::from_le_bytes(d[at..at + 4].try_into().unwrap()) as usize
}

#[derive(Clone, Copy)]
struct Found {
    sector: usize,
    size: usize,
    attributes: u8,
}

struct Image<'a>(&'a [u8]);

impl<'a> Image<'a> {
    fn open(data: &'a [u8]) -> Self {
        let d = &data[32 * 2048..33 * 2048];
        assert_eq!(&d[..20], b"MICROSOFT*XBOX*MEDIA");
        assert_eq!(&d[2028..], b"MICROSOFT*XBOX*MEDIA");
        assert_eq!(data.len() % 65536, 0);
        Image(data)
    }

    fn root(&self) -> Found {
        let d = &self.0[32 * 2048..];
        Found {
            sector: u32_at(d, 20),
            size: u32_at(d, 24),
            attributes: 0x10,
        }
    }

    fn data(&self, f: Found) -> &'a [u8] {
        &self.0[f.sector * 2048..f.sector * 2048 + f.size]
    }

    /// The entry at `offset` of a table: name, what it points to, and the two links.
    fn entry(&self, table: &'a [u8], offset: usize) -> (&'a [u8], Found, usize, usize) {
        let length = table[offset + 13] as usize;
        assert_eq!(offset % 4, 0);
        assert_eq!(
            offset / 2048,
            (offset + 14 + length - 1) / 2048,
            "crosses a sector"
        );
        let found = Found {
            sector: u32_at(table, offset + 4),
            size: u32_at(table, offset + 8),
            attributes: table[offset + 12],
        };
        (
            &table[offset + 14..offset + 14 + length],
            found,
            u16_at(table, offset),
            u16_at(table, offset + 2),
        )
    }

    fn find(&self, path: &str) -> Option<Found> {
        let mut at = self.root();
        for name in path.split('/') {
            assert_eq!(at.attributes, 0x10);
            let table = self.data(at);
            if u16_at(table, 0) == 0xFFFF {
                return None;
            }
            let mut offset = 0;
            at = loop {
                let (other, found, left, right) = self.entry(table, offset);
                let link = match name
                    .to_ascii_uppercase()
                    .as_bytes()
                    .cmp(&other.to_ascii_uppercase())
                {
                    Ordering::Equal => break found,
                    Ordering::Less => left,
                    Ordering::Greater => right,
                };
                if link == 0 {
                    return None;
                }
                offset = link * 4;
            };
        }
        Some(at)
    }

    /// Every name in a folder, in tree order, and the tree's height. Checks that nothing but entries and 0xFF
    /// is in the table.
    fn list(&self, folder: Found) -> (Vec<String>, usize) {
        let table = self.data(folder);
        assert!(!table.is_empty() && table.len() % 2048 == 0);
        let mut used = vec![false; table.len()];
        let mut names = Vec::new();
        let mut height = 0;
        if u16_at(table, 0) != 0xFFFF {
            self.walk(table, 0, 1, &mut used, &mut names, &mut height);
        }
        assert!(table.iter().zip(&used).all(|(&b, &u)| u || b == 0xFF));
        let upper: Vec<_> = names.iter().map(|n| n.to_ascii_uppercase()).collect();
        assert!(upper.windows(2).all(|w| w[0] < w[1]), "not a search tree");
        (names, height)
    }

    fn walk(
        &self,
        table: &'a [u8],
        offset: usize,
        depth: usize,
        used: &mut [bool],
        names: &mut Vec<String>,
        height: &mut usize,
    ) {
        let (name, _, left, right) = self.entry(table, offset);
        for byte in &mut used[offset..offset + 14 + name.len()] {
            assert!(!*byte, "entries overlap");
            *byte = true;
        }
        *height = (*height).max(depth);
        if left != 0 {
            self.walk(table, left * 4, depth + 1, used, names, height);
        }
        names.push(String::from_utf8(name.to_vec()).unwrap());
        if right != 0 {
            self.walk(table, right * 4, depth + 1, used, names, height);
        }
    }
}

/// Bytes that differ from file to file.
fn content(path: &str, size: u64) -> Vec<u8> {
    let seed = sha1(path.as_bytes());
    (0..size as usize)
        .map(|i| seed[i % 20] ^ (i / 251) as u8)
        .collect()
}

fn build(entries: &[Entry], piece: usize) -> Vec<u8> {
    let layout = Layout::new(entries, 0).unwrap();
    let size = layout.image_size();
    let mut writer = XisoWriter::new(layout, Vec::new()).unwrap();
    while let Some(i) = writer.next_file() {
        let e = entries[i];
        let data = content(e.path, e.size.unwrap());
        assert_eq!(writer.remaining(), data.len() as u64);
        for part in data.chunks(piece) {
            writer.write(part).unwrap();
        }
    }
    let image = writer.finish().unwrap();
    assert_eq!(image.len() as u64, size);
    image
}

/// Builds, then finds and compares every file and folder.
fn check(entries: &[Entry]) -> Vec<u8> {
    let data = build(entries, 4093);
    let image = Image::open(&data);
    for e in entries {
        let found = image.find(e.path).expect(e.path);
        match e.size {
            Some(size) => {
                assert_eq!(found.attributes, 0x20);
                assert_eq!(image.data(found), content(e.path, size), "{}", e.path);
                let lower = e.path.to_ascii_lowercase();
                assert_eq!(image.find(&lower).unwrap().sector, found.sector);
            }
            None => assert_eq!(found.attributes, 0x10),
        }
    }
    data
}

fn mixed() -> Vec<Entry<'static>> {
    vec![
        Entry::file("default.xbe", 5000),
        Entry::file("GALAXY.GXP", 65536),
        Entry::file("GALAXY.001", 2048),
        Entry::folder("empty"),
        Entry::file("media/a", 0),
        Entry::file("media/b", 1),
        Entry::file("media/c", 2047),
        Entry::file("media/d", 2049),
        Entry::file("media/deeper/e", 4096),
        Entry::folder("media/deeper/none"),
    ]
}

#[test]
fn finds_every_file_and_folder() {
    let data = check(&mixed());
    let image = Image::open(&data);
    for path in ["empty", "media/deeper/none"] {
        let folder = image.find(path).unwrap();
        assert_eq!(folder.size, 2048);
        assert!(image.list(folder).0.is_empty());
    }
    assert!(image.find("missing").is_none());
    assert!(image.find("empty/missing").is_none());
    assert_eq!(image.list(image.root()).0.len(), 5);
}

#[test]
fn empty_image() {
    let data = build(&[], 1);
    let image = Image::open(&data);
    assert!(image.list(image.root()).0.is_empty());
    assert_eq!(data.len(), 2 * 65536);
}

#[test]
fn golden() {
    let data = build(&mixed(), 4096);
    assert_eq!(
        hex(&sha1(&data)),
        "2643d1d87ee68bbed4c416e0bc3165d48e92af00"
    );
    // Neither the order of the entries nor the size of the pieces matters.
    let mut reversed = mixed();
    reversed.reverse();
    assert_eq!(build(&reversed, 7), data);
    let other = Layout::new(&mixed(), 1).unwrap();
    assert_ne!(other.head, Layout::new(&mixed(), 0).unwrap().head);
}

#[test]
fn many_files_make_a_balanced_tree() {
    let names: Vec<String> = (0..3000).map(|i| format!("wide/file{i}.bin")).collect();
    let entries: Vec<Entry> = names
        .iter()
        .enumerate()
        .map(|(i, n)| Entry::file(n, i as u64 % 3))
        .collect();
    let data = check(&entries);
    let image = Image::open(&data);
    let (found, height) = image.list(image.find("wide").unwrap());
    assert_eq!(found.len(), 3000);
    assert_eq!(height, 12);
}

#[test]
fn deep_folders() {
    let path = format!("{}leaf", "d/".repeat(125));
    check(&[Entry::file(&path, 10), Entry::file("top", 10)]);
}

#[test]
fn names_in_tricky_order() {
    // '_' and '[' sort after the letters when compared in capitals, and before them in small letters.
    let names = [
        "a",
        "A_",
        "aa",
        "aB",
        "a b",
        "a-b",
        "a.b",
        "_a",
        "[a]",
        "Z",
        "z_",
        "z0",
        "~x",
        "{y}",
        "`q",
        "^r",
        "!s",
        "#t",
        "$u",
        "%v",
        "&w",
        "'x",
        "(y)",
        "@z",
        " lead",
        "...",
        "b",
        "0123456789012345678901234567890123456789ab",
    ];
    let entries: Vec<Entry> = names.iter().map(|n| Entry::file(n, 3)).collect();
    let data = check(&entries);
    let image = Image::open(&data);
    let listed = image.list(image.root()).0;
    assert_eq!(listed.len(), names.len());
    let at = |n: &str| listed.iter().position(|l| l == n).unwrap();
    assert!(at("aa") < at("A_") && at("Z") < at("_a"));
}

#[test]
fn entries_at_sector_boundaries() {
    // 18-letter names make 32-byte entries: 64 fill a sector exactly.
    for (count, size) in [(63, 2048), (64, 2048), (65, 4096), (128, 4096), (129, 6144)] {
        let names: Vec<String> = (0..count).map(|i| format!("{i:018}")).collect();
        let entries: Vec<Entry> = names.iter().map(|n| Entry::file(n, 1)).collect();
        let data = check(&entries);
        assert_eq!(Image::open(&data).root().size, size, "{count}");
    }
    // 56-byte entries don't divide a sector, so some are moved to the next one.
    for count in [36, 37, 73, 74] {
        let names: Vec<String> = (0..count).map(|i| format!("{i:042}")).collect();
        let entries: Vec<Entry> = names.iter().map(|n| Entry::file(n, 1)).collect();
        let data = check(&entries);
        let image = Image::open(&data);
        assert_eq!(image.list(image.root()).0.len(), count);
    }
    // Data that ends exactly on the 64 KiB padding boundary, and one byte past it.
    let exact = 2 * 65536 - 34 * 2048;
    assert_eq!(check(&[Entry::file("f", exact)]).len(), 2 * 65536);
    assert_eq!(check(&[Entry::file("f", exact + 1)]).len(), 3 * 65536);
}

#[test]
fn refuses_what_the_xbox_cannot_hold() {
    let error = |entries: &[Entry]| Layout::new(entries, 0).unwrap_err();
    let long = "x".repeat(43);
    let long_path = format!("{}leaf", "d/".repeat(126));
    for bad in [
        "", "/a", "a/", "a//b", ".", "a/..", "a\\b", "a:b", "a*b", "a?b", "a\"b", "a<b", "a>b",
        "a|b", "a+b", "a,b", "a;b", "a=b", "é", "a\0", "a\n", &long, &long_path,
    ] {
        let e = error(&[Entry::file(bad, 1)]);
        assert!(matches!(&e, XisoError::BadName(p) if p == bad), "{bad:?}");
    }
    for pair in [
        [Entry::file("a", 1), Entry::file("A", 1)],
        [Entry::file("a", 1), Entry::file("a/b", 1)],
        [Entry::file("a/b", 1), Entry::file("a", 1)],
        [Entry::file("a/b", 1), Entry::file("A/c", 1)],
        [Entry::file("a", 1), Entry::folder("a")],
        [Entry::folder("a"), Entry::file("a", 1)],
    ] {
        assert!(matches!(error(&pair), XisoError::Duplicate(_)), "{pair:?}");
    }
    Layout::new(&[Entry::folder("a"), Entry::folder("a")], 0).unwrap();

    let max = u32::MAX as u64;
    Layout::new(&[Entry::file("f", max)], 0).unwrap();
    let e = error(&[Entry::file("big", max + 1)]);
    assert!(matches!(e, XisoError::FileTooBig(p) if p == "big"));
    let e = error(&[Entry::file("big", u64::MAX)]);
    assert!(matches!(e, XisoError::FileTooBig(_)));

    // 2047 files of 4 GB fit in 32-bit sector numbers; one more doesn't.
    let names: Vec<String> = (0..2048).map(|i| format!("{i}")).collect();
    let entries: Vec<Entry> = names.iter().map(|n| Entry::file(n, max)).collect();
    Layout::new(&entries[..2047], 0).unwrap();
    assert!(matches!(error(&entries), XisoError::ImageTooBig));

    let names: Vec<String> = (0..9000).map(|i| format!("many/{i:018}")).collect();
    let entries: Vec<Entry> = names.iter().map(|n| Entry::file(n, 0)).collect();
    assert!(matches!(error(&entries), XisoError::FolderFull(p) if p == "many"));
}

#[test]
fn data_must_match_the_sizes() {
    let entries = [Entry::file("a", 4), Entry::file("b", 4)];
    let layout = Layout::new(&entries, 0).unwrap();
    let mut writer = XisoWriter::new(layout, Vec::new()).unwrap();
    writer.write(b"12").unwrap();
    let e = writer.write(b"345").unwrap_err();
    assert!(matches!(e, XisoError::TooMuchData(p) if p == "a"));
    writer.write(b"34").unwrap();
    assert_eq!(writer.next_file(), Some(1));
    assert!(matches!(writer.finish(), Err(XisoError::MissingData(p)) if p == "b"));

    let layout = Layout::new(&[], 0).unwrap();
    let mut writer = XisoWriter::new(layout, Vec::new()).unwrap();
    assert!(matches!(writer.write(b"x"), Err(XisoError::TooMuchData(_))));
}

/// Fails once it has taken `room` bytes.
struct Full {
    room: usize,
}

impl Write for Full {
    fn write(&mut self, data: &[u8]) -> io::Result<usize> {
        let n = data.len().min(self.room);
        self.room -= n;
        Ok(n)
    }

    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

#[test]
fn a_failed_write_stays_failed() {
    let layout = Layout::new(&[Entry::file("a", 4096)], 0).unwrap();
    let mut writer = XisoWriter::new(layout, Full { room: 34 * 2048 }).unwrap();
    assert!(matches!(writer.write(&[0; 4096]), Err(XisoError::Io(_))));
    assert!(matches!(
        writer.write(&[0; 1]),
        Err(XisoError::WriterFailed)
    ));
    assert!(matches!(writer.finish(), Err(XisoError::WriterFailed)));
}

/// Counts what goes by and keeps nothing.
struct Count(u64);

impl Write for Count {
    fn write(&mut self, data: &[u8]) -> io::Result<usize> {
        self.0 += data.len() as u64;
        Ok(data.len())
    }

    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

#[test]
fn streams_past_4_gb() {
    let size = 0x9000_0000;
    let entries = [Entry::file("a", size), Entry::file("b", size)];
    let layout = Layout::new(&entries, 0).unwrap();
    let total = layout.image_size();
    assert!(total > 2 * size);
    let mut writer = XisoWriter::new(layout, Count(0)).unwrap();
    let buffer = vec![0; 1 << 20];
    while writer.next_file().is_some() {
        let n = writer.remaining().min(buffer.len() as u64) as usize;
        writer.write(&buffer[..n]).unwrap();
    }
    assert_eq!(writer.finish().unwrap().0, total);
}

/// A pack goes into an image while it is written, and comes out as the parts it would have been.
#[test]
fn a_pack_written_into_an_image() {
    /// Every write before the last ones goes on where the one before ended.
    #[derive(Default)]
    struct Once {
        image: MemoryParts,
        back: usize,
    }
    impl PartSink for Once {
        fn write_at(&mut self, part: u32, offset: u64, data: &[u8]) -> io::Result<()> {
            assert_eq!(part, 0);
            let end = self.image.0.first().map_or(0, Vec::len) as u64;
            self.back += usize::from(offset != end && !data.is_empty());
            self.image.write_at(0, offset, data)
        }
    }
    fn fill<S: PartSink>(sink: S, files: usize) -> PackWriter<S> {
        let options = WriterOptions {
            part_data_bytes: 1 << 20,
            ..WriterOptions::default()
        };
        let mut pack = PackWriter::new(sink, &options).unwrap();
        for i in 0..files {
            let path = format!("f{i}");
            let data = content(&path, 700_001);
            let meta = FileMeta {
                path: &path,
                scene: 0,
                kind: Kind::RAW,
                flags: 0,
            };
            pack.add(&meta, &mut &data[..]).unwrap();
        }
        pack
    }
    for (files, program) in [(0, 5000), (1, 4096), (3, 1), (7, 70_000)] {
        let alone = fill(MemoryParts::default(), files).finish().unwrap().1;
        let xbe = content("xbe", program);
        let song = content("song", 2 * program + 1);
        let own = [("default.xbe", &xbe), ("LOADING.GXM", &song)];
        let sizes = own.map(|(name, data)| (name.to_string(), data.len() as u64));
        let mut image = PackImage::new(Once::default(), sizes.to_vec(), 1 << 20).unwrap();
        for (n, (_, data)) in own.iter().enumerate() {
            for (i, piece) in data.chunks(3000).enumerate() {
                image.own(n, i as u64 * 3000, piece).unwrap();
            }
        }
        let image = fill(image, files).finish().unwrap().1;
        // Without its directory, this is no disc yet.
        assert!(image.out.image.0[0][..34 * 2048].iter().all(|b| *b == 0));
        let out = image.finish().unwrap();
        // The headers of the pack's parts and the directory are written last.
        assert_eq!(out.back, alone.0.len() + 1);
        let disc = Image::open(&out.image.0[0]);
        for (name, data) in own {
            assert_eq!(disc.data(disc.find(name).unwrap()), data);
        }
        for (part, bytes) in alone.0.iter().enumerate() {
            let name = match part {
                0 => "GALAXY.GXP".into(),
                n => format!("GALAXY.{n:03}"),
            };
            let found = disc.find(&name).unwrap();
            assert!(disc.data(found) == &bytes[..], "{name}");
        }
        assert_eq!(disc.list(disc.root()).0.len(), alone.0.len() + 2);
    }
}
