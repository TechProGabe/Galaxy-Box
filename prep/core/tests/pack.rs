//! Pack writer and reader together. All data is made up here.

use gxprep_core::pack::format::*;
use gxprep_core::pack::sha1::{hex, sha1, Sha1};
use gxprep_core::pack::*;

const MIB: usize = 1 << 20;

/// Bytes that look random but are the same everywhere (xorshift).
fn noise(seed: u32, len: usize) -> Vec<u8> {
    let mut x = seed | 1;
    (0..len)
        .map(|_| {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            x as u8
        })
        .collect()
}

type File = (&'static str, u32, Kind, Vec<u8>);

fn options(part_mib: usize) -> WriterOptions {
    WriterOptions {
        disc_id: "TEST01".into(),
        tool_version: "test".into(),
        part_data_bytes: (part_mib * MIB) as u64,
    }
}

fn meta(path: &str, scene: u32) -> FileMeta<'_> {
    FileMeta {
        path,
        scene,
        kind: Kind::RAW,
        flags: 0,
    }
}

fn build(files: &[File], part_mib: usize) -> (Summary, MemoryParts) {
    let mut w = PackWriter::new(MemoryParts::default(), &options(part_mib)).unwrap();
    for (path, scene, kind, data) in files {
        let flags = if *kind == Kind::TEXTURE { FLAG_GPU } else { 0 };
        let m = FileMeta {
            path,
            scene: *scene,
            kind: *kind,
            flags,
        };
        w.add(&m, &mut data.as_slice()).unwrap();
    }
    w.finish().unwrap()
}

fn tiny() -> Vec<File> {
    vec![
        ("a.bin", 0, Kind::RAW, noise(1, 10)),
        ("dir/empty", 0, Kind::TEXT, vec![]),
        ("Dir/B.tex", 3, Kind::TEXTURE, noise(2, 2048)),
        ("dir/c", 3, Kind::MODEL, noise(3, 2049)),
    ]
}

/// 4.5 MiB: files that cross chunks, cross parts, and end exactly on a chunk.
fn big() -> Vec<File> {
    vec![
        ("stage/one.mdl", 1, Kind::MODEL, noise(1, MIB - 5000)),
        ("stage/two.mdl", 1, Kind::MODEL, noise(2, MIB + 77)),
        ("stage/small", 1, Kind::RAW, noise(3, 5)),
        (
            "stage/long.ast",
            2,
            Kind::STREAM,
            noise(4, 2 * MIB + MIB / 2),
        ),
        ("stage/last", 9, Kind::RAW, noise(5, 1)),
    ]
}

fn check_contents(files: &[File], parts: MemoryParts) {
    let mut p = Pack::open(parts).unwrap();
    assert_eq!(p.files().len(), files.len());
    assert_eq!(p.verify(&mut |_| {}).unwrap(), []);
    for (path, _, kind, data) in files {
        let e = *p.find(path).unwrap();
        assert_eq!(e.kind, *kind);
        assert_eq!(e.first_sector as u64 * 2048, e.offset());
        let mut out = Vec::new();
        p.read(&e, &mut out).unwrap();
        assert!(out == *data, "{path} differs");
    }
    assert!(p.find("nope").is_none());
}

fn part_hash(parts: &MemoryParts) -> String {
    let mut h = Sha1::new();
    parts.0.iter().for_each(|p| h.update(p));
    hex(&h.finish())
}

#[test]
fn round_trip() {
    for files in [tiny(), big(), vec![], vec![("e", 0, Kind::RAW, vec![])]] {
        for part_mib in [1, 2, 3, 1936] {
            let (summary, parts) = build(&files, part_mib);
            let total: usize = parts.0.iter().map(Vec::len).sum();
            assert_eq!(summary.bytes, total as u64);
            assert_eq!(summary.parts as usize, parts.0.len());
            check_contents(&files, parts);
        }
    }
}

/// Written into the test so that CI on Linux, Mac and Windows proves they all make the same bytes.
#[test]
fn golden() {
    let (one, whole) = build(&big(), 1936);
    let (split, pieces) = build(&big(), 2);
    assert_eq!(hex(&one.root), "73648043e0c4f6608373c60384f426ec6556435f");
    assert_eq!(
        part_hash(&whole),
        "af3b8347e43aedc5e0d160f928f5cc63be9591f6"
    );
    assert_eq!(
        part_hash(&pieces),
        "38d160b18bd97097600b11421e7e938b421013c5"
    );
    // A pack saved as smaller downloads must be the same pack to the console.
    assert_eq!(one.root, split.root);
    assert_eq!((one.parts, split.parts), (1, 3));
}

#[test]
fn scenes_are_grouped() {
    let (_, parts) = build(&big(), 2);
    let p = Pack::open(parts).unwrap();
    let scenes: Vec<_> = p.scenes().iter().map(|s| (s.scene, s.file_count)).collect();
    assert_eq!(scenes, [(1, 3), (2, 1), (9, 1)]);
    let order: Vec<_> = p.files_in_data_order().map(|(n, _)| n).collect();
    assert_eq!(
        order,
        [
            "stage/one.mdl",
            "stage/two.mdl",
            "stage/small",
            "stage/long.ast",
            "stage/last"
        ]
    );
}

/// Files below a path that was added as an archive get the mark, and only they. Everything else needs its table entry.
#[test]
fn files_in_archives_are_marked() {
    let files: Vec<File> = vec![
        ("a.arc", 0, Kind::ARCHIVE, noise(1, 64)),
        ("a.arc/x", 0, Kind::RAW, noise(2, 9)),
        ("A.arc/dir/In.arc", 0, Kind::ARCHIVE, noise(3, 64)),
        ("a.arc/dir/in.arc/y.tex", 0, Kind::TEXTURE, noise(4, 9)),
        ("a.arcs/x", 0, Kind::RAW, noise(5, 9)),
        ("b.bti", 0, Kind::TEXTURE, noise(6, 9)),
        ("b.bti/pixels", 0, Kind::TEXTURE, noise(7, 9)),
    ];
    let (_, parts) = build(&files, 1);
    let p = Pack::open(parts.clone()).unwrap();
    let marked: Vec<_> = p
        .files_in_data_order()
        .filter(|(_, e)| e.flags & FLAG_IN_ARCHIVE != 0)
        .map(|(n, _)| n)
        .collect();
    assert_eq!(
        marked,
        ["a.arc/x", "a.arc/dir/in.arc", "a.arc/dir/in.arc/y.tex"]
    );
    let inner = p.find("a.arc/dir/in.arc/y.tex").unwrap();
    assert_eq!(inner.flags, FLAG_GPU | FLAG_IN_ARCHIVE);
    check_contents(&files, parts.clone());

    // The mark is the writer's own business.
    let mut w = PackWriter::new(MemoryParts::default(), &options(1)).unwrap();
    let m = FileMeta {
        flags: FLAG_IN_ARCHIVE,
        ..meta("a", 0)
    };
    assert!(w.add(&m, &mut &[][..]).is_err());

    // One mark too many or too few, and a wrong count, with all hashes right again.
    let h = p.header().clone();
    let end = parts.0[0].len();
    let (names, toc) = (end - 2048, end - 4096);
    for at in [toc + 0x34, toc + 64 + 0x16, toc + 64 + 24 + 0x16] {
        let mut bad = parts.clone();
        bad.0[0][at] ^= FLAG_IN_ARCHIVE;
        resign(
            &mut bad.0[0],
            toc,
            h.toc_size as usize,
            names,
            h.names_size as usize,
        );
        assert!(matches!(Pack::open(bad), Err(PackError::Invalid(_))));
    }
}

#[test]
fn exact_part_fill_makes_no_extra_part() {
    let (s, parts) = build(&[("f", 0, Kind::RAW, noise(1, 2 * MIB))], 2);
    assert_eq!(s.parts, 1);
    assert_eq!(parts.0[0].len(), 4096 + 2 * MIB + 2048 + 2048);
    let (s, _) = build(&[("f", 0, Kind::RAW, noise(1, 2 * MIB + 1))], 2);
    assert_eq!(s.parts, 2);
}

#[test]
fn writer_refuses_bad_input() {
    let new = || PackWriter::new(MemoryParts::default(), &options(1)).unwrap();
    let mut w = new();
    w.add(&meta("Dir/a", 0), &mut &b"x"[..]).unwrap();
    let e = w.add(&meta("dir/A", 0), &mut &b"y"[..]).unwrap_err();
    assert!(matches!(e, PackError::DuplicatePath(_)));
    // After a failure the pack can't be finished by mistake.
    let e = w.add(&meta("other", 0), &mut &b"y"[..]).unwrap_err();
    assert!(matches!(e, PackError::WriterFailed));
    assert!(matches!(w.finish(), Err(PackError::WriterFailed)));

    let mut w = new();
    w.add(&meta("a", 2), &mut &b"x"[..]).unwrap();
    let e = w.add(&meta("b", 1), &mut &b"y"[..]).unwrap_err();
    assert!(matches!(e, PackError::SceneOrder { .. }));

    let e = new().add(&meta("../a", 0), &mut &b"x"[..]).unwrap_err();
    assert!(matches!(e, PackError::BadPath(_)));

    for bytes in [0, 1, MIB as u64 + 2048, 1937 * MIB as u64] {
        let o = WriterOptions {
            part_data_bytes: bytes,
            ..options(1)
        };
        assert!(PackWriter::new(MemoryParts::default(), &o).is_err());
    }
}

#[test]
fn unfinished_pack_is_not_a_pack() {
    struct Shared<'a>(&'a mut MemoryParts);
    impl PartSink for Shared<'_> {
        fn write_at(&mut self, part: u32, offset: u64, data: &[u8]) -> std::io::Result<()> {
            self.0.write_at(part, offset, data)
        }
    }
    let mut parts = MemoryParts::default();
    let mut w = PackWriter::new(Shared(&mut parts), &options(1)).unwrap();
    w.add(&meta("a", 0), &mut noise(1, 5000).as_slice())
        .unwrap();
    drop(w);
    assert!(parts.0[0].len() > 4096);
    let e = Pack::open(parts).unwrap_err();
    assert!(matches!(e, PackError::NotAPack { part: 0 }));
}

#[test]
fn damaged_chunk_names_its_files() {
    let (_, mut parts) = build(&big(), 2);
    // Chunk 1 is the second in part 0 and holds two files. Chunk 3 is the second in part 1, inside long.ast.
    parts.0[1][4096 + MIB + 9] ^= 1;
    parts.0[0][4096 + MIB + 9] ^= 1;
    let mut p = Pack::open(parts).unwrap();
    let mut seen = 0;
    let bad = p.verify(&mut |n| seen = n).unwrap();
    assert_eq!(seen, p.chunk_count());
    assert_eq!(bad.len(), 2);
    assert_eq!((bad[0].chunk, bad[0].part), (1, 0));
    assert_eq!(bad[0].files, ["stage/two.mdl", "stage/small"]);
    assert_eq!((bad[1].chunk, bad[1].part), (3, 1));
    assert_eq!(bad[1].offset, (4096 + MIB) as u64);
    assert_eq!(bad[1].files, ["stage/long.ast"]);
}

#[test]
fn damaged_header_table_and_names() {
    let (_, good) = build(&tiny(), 1);
    let len = good.0[0].len();
    let open = |at: usize| {
        let mut p = good.clone();
        p.0[0][at] ^= 0x10;
        Pack::open(p).unwrap_err()
    };
    assert!(matches!(open(0), PackError::NotAPack { part: 0 }));
    assert!(matches!(open(0x08), PackError::DamagedHeader { part: 0 }));
    assert!(matches!(open(0x900), PackError::DamagedHeader { part: 0 }));
    assert!(matches!(open(len - 4096), PackError::DamagedToc));
    assert!(matches!(open(len - 2048), PackError::DamagedNames));
}

#[test]
fn parts_missing_short_long_or_mixed() {
    let (_, good) = build(&big(), 2);
    let mut p = good.clone();
    p.0.pop();
    assert!(matches!(Pack::open(p), Err(PackError::MissingPart(2))));
    let mut p = good.clone();
    p.0[1].pop();
    assert!(matches!(
        Pack::open(p),
        Err(PackError::PartSize { part: 1, .. })
    ));
    let mut p = good.clone();
    p.0[2].push(0);
    assert!(matches!(
        Pack::open(p),
        Err(PackError::PartSize { part: 2, .. })
    ));
    let mut p = good.clone();
    p.0[1] = p.0[0].clone();
    assert!(matches!(Pack::open(p), Err(PackError::ForeignPart(1))));
    // Same shape, different contents.
    let mut other = big();
    other[0].3[0] ^= 1;
    let mut p = good.clone();
    p.0[1] = build(&other, 2).1 .0.swap_remove(1);
    assert!(matches!(Pack::open(p), Err(PackError::ForeignPart(1))));
    assert!(matches!(
        Pack::open(MemoryParts::default()),
        Err(PackError::MissingPart(0))
    ));
}

#[test]
fn every_truncation_is_an_error() {
    let (_, good) = build(&tiny(), 1);
    for len in 0..good.0[0].len() {
        let p = MemoryParts(vec![good.0[0][..len].to_vec()]);
        assert!(Pack::open(p).is_err(), "cut at {len}");
    }
}

/// Every byte of a pack is covered by some check.
#[test]
fn every_changed_byte_is_found() {
    let (_, good) = build(&tiny(), 1);
    for at in 0..good.0[0].len() {
        for flip in [0x01, 0x80, 0xFF] {
            let mut p = good.clone();
            p.0[0][at] ^= flip;
            let found = match Pack::open(p) {
                Err(_) => true,
                Ok(mut p) => !p.verify(&mut |_| {}).unwrap().is_empty(),
            };
            assert!(found, "byte {at} ^ {flip:#x} not noticed");
        }
    }
}

/// Makes the hashes right again, so changed bytes reach the checks behind them.
fn resign(p: &mut [u8], toc: usize, toc_size: usize, names: usize, names_size: usize) {
    let names_hash = sha1(&p[names..names + names_size]);
    p[toc + 0x20..toc + 0x34].copy_from_slice(&names_hash);
    let root = sha1(&p[toc..toc + toc_size]);
    p[0x24..0x38].copy_from_slice(&root);
    let header = sha1(&p[..HEADER_HASHED]);
    p[HEADER_HASHED..HEADER_SIZE].copy_from_slice(&header);
}

#[test]
fn forged_fields_never_panic() {
    let (_, good) = build(&tiny(), 1);
    let h = Pack::open(good.clone()).unwrap().header().clone();
    let end = good.0[0].len();
    let (toc, names) = (end - 4096, end - 2048);
    let (toc_size, names_size) = (h.toc_size as usize, h.names_size as usize);
    let header_fields = 0x08..0x50;
    let spots = header_fields
        .chain(toc..toc + toc_size)
        .chain(names..names + names_size);
    let (mut refused, mut opened) = (0, 0);
    for at in spots {
        for change in [1u8, 2, 0x7F, 0x80, 0xFF] {
            let mut p = good.clone();
            p.0[0][at] = p.0[0][at].wrapping_add(change);
            resign(&mut p.0[0], toc, toc_size, names, names_size);
            match Pack::open(p) {
                Err(_) => refused += 1,
                Ok(mut p) => {
                    opened += 1;
                    p.verify(&mut |_| {}).unwrap();
                    for e in p.files().to_vec() {
                        p.read(&e, &mut std::io::sink()).unwrap();
                    }
                }
            }
        }
    }
    // Only harmless fields (types, sizes within a sector, tool version, chunk hashes) get through.
    assert!(refused > opened, "{refused} refused, {opened} opened");
}

#[test]
fn huge_sizes_are_refused_before_allocating() {
    let (_, good) = build(&tiny(), 1);
    let end = good.0[0].len();
    let h = Pack::open(good.clone()).unwrap().header().clone();
    let set = |fields: &[(usize, u32)]| {
        let mut p = good.clone();
        for (at, v) in fields {
            p.0[0][*at..at + 4].copy_from_slice(&v.to_le_bytes());
        }
        let (t, n) = (h.toc_size as usize, h.names_size as usize);
        resign(&mut p.0[0], end - 4096, t, end - 2048, n);
        Pack::open(p).unwrap_err()
    };
    let toc = end - 4096;
    for field in [
        0x0C,
        0x10,
        0x14,
        0x18,
        0x1C,
        0x20,
        toc + 4,
        toc + 8,
        toc + 12,
    ] {
        for v in [u32::MAX, 0x8000_0000, 0x1000_0000] {
            set(&[(field, v)]);
        }
    }
    assert!(matches!(set(&[(0x1C, u32::MAX)]), PackError::Invalid(_)));
    // Allowed by the cap, but the file isn't that long.
    assert!(matches!(
        set(&[(0x1C, MAX_TOC_SIZE)]),
        PackError::PartSize { .. }
    ));
    assert!(matches!(set(&[(0x08, 1)]), PackError::WrongVersion(1)));
    assert!(matches!(set(&[(0x08, 4)]), PackError::WrongVersion(4)));
}
