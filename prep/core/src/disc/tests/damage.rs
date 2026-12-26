//! Damage everywhere: a wrong byte or a missing end may give any error, but never a panic and never wrong data.

use super::*;

/// Runs a test on every dump, side by side: there are thousands of variants of each.
fn on_each(dumps: Vec<(String, Vec<u8>)>, test: impl Fn(&str, &[u8]) + Sync) {
    std::thread::scope(|s| {
        for (name, dump) in &dumps {
            s.spawn(|| test(name, dump));
        }
    });
}

/// The made-up disc in each format, small. The names are for messages.
fn dumps(made: &Made) -> Vec<(String, Vec<u8>)> {
    let mut all = vec![
        ("iso".to_string(), made.iso()),
        ("wbfs".into(), made.wbfs(&|_| false)),
    ];
    for method in [0, 2, 3, 4, 5] {
        all.push((
            format!("rvz {method}"),
            made.wia(&Wia {
                method,
                chunk: 0x8000,
                ..RVZ
            }),
        ));
    }
    let how = Wia {
        rvz: false,
        method: 1,
        chunk: 0x20_0000,
        packed: false,
        exceptions: 2,
    };
    all.push(("wia purge".into(), made.wia(&how)));
    all
}

struct Judge {
    target: Target,
    wanted: Report,
    key: Key,
}

impl Judge {
    fn new(made: &Made) -> Self {
        // No manifest: what a reader lets through has to be caught by the reader.
        let target = Target {
            manifest: None,
            image: None,
            ..target(made)
        };
        let key = key();
        let wanted = check(image(made.iso()), Some(&key), &target).unwrap();
        Judge {
            target,
            wanted,
            key,
        }
    }

    /// Whether the dump passed. If it did, everything read from it has to be right.
    fn look(&self, data: Vec<u8>, what: &dyn Fn() -> String) -> bool {
        match check(image(data), Some(&self.key), &self.target) {
            Ok(r) if r.proven => {
                assert_eq!(r.files, self.wanted.files, "{}", what());
                true
            }
            Ok(_) => true,
            Err(e) => {
                assert!(!e.to_string().is_empty());
                false
            }
        }
    }
}

#[test]
fn any_byte() {
    let made = Made::small();
    let judge = Judge::new(&made);
    on_each(dumps(&made), |name, dump| {
        // All of the headers, and a spread of the rest.
        let step = dump.len() / 300;
        let headers = (0..0x130).chain(0x300..0x320).chain(0x4_0000..0x4_0030);
        let partition =
            (PARTITION + 0x1BF..PARTITION + 0x1E4).chain(PARTITION + 0x2A4..PARTITION + 0x2C0);
        let spread = (0..300).map(|i| i * step + i % 7);
        for at in headers.chain(partition).chain(spread) {
            for change in [0x01, 0xFF] {
                let mut d = dump.to_vec();
                let Some(b) = d.get_mut(at) else { continue };
                *b ^= change;
                judge.look(d, &|| format!("{name}: byte {at:#x} ^ {change:#x}"));
            }
        }
    });
}

/// The header's own hashes catch most damage. A hostile file has them right.
#[test]
fn any_header_field_with_good_hashes() {
    let made = Made::small();
    let judge = Judge::new(&made);
    on_each(dumps(&made).split_off(2), |name, dump| {
        let part_at = u64::from_be_bytes(dump[0xE0..0xE8].try_into().unwrap()) as usize;
        let fields = (4..0x34).chain(0x48..0x124).chain(part_at..part_at + 0x30);
        for at in fields.step_by(4) {
            for value in [0, 1, 0x7FFF, 0x20_0000, 0x7FFF_FFFF, 0x8000_0000, u32::MAX] {
                let mut d = dump.to_vec();
                // Damaging the place of the table itself would send `rehash` astray.
                if (0xE0..0xE8).contains(&at) {
                    continue;
                }
                put32(&mut d, at, value);
                rehash(&mut d);
                judge.look(d, &|| format!("{name}: {value:#x} at {at:#x}"));
            }
        }
    });
}

/// Uncompressed tables, so that single group and region fields can be changed.
#[test]
fn any_table_field() {
    let made = Made::small();
    let judge = Judge::new(&made);
    let dump = made.wia(&Wia {
        method: 0,
        chunk: 0x8000,
        ..RVZ
    });
    let table =
        |at: usize| u64::from_be_bytes(dump[0x48 + at..0x50 + at].try_into().unwrap()) as usize;
    let fields = (table(0xB8)..table(0xB8) + 48).chain(table(0xC8)..dump.len());
    for at in fields.step_by(4) {
        for value in [0, 1, 0x7C00, 0x8000_0001, u32::MAX] {
            let mut d = dump.clone();
            put32(&mut d, at, value);
            judge.look(d, &|| format!("{value:#x} at {at:#x}"));
        }
    }
}

#[test]
fn any_length() {
    let made = Made::small();
    let judge = Judge::new(&made);
    on_each(dumps(&made), |name, dump| {
        let step = dump.len() / 150;
        let lengths = (0..150)
            .map(|i| i * step + i % 5)
            .chain(dump.len() - 20..dump.len());
        for len in lengths {
            let passed = judge.look(dump[..len].to_vec(), &|| format!("{name}: {len} bytes"));
            // An ISO or WBFS has the rest of the disc behind the game's files; the others end with what they need.
            let needed = name != "iso" && name != "wbfs";
            assert!(!(passed && needed), "{name}: {len} bytes");
        }
    });
}

/// The file table and disc header behind the hashes, as only a deliberately made disc would have them.
#[test]
fn any_file_table() {
    let made = Made::small();
    let t = Target {
        manifest: None,
        main_dol: None,
        ..target(&made)
    };
    let tables = [
        ("DATA/sys/fst.bin", made.fst.len()),
        ("DATA/sys/boot.bin", 0x440),
        ("DATA/sys/main.dol", 0x100),
    ];
    for (path, len) in tables {
        for at in 0..len {
            for value in [0, 1, 0x2F, 0x7F, 0xFF] {
                let mut f = made.folder();
                f.0.get_mut(path).unwrap()[at] = value;
                let _ = check(Input::Folder(Box::new(f)), None, &t);
            }
        }
    }
}

/// Compressed data that unpacks to nothing for ever, or to far more than it should.
#[test]
fn bombs() {
    let unpack = |method, stored: Vec<u8>, packed| {
        let piece = codec::Piece {
            method,
            offset: 0,
            len: stored.len() as u64,
            exception_lists: 1,
            packed,
        };
        let mut source = source::Source::new(Box::new(stored)).unwrap();
        codec::decode(&mut source, &piece, &mut [0; 0x8000], "test")
    };
    let zeros = vec![0; 1 << 22];
    let small =
        ruzstd::encoding::compress_to_vec(&zeros[..], ruzstd::encoding::CompressionLevel::Fastest);
    assert!(small.len() < 4096);
    assert!(unpack(codec::Method::Zstd, small.clone(), Some(0)).is_err());
    assert!(!unpack(codec::Method::Zstd, small, None).unwrap());
    let mut many = vec![0xFF; 1 << 17];
    assert!(unpack(codec::Method::None, many.clone(), None).is_err());
    many[..2].copy_from_slice(&[0x0D, 0x00]);
    assert!(unpack(codec::Method::None, many, None).unwrap());
}
