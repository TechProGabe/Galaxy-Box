//! Every reader, check and message, on discs made up in `make.rs`. Nothing here comes from a real disc.

mod damage;
mod make;

use std::io;

use make::{
    image, junk_by_the_book, key, noise, put32, rehash, Disc as Made, MemoryFolder, Wia, DATA,
    PARTITION,
};

use super::codec::Junk;
use super::*;
use crate::pack::sha1::{hex, sha1};

const RVZ: Wia = Wia {
    rvz: true,
    method: 5,
    chunk: 0x2_0000,
    packed: true,
    exceptions: 0,
};

fn target(made: &Made) -> Target {
    let iso = made.iso();
    let mut t = Target {
        disc_id: "RMGE01".into(),
        main_dol: Some(sha1(&made.dol)),
        image: Some((iso.len() as u64, sha1(&iso))),
        manifest: None,
    };
    let (disc, report) = validate(image(iso), Some(&key()), &t, &mut |_| {}).unwrap();
    t.manifest = Some(report.manifest(&disc));
    t
}

fn check(input: Input, key: Option<&Key>, target: &Target) -> Result<Report, DiscError> {
    validate(input, key, target, &mut |_| {}).map(|(_, report)| report)
}

fn every_wia() -> Vec<Wia> {
    let mut all = vec![RVZ];
    for method in [0, 2, 3, 4, 5] {
        for (chunk, packed) in [
            (0x8000, true),
            (0x2_0000, false),
            (0x20_0000, true),
            (0x40_0000, false),
        ] {
            all.push(Wia {
                rvz: true,
                method,
                chunk,
                packed,
                exceptions: 0,
            });
        }
    }
    for method in 0..5 {
        for (chunk, exceptions) in [(0x20_0000, 0), (0x40_0000, 3)] {
            all.push(Wia {
                rvz: false,
                method,
                chunk,
                packed: false,
                exceptions,
            });
        }
    }
    all.push(Wia {
        exceptions: 2,
        ..RVZ
    });
    all.push(Wia {
        exceptions: 1,
        method: 0,
        ..RVZ
    });
    all
}

#[test]
fn every_format_reads_the_same() {
    let made = Made::new();
    let target = target(&made);
    let manifest = target.manifest.clone().unwrap();
    let secret = key();
    let test = |name: String, input: Input, key: Option<&Key>| {
        let (mut disc, report) =
            validate(input, key, &target, &mut |_| {}).unwrap_or_else(|e| panic!("{name}: {e}"));
        assert_eq!(report.manifest(&disc), manifest, "{name}");
        assert_eq!(report.proven, name != "folder", "{name}");
        let notes: &[Note] = if name == "iso" {
            &[Note::ImageMatches]
        } else {
            &[]
        };
        assert_eq!(report.notes, notes, "{name}");
        assert_eq!(disc.main_dol().unwrap(), made.dol, "{name}");

        // The same bytes in pieces, out of order.
        const PIECE: usize = 77_777;
        assert_eq!(disc.files().len(), made.files.len());
        for (path, data) in made.files.iter().rev() {
            let i = disc.files().iter().position(|f| f.path == *path).unwrap();
            let mut read = vec![0; data.len()];
            for n in (0..data.len().div_ceil(PIECE)).rev() {
                let end = data.len().min((n + 1) * PIECE);
                let at = n * PIECE;
                disc.read_file(i, at as u64, &mut read[at..end]).unwrap();
            }
            assert!(read == *data, "{name}: {path}");
            assert!(disc.read_file(i, data.len() as u64, &mut [0]).is_err());
        }
    };
    let (made, test) = (&made, &test);
    std::thread::scope(|s| {
        s.spawn(|| test("iso".into(), image(made.iso()), Some(&secret)));
        s.spawn(|| test("wbfs".into(), image(made.wbfs(&|_| false)), Some(&secret)));
        s.spawn(|| {
            test(
                "folder".into(),
                Input::Folder(Box::new(made.folder())),
                None,
            )
        });
        // A few at a time, side by side.
        for some in every_wia().chunks(4) {
            let some = some.to_vec();
            s.spawn(move || {
                some.iter()
                    .for_each(|how| test(format!("{how:?}"), image(made.wia(how)), None))
            });
        }
    });
}

/// These change only if the made-up disc, the readers or the manifest's format change.
#[test]
fn golden_hashes() {
    let made = Made::new();
    let manifest = target(&made).manifest.unwrap();
    assert_eq!(
        hex(&sha1(&made.iso())),
        "2564bf52ad2e6401e495b8c57269f2fa2cfe0e30"
    );
    assert_eq!(
        hex(&sha1(manifest.to_json().as_bytes())),
        "e2aac255ed3b3aa8e7372f74a1fb5ed3183cb1f4"
    );
    let paths: Vec<_> = manifest.files.iter().map(|(p, _)| p.as_str()).collect();
    let sorted = [
        "Alpha.txt",
        "empty",
        "sub.arc",
        "Sub/deeper/words",
        "Sub/deeper/zeros",
        "Sub/Long.dat",
    ];
    assert_eq!(paths, sorted);
}

#[test]
fn manifest_round_trip() {
    let mut m = target(&Made::small()).manifest.unwrap();
    m.files[0].0 = "a \"quoted\" name".into();
    let json = m.to_json();
    assert_eq!(Manifest::from_json(&json).unwrap(), m);
    assert_eq!(Manifest::from_json(&json.replace('\n', "\r\n")).unwrap(), m);
    m.files.clear();
    assert_eq!(Manifest::from_json(&m.to_json()).unwrap(), m);

    let swap = |a: &str, b: &str| {
        Manifest::from_json(&json.replacen(a, b, 1))
            .unwrap_err()
            .to_string()
    };
    assert!(swap("\"format\": 1", "\"format\": 2").contains("another version"));
    assert!(swap("Sub/b.dat", "~").contains("isn't as the tool wrote it"));
    for end in 0..json.len() - 1 {
        assert!(Manifest::from_json(&json[..end]).is_err(), "{end}");
    }
}

/// Fails if the owner's manifest was added without building it in, or doesn't fit the tool.
#[test]
fn committed_manifest_is_used() {
    let file = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../manifest/rmge01.json");
    let target = Target::rmge01().unwrap();
    assert_eq!(
        file.exists(),
        target.manifest.is_some(),
        "prep/manifest/embed.rs has to say Some(include_str!(\"rmge01.json\")) once that file is there"
    );
    if let Some(m) = target.manifest {
        assert_eq!(m.disc_id, target.disc_id);
        assert_eq!(Some(m.main_dol.sha1), target.main_dol);
        assert!(!m.files.is_empty());
    }
}

#[test]
fn junk_generator() {
    let seed = noise("junk", 68);
    for skip in [0, 1, 2083, 2084, 2085, 0x7FFF] {
        let mut out = vec![0; 5000];
        Junk::new(seed.as_slice().try_into().unwrap(), skip as u64).fill(&mut out);
        assert!(out == junk_by_the_book(&seed, skip, 5000), "{skip}");
    }
}

/// Data from the reference encoders (liblzma, libbzip2 and libzstd), since the rest is written by the crates that read it.
#[test]
fn reference_encoders() {
    let text = [
        b"made-up words, ".repeat(9),
        vec![0; 40],
        b"and the end".to_vec(),
    ]
    .concat();
    let cases = [
        (codec::Method::Lzma(93, 1 << 16), "00369848be4c3bb4fe55dff0c6e8fc76282711513bd7769f9285dcb11989d13bc063d06463fffe881000"),
        (codec::Method::Lzma2(1 << 16), "e000b900245d00369848be4c3bb4fe55dff0c6e8fc76282711513bd7769f9285dcb11989d13bc05f8dacb000"),
        (codec::Method::Bzip2, "425a68393141592653592e005d7400002ed180400044062643de80200050a699189898815250d01a0d2aa67b50daf0d3c85a1d437bf50af21df30bfb432d78c4310c42d0d710a87e2ee48a70a1205c00bae8"),
        (codec::Method::Zstd, "28b52ffd20ba250100d86d6164652d757020776f7264732c2000616e642074686520656e64020070a550259d75"),
    ];
    for (method, stored) in cases {
        let stored: Vec<u8> = (0..stored.len() / 2)
            .map(|i| u8::from_str_radix(&stored[i * 2..i * 2 + 2], 16).unwrap())
            .collect();
        let piece = codec::Piece {
            method,
            offset: 0,
            len: stored.len() as u64,
            exception_lists: 0,
            packed: None,
        };
        let mut source = source::Source::new(Box::new(stored)).unwrap();
        let mut out = vec![0; text.len()];
        codec::decode(&mut source, &piece, &mut out, "test").unwrap();
        assert!(out == text, "{method:?}");
    }
}

/// Runs a check that has to fail, and gives the message without the parts every message shares.
fn fails(input: Input, key: Option<&Key>, target: &Target) -> String {
    check(input, key, target).unwrap_err().to_string()
}

fn has(message: String, parts: &[&str]) {
    for p in parts {
        assert!(message.contains(p), "{p:?} is not in: {message}");
    }
}

const CONVERT: &str = "choose Convert File, pick RVZ, and drop that in instead";

#[test]
fn says_what_was_dropped_in() {
    let t = target(&Made::small());
    let none = |data: &[u8]| fails(image(data.to_vec()), None, &t);
    has(none(b""), &["isn't a Wii disc image", "RVZ, ISO or WBFS"]);
    has(none(&noise("nothing", 5000)), &["isn't a Wii disc image"]);
    has(
        none(b"PK\x03\x04 and so on"),
        &["archive", "Unpack it first"],
    );
    has(none(b"7z\xBC\xAF\x27\x1C"), &["archive"]);
    has(none(b"\x01\xC0\x0B\xB1 and so on"), &["GCZ", CONVERT]);
    has(none(b"CISO and so on"), &["CISO", CONVERT]);

    let mut cube = vec![0; 0x1000];
    put32(&mut cube, 0x1C, 0xC233_9F3D);
    has(none(&cube), &["GameCube", "RMGE01"]);

    let mut nkit = Made::small().iso();
    nkit[0x200..0x204].copy_from_slice(b"NKIT");
    has(none(&nkit), &["NKit", "Make a new dump"]);

    let mut bare = Made::small().iso();
    bare[0x61] = 1;
    has(none(&bare), &["isn't encrypted the way", "Make a new dump"]);

    let mut empty = Made::small().iso();
    empty[0x4_0000..0x4_0020].fill(0);
    has(none(&empty), &["has no game on it"]);
}

#[test]
fn says_which_disc_it_is() {
    let t = target(&Made::small());
    let with_id = |id: &[u8; 6]| {
        let mut iso = Made::small().iso();
        iso[..6].copy_from_slice(id);
        // No key given: the wrong disc has to be named first.
        fails(image(iso), None, &t)
    };
    has(
        with_id(b"RMGP01"),
        &["European version", "USA disc, RMGE01"],
    );
    has(with_id(b"RMGJ01"), &["Japanese version"]);
    has(with_id(b"RMGK01"), &["Korean version"]);
    has(
        with_id(b"TEST01"),
        &["different game: Made-up disc (TEST01)"],
    );
    has(with_id(b"\xFF\n\x1B[1m"), &["(???[1m)"]);

    let mut folder = Made::small().folder();
    folder.0.get_mut("DATA/sys/boot.bin").unwrap()[3] = b'P';
    has(
        fails(Input::Folder(Box::new(folder)), None, &t),
        &["European version"],
    );

    let mut iso = Made::small().iso();
    iso[7] = 3;
    has(
        fails(image(iso.clone()), None, &t),
        &["revision 3", "needs revision 0", "Another copy"],
    );
    // Without a manifest nobody knows the revision yet, so the program decides.
    let mut open = t.clone();
    open.manifest = None;
    open.main_dol = Some([1; 20]);
    has(
        fails(image(iso), Some(&key()), &open),
        &["main.dol", "revision 3", "without patches"],
    );
}

#[test]
fn says_what_the_key_is_for() {
    let made = Made::small();
    let t = target(&made);
    let advice = &[
        "encrypted",
        "your own Wii's common key",
        "do without one: open it in Dolphin, right-click it",
        CONVERT,
    ];
    has(fails(image(made.iso()), None, &t), advice);
    has(fails(image(made.wbfs(&|_| false)), None, &t), advice);
    let wrong = Key::from_file(&noise("another", 16)).unwrap();
    has(
        fails(image(made.iso()), Some(&wrong), &t),
        &[
            "doesn't open this disc",
            "do without one: open it in Dolphin",
            CONVERT,
        ],
    );

    // As text too, and never shown.
    let digits: String = noise("outer", 16)
        .iter()
        .map(|b| format!("{b:02X}"))
        .collect();
    let grouped = |by: usize, before: &str, between: &str| {
        let groups = digits.as_bytes().chunks(by);
        let groups = groups.map(|g| format!("{before}{}", String::from_utf8_lossy(g)));
        groups.collect::<Vec<_>>().join(between).into_bytes()
    };
    // The backup of a console: the key is in the copy of its one-time memory.
    let mut backup = noise("a console", 1024);
    backup[0x114..0x124].copy_from_slice(&noise("outer", 16));
    for given in [
        format!("{digits}\r\n").into_bytes(),
        format!("\u{feff}{}", digits.to_lowercase()).into_bytes(),
        grouped(2, "", " "),
        grouped(2, "0x", ", "),
        grouped(8, "", "-"),
        backup,
    ] {
        let key = Key::from_file(&given).unwrap();
        check(image(made.iso()), Some(&key), &t).unwrap();
        assert_eq!(format!("{key:?}"), "Key(not shown)");
    }
    for bad in [&[][..], &[0; 15], &[0; 1023], &[b'g'; 32], &[b'0'; 33]] {
        has(
            Key::from_file(bad).unwrap_err().to_string(),
            &["32 characters", "keys.bin"],
        );
    }
}

#[test]
fn says_which_file_differs() {
    let made = Made::small();
    let t = target(&made);
    let against = |change: &dyn Fn(&mut Manifest)| {
        let mut t = t.clone();
        change(t.manifest.as_mut().unwrap());
        fails(image(made.wia(&RVZ)), None, &t)
    };
    has(
        against(&|m| m.files[1].1.sha1[0] ^= 1),
        &["isn't the same", "Sub/b.dat", "Copy it again"],
    );
    has(
        against(&|m| m.files[1].1.size += 1),
        &["wrong size: Sub/b.dat is 40000 bytes and should be 40001"],
    );
    has(
        against(&|m| drop(m.files.remove(1))),
        &["isn't on the original disc: Sub/b.dat"],
    );
    has(
        against(&|m| drop(m.files.pop())),
        &["isn't on the original disc: Sub/c"],
    );
    let extra = |name: &str| (name.to_string(), t.main_sum());
    has(against(&|m| m.files.insert(1, extra("B"))), &["missing: B"]);
    has(against(&|m| m.files.push(extra("Z"))), &["missing: Z"]);
}

impl Target {
    fn main_sum(&self) -> Sum {
        self.manifest.as_ref().unwrap().main_dol
    }
}

#[test]
fn folders() {
    let made = Made::small();
    let t = target(&made);
    let changed = |change: &dyn Fn(&mut MemoryFolder)| {
        let mut f = made.folder();
        change(&mut f);
        check(Input::Folder(Box::new(f)), None, &t).map_err(|e| e.to_string())
    };
    let moved = |from: &'static str, to: &'static str| {
        move |f: &mut MemoryFolder| {
            let old = std::mem::take(&mut f.0);
            f.0 = old
                .into_iter()
                .map(|(p, d)| (p.replacen(from, to, 1), d))
                .collect();
        }
    };
    // Dropped in with a folder around it, and only the game partition extracted.
    changed(&moved("", "My disc/")).unwrap();
    changed(&|f| {
        f.0.retain(|p, _| p.starts_with("DATA/"));
        moved("DATA/", "")(f);
    })
    .unwrap();

    let not = "isn't a complete extracted disc";
    has(
        changed(&|f| f.0.clear()).unwrap_err(),
        &[not, "Extract Entire Disc"],
    );
    has(
        changed(&|f| drop(f.0.remove("DATA/sys/boot.bin"))).unwrap_err(),
        &[not],
    );
    has(
        changed(&moved("UPDATE/", "Other/DATA/")).unwrap_err(),
        &[not],
    );
    has(
        changed(&|f| drop(f.0.remove("DATA/files/Sub/c"))).unwrap_err(),
        &["missing: Sub/c"],
    );
    has(
        changed(&|f| drop(f.0.remove("DATA/sys/main.dol"))).unwrap_err(),
        &["missing: sys/main.dol"],
    );
    let edit = |path: &'static str, change: &'static dyn Fn(&mut Vec<u8>)| {
        changed(&move |f| change(f.0.get_mut(path).unwrap())).unwrap_err()
    };
    has(
        edit("DATA/files/Sub/c", &|d| d.truncate(9)),
        &["wrong size: Sub/c is 9 bytes and should be 35000"],
    );
    has(
        edit("DATA/files/Sub/c", &|d| d[9] ^= 1),
        &["isn't the same", "Sub/c"],
    );
    has(
        edit("DATA/sys/main.dol", &|d| d.truncate(0x500)),
        &["damaged at: sys/main.dol"],
    );
    has(
        edit("DATA/sys/main.dol", &|d| d[0x500] ^= 1),
        &["main.dol", "isn't the one"],
    );
    has(
        edit("DATA/sys/fst.bin", &|d| d[12] = 7),
        &["damaged at: file table"],
    );
}

#[test]
fn unknown_compression_and_versions() {
    let t = target(&Made::small());
    let changed = |rvz: bool, change: &dyn Fn(&mut [u8])| {
        let mut f = Made::small().wia(&Wia {
            rvz,
            chunk: 0x20_0000,
            packed: false,
            method: 0,
            ..RVZ
        });
        change(&mut f);
        rehash(&mut f);
        fails(image(f), None, &t)
    };
    has(
        changed(true, &|f| put32(f, 0x4C, 9)),
        &["compression method", "number 9", CONVERT],
    );
    // Each format has one that the other doesn't.
    has(changed(true, &|f| put32(f, 0x4C, 1)), &["number 1"]);
    has(changed(false, &|f| put32(f, 0x4C, 5)), &["number 5"]);
    has(
        changed(true, &|f| put32(f, 8, 0x0123_0000)),
        &["newer program", "format 1.23"],
    );
    has(
        changed(true, &|f| put32(f, 0x4C, 3)),
        &["damaged at: compression settings"],
    );
}

#[test]
fn scrubbed_images() {
    let made = Made::new();
    let t = target(&made);
    let secret = key();
    let block = |offset: usize| offset / 0x2_0000;

    // Only unused space is gone: fine, and said.
    let spare = block(DATA + 100 * 0x8000);
    let wbfs = made.wbfs(&|i| i == spare);
    let report = check(image(wbfs), Some(&secret), &t).unwrap();
    assert_eq!((report.notes, report.proven), (vec![Note::Scrubbed], true));
    let mut iso = made.iso();
    iso[DATA + 100 * 0x8000..][..0x1_0000].fill(0);
    let hash = sha1(&iso);
    let report = check(image(iso), Some(&secret), &t).unwrap();
    assert_eq!(report.notes, [Note::Scrubbed, Note::ImageDiffers(hash)]);

    // A file is in there.
    let text = &["scrubbed", "data the game needs: Sub/Long.dat", "full dump"];
    let used = block(DATA + 8 * 0x8000);
    has(
        fails(image(made.wbfs(&|i| i == used)), Some(&secret), &t),
        text,
    );
    let mut iso = made.iso();
    iso[DATA + 8 * 0x8000..][..0x8000].fill(0);
    has(fails(image(iso), Some(&secret), &t), text);

    // An RVZ made from a scrubbed image has exceptions where its hashes don't fit.
    let mut scrubbed = Made::new();
    let from = 100 * crypt::SECTOR_DATA;
    scrubbed.data[from..from + 1000].fill(0);
    let how = Wia {
        packed: false,
        chunk: 0x20_0000,
        ..RVZ
    };
    has(fails(image(scrubbed.wia(&how)), None, &t), &["damaged at"]);
    let report = check(
        image(scrubbed.wia(&Wia {
            exceptions: 1,
            ..how
        })),
        None,
        &t,
    )
    .unwrap();
    assert_eq!((report.notes, report.proven), (vec![Note::Unproven], false));
}

#[test]
fn damaged_and_cut_short() {
    let made = Made::new();
    let t = target(&made);
    let secret = key();
    let iso = made.iso();
    let again = "Copy it again from where you saved it, or make a new dump";
    let flipped = |at: usize| {
        let mut f = iso.clone();
        f[at] ^= 0x10;
        fails(image(f), Some(&secret), &t)
    };
    has(
        flipped(DATA + 8 * 0x8000 + 0x5000),
        &["damaged at: Sub/Long.dat", again],
    );
    // In the hashes, and in the table they lead to.
    has(
        flipped(DATA + 8 * 0x8000 + 0x300),
        &["damaged at: Sub/Long.dat"],
    );
    has(
        flipped(PARTITION + 0x8000),
        &["damaged at: partition header"],
    );
    let cut = |len: usize| fails(image(iso[..len].to_vec()), Some(&secret), &t);
    has(
        cut(DATA + 20 * 0x8000),
        &["cut short", again, "several parts"],
    );
    has(cut(0x3_0000), &["cut short"]);

    let rvz = made.wia(&RVZ);
    has(
        fails(image(rvz[..rvz.len() - 1].to_vec()), None, &t),
        &["cut short", again],
    );
    let mut f = rvz;
    f[0x60] ^= 1;
    has(fails(image(f), None, &t), &["damaged at: file header"]);

    // Everything the game needs is there, so a missing end is only mentioned.
    let report = check(image(iso[..iso.len() - 1].to_vec()), Some(&secret), &t).unwrap();
    assert_eq!(report.notes, [Note::NotAFullImage]);
}

/// Works up to a point and then fails like a pulled drive.
struct Pulled(Vec<u8>, u32);

impl ReadAt for Pulled {
    fn size(&mut self) -> io::Result<u64> {
        self.0.size()
    }

    fn read_at(&mut self, offset: u64, buf: &mut [u8]) -> io::Result<()> {
        self.1 = self.1.checked_sub(1).ok_or(io::ErrorKind::Interrupted)?;
        self.0.read_at(offset, buf)
    }
}

#[test]
fn a_lost_drive_is_not_a_damaged_dump() {
    let made = Made::new();
    let t = target(&made);
    for method in [0, 2, 3, 4, 5] {
        let rvz = made.wia(&Wia { method, ..RVZ });
        for reads in 0..3 {
            let input = Input::Image(Box::new(Pulled(rvz.clone(), reads)));
            match check(input, None, &t) {
                Ok(_) => assert!(reads > 0),
                Err(e) => has(
                    e.to_string(),
                    &["couldn't read the dump", "still connected"],
                ),
            }
        }
    }
}

#[test]
fn notes_and_progress() {
    let made = Made::small();
    let mut t = target(&made);
    let mut seen = Vec::new();
    validate(image(made.iso()), Some(&key()), &t, &mut |p| seen.push(p)).unwrap();
    assert!(seen
        .windows(2)
        .all(|w| w[0].done <= w[1].done && w[0].total == w[1].total));
    let last = seen.last().unwrap();
    assert_eq!(
        (last.done, last.total),
        (made.iso().len() as u64, last.done)
    );

    t.manifest = None;
    let report = check(image(made.wia(&RVZ)), None, &t).unwrap();
    has(
        report.notes[0].to_string(),
        &[
            "Skipped: comparing each file",
            "no list of the disc's files yet",
        ],
    );
    t.image = Some((made.iso().len() as u64, [0; 20]));
    let report = check(image(made.iso()), Some(&key()), &t).unwrap();
    let hash = hex(&sha1(&made.iso()));
    has(
        report.notes[1].to_string(),
        &[&hash, "were checked one by one"],
    );
    for (note, part) in [
        (Note::Unproven, "changed before it was converted"),
        (Note::Scrubbed, "own files are all there"),
        (Note::NotAFullImage, "isn't the size of a full disc"),
        (Note::ImageMatches, "matches the known hash"),
    ] {
        has(note.to_string(), &[part]);
    }
}
