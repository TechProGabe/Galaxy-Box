use std::collections::BTreeMap;
use std::io;

use super::*;
use crate::conv::snd::tests::made;
use crate::disc::{validate, Folder, Input as Dump, Target};

/// An extracted disc held in memory, with every file in the root or one folder down.
struct Made(BTreeMap<String, Vec<u8>>);

impl Folder for Made {
    fn list(&mut self) -> io::Result<Vec<(String, u64)>> {
        Ok(self
            .0
            .iter()
            .map(|(p, d)| (p.clone(), d.len() as u64))
            .collect())
    }

    fn read_at(&mut self, path: &str, offset: u64, buf: &mut [u8]) -> io::Result<()> {
        let from = offset as usize;
        let data = self.0.get(path).and_then(|d| d.get(from..from + buf.len()));
        buf.copy_from_slice(data.ok_or(io::ErrorKind::UnexpectedEof)?);
        Ok(())
    }
}

fn disc(files: &[(&str, &[u8])]) -> Disc {
    let mut folders: BTreeMap<&str, Vec<(&str, usize)>> = BTreeMap::new();
    let mut made = BTreeMap::new();
    for (path, data) in files {
        let (folder, name) = path.rsplit_once('/').unwrap_or(("", path));
        folders.entry(folder).or_default().push((name, data.len()));
        made.insert(format!("DATA/files/{path}"), data.to_vec());
    }
    // Entries of the file table: kind and name offset, then two numbers.
    let count = 1 + folders.keys().filter(|f| !f.is_empty()).count() + files.len();
    let mut entries = vec![[1 << 24, 0, count as u32]];
    let mut names = Vec::new();
    let mut name = |n: &str| {
        let at = names.len() as u32;
        names.extend(n.bytes().chain([0]));
        at
    };
    // The root's own files first.
    for (folder, inside) in &folders {
        if !folder.is_empty() {
            let end = entries.len() + 1 + inside.len();
            entries.push([1 << 24 | name(folder), 0, end as u32]);
        }
        for (file, size) in inside {
            entries.push([name(file), 0, *size as u32]);
        }
    }
    let mut fst: Vec<u8> = entries
        .iter()
        .flatten()
        .flat_map(|w| w.to_be_bytes())
        .collect();
    fst.extend(&names);
    fst.resize(fst.len().next_multiple_of(4), 0);
    let mut boot = vec![0; 0x440];
    boot[..6].copy_from_slice(b"TEST01");
    boot[0x18..0x1C].copy_from_slice(&0x5D1C_9EA3u32.to_be_bytes());
    boot[0x428..0x42C].copy_from_slice(&(fst.len() as u32 / 4).to_be_bytes());
    let mut dol = vec![0; 0x100];
    dol[2] = 1;
    made.insert("DATA/sys/boot.bin".into(), boot);
    made.insert("DATA/sys/fst.bin".into(), fst);
    made.insert("DATA/sys/main.dol".into(), dol);
    let target = Target {
        disc_id: "TEST01".into(),
        main_dol: None,
        image: None,
        manifest: None,
    };
    let dump = Dump::Folder(Box::new(Made(made)));
    validate(dump, None, &target, &mut |_| {}).unwrap().0
}

/// A table of one string column and one row, as on the disc.
fn table(text: &[u8], column_type: u8) -> Vec<u8> {
    let mut out = Vec::new();
    for v in [1u32, 1, 28, 4, 0x1234_5678, 0xFFFF_FFFF] {
        out.extend(v.to_be_bytes());
    }
    out.extend([0, 0, 0, column_type]);
    out.extend(0u32.to_be_bytes());
    out.extend(text);
    out.push(0);
    out
}

const CHECKED: Checked = Checked {
    right_disc: false,
    proven: false,
};

/// Fails the way a converter that quotes the file would.
struct Quoting;

impl Converter for Quoting {
    fn name(&self) -> &'static str {
        "quoting"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["quote", "crash"])
    }

    fn convert(&self, input: &Input, _: &mut Emit) -> Result<(), ConvertError> {
        let text = String::from_utf8_lossy(input.data);
        assert!(!input.has_extension(&["crash"]), "{text}");
        Err(input.bad(
            self.name(),
            format!("texture 3 ({text}): \"{text}\" at 0x1a4, value 918273 [{text}]"),
        ))
    }
}

#[test]
fn no_content_in_the_report_and_no_stop_at_errors() {
    let good = table(b"MARKERTABLE", 6);
    let bad = table(b"MARKERBROKEN", 99);
    let mut disc = disc(&[
        ("a.unknown", b"MARKERUNKNOWN"),
        ("b.quote", b"MARKERQUOTE"),
        ("c.crash", b"MARKERCRASH"),
        ("Data/bad.bcsv", &bad),
        ("Data/good.bcsv", &good),
        ("Data/other.quote", b"MARKERQUOTE2"),
        ("HomeButton2/home.csv", b"MARKERHOME"),
        ("opening.bnr", b"MARKERBANNER"),
    ]);
    let mut converters = CONVERTERS.to_vec();
    converters.push(&Quoting);
    let scenes = SceneList::parse("3 data/good.bcsv").unwrap();
    let census = Census::take_with(&converters, &mut disc, &scenes, &mut |_, _| {}).unwrap();
    let report = census.report(CHECKED);
    let all = report.clone() + &census.states();
    assert!(!all.contains("MARKER"), "{all}");
    assert!(!all.contains("918273"), "{all}");
    // Every failure, the unknown file, both quoting ones, the crash, the table and the made-up program.
    assert_eq!(census.errors(), 6, "{report}");
    assert_eq!(census.skipped(), 2);
    for wanted in [
        "- `a.unknown`",
        "- `b.quote`",
        "- `Data/other.quote`",
        "- `c.crash`",
        "- `Data/bad.bcsv`",
        "- `main.dol`",
        "| `HomeButton2/home.csv` | 10 |",
        "| `.quote` | 2 | 23 | 12 |",
        "| `opening.bnr` | 12 |",
        "| table | 1 |",
        "| 3 | 1 |",
        "`.quote`, quoting: texture # …: … at #, value # … (paths: 2)",
    ] {
        assert!(report.contains(wanted), "{wanted} not in {report}");
    }
    assert_eq!(report, census.report(CHECKED));
    // Only what converted, on the CPU's side rounded up to 32.
    let size = good.len();
    let line = format!("{size} {} 0 Data/good.bcsv", size.next_multiple_of(32));
    let loaded = census.loaded();
    assert_eq!(loaded.lines().skip(1).collect::<Vec<_>>(), [line]);
}

#[test]
fn errors_inside_archives_are_all_found() {
    /// Stands in for an archive: two files inside, each with the data of the whole.
    struct Two;
    impl Converter for Two {
        fn name(&self) -> &'static str {
            "two"
        }
        fn matches(&self, input: &Input) -> bool {
            input.has_extension(&["two"])
        }
        fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
            for name in ["x.nope", "y.nope"] {
                let path = format!("{}/{name}", input.path);
                crate::conv::convert(&input.nested(&path, input.data)?, emit)?;
            }
            Ok(())
        }
    }
    let mut disc = disc(&[("a.two", b"data")]);
    let mut converters = CONVERTERS.to_vec();
    converters.push(&Two);
    let census = Census::take_with(
        &converters,
        &mut disc,
        &SceneList::default(),
        &mut |_, _| {},
    );
    let report = census.unwrap().report(CHECKED);
    assert!(
        report.contains("- `a.two/x.nope`\n- `a.two/y.nope`"),
        "{report}"
    );
}

/// The archive itself is tested in `rarc.rs`.
#[test]
fn files_left_out_of_archives_are_counted_and_named() {
    let mut disc = disc(&[("ObjectData/a.arc", b"MARKER"), ("b.unknown", b"x")]);
    struct One;
    impl Converter for One {
        fn name(&self) -> &'static str {
            "one"
        }
        fn matches(&self, input: &Input) -> bool {
            input.has_extension(&["arc"])
        }
        fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
            let path = "objectdata/a.arc/collisionversion";
            crate::conv::convert(&input.nested(path, input.data)?, emit)
        }
    }
    let mut converters = CONVERTERS.to_vec();
    converters.push(&One);
    let scenes = SceneList::default();
    let census = Census::take_with(&converters, &mut disc, &scenes, &mut |_, _| {}).unwrap();
    let report = census.report(CHECKED);
    // `b.unknown` and the made-up program.
    assert_eq!((census.unused(), census.errors()), (1, 2), "{report}");
    for wanted in [
        "| files left out of archives | 1 |",
        "| `objectdata/*.arc/collisionversion` | 1 | 6 |",
        "- `objectdata/a.arc/collisionversion`",
    ] {
        assert!(report.contains(wanted), "{wanted} not in {report}");
    }
}

/// The sound of the made-up packs: one bank with two files. `disc` makes folders one deep only.
#[test]
fn samples_of_banks_and_stages() {
    let (archive, waves) = made::archive("AudioRes/Stream/Made.ast");
    let mut files = vec![("AudioRes/SMR.szs", archive.as_slice())];
    let paths: Vec<_> = waves
        .iter()
        .map(|(name, _)| format!("Waves/{name}"))
        .collect();
    files.extend(
        paths
            .iter()
            .map(String::as_str)
            .zip(waves.iter().map(|w| w.1.as_slice())),
    );
    let count = |files: &[(&str, &[u8])]| {
        let list = SceneList::default();
        Census::take(&mut disc(files), &list, &mut |_, _| {}).unwrap()
    };
    let census = count(&files);
    let all: Vec<_> = census.sounds.files.iter().collect();
    // 4,000 samples and more to the loop's end, 3,000, and one short period; then 700 and 2,112.
    assert_eq!(
        all.iter()
            .map(|f| (f.bank, f.number, f.waves))
            .collect::<Vec<_>>(),
        [(0, 0, 3), (0, 1, 2)]
    );
    assert_eq!((all[1].longest, all[1].bytes), (33 * 36, (11 + 33) * 36));
    for f in &all {
        assert_eq!(census.sounds.size(f), Some(f.bytes));
        assert!(f.longest < f.bytes);
    }
    assert_eq!((census.sounds.disagree(), census.sounds.unreadable), (0, 0));
    // Its banks of instruments, by the rules of the console's check.
    assert_eq!((census.sounds.banks.len(), census.sounds.corrected), (2, 1));
    for bank in &census.sounds.banks {
        assert!(bank.wrong.is_empty() && bank.parts.len() == 4, "{bank:?}");
        assert!(bank.used <= bank.size && bank.size <= bank.room, "{bank:?}");
    }
    let sum = all[0].bytes + all[1].bytes;
    let report = census.report(CHECKED);
    for wanted in [
        format!("| 0 | 1 | `made2_0.aw` | {} | 2 | 1188 |", all[1].bytes),
        // Nine banks that are always there and the player's aren't on this disc.
        format!("| CocoonExGalaxy | * |  | {sum} | {sum} | 1% | 10 banks missing |"),
        format!("| OceanRingGalaxy | 4 | 9 10 14 40 | {sum} | {sum} | 1% | 14 banks missing |"),
    ] {
        assert!(report.contains(&wanted), "{wanted} not in {report}");
    }

    files.pop();
    let census = count(&files);
    let report = census.report(CHECKED);
    assert!(
        report.contains("| 0 | 1 | `made2_0.aw` | missing | 2 | 1188 |"),
        "{report}"
    );

    // Damaged tables are counted, and never a crash.
    let good = crate::conv::snd::Archive;
    let mut converted = Vec::new();
    let input = Input::new("audiores/smr.szs", &archive);
    let keep = &mut |o: Output| {
        converted = o.data;
        Ok(())
    };
    good.convert(&input, keep).unwrap();
    let mut sounds = sound::Sounds::default();
    for at in (4..converted.len().min(4096)).step_by(4) {
        for value in [0u32, 0x7FFF_FFFF, 0xFFFF_FFFF] {
            let mut bad = converted.clone();
            bad[at..at + 4].copy_from_slice(&value.to_le_bytes());
            sounds.add("audiores/smr.szs", &bad);
        }
        sounds.add("audiores/smr.szs", &converted[..at]);
    }
    assert!(sounds.unreadable > 100, "{}", sounds.unreadable);
}

#[test]
fn messages_lose_quotes_and_numbers() {
    let scrubbed = scrub("TEX1: texture 3 (a) b): 12x8 at 0x1f, I4 'q'");
    assert_eq!(scrubbed, "TEX1: texture # …: # at #, I4 …");
    assert_eq!(scrub("open ( never closed"), "open ");
}

#[test]
fn a_material_becomes_a_state() {
    // A converted model with one `MAT3` block: one material, one stage.
    let init_at = 0x84;
    let tables = init_at + 0x14C;
    let mut block = vec![0; tables];
    block[..4].copy_from_slice(b"3TAM");
    block[8] = 1;
    block[init_at..].fill(0xFF);
    let put = |b: &mut Vec<u8>, at: usize, v: u32| b[at..at + 4].copy_from_slice(&v.to_le_bytes());
    put(&mut block, 0x0C, init_at as u32);
    let table = |block: &mut Vec<u8>, header: usize, record: &[u8]| {
        let at = block.len() as u32;
        put(block, header, at);
        block.extend(record);
    };
    table(&mut block, 0x10, &[0, 0]);
    table(&mut block, 0x58, &[1]);
    let stage = [
        0xFF, 15, 8, 10, 15, 0, 0, 0, 1, 0, 7, 4, 5, 7, 0, 0, 0, 1, 0, 0,
    ];
    table(&mut block, 0x5C, &stage);
    table(&mut block, 0x4C, &[0, 0, 4, 0]);
    block[init_at + 4] = 0;
    block[init_at + 0x9C] = 0x0C;
    block[init_at + 0xAC] = 0x1C;
    // Depth mode: none given, so the default.
    for column in [0xBC, 0xE4] {
        block[init_at + column..init_at + column + 2].fill(0);
    }
    let size = block.len() as u32;
    put(&mut block, 4, size);
    let mut model = vec![0; 0x20];
    model[0x0C] = 1;
    model.extend(block);
    let mut materials = tev::Materials::default();
    materials.add(&model);
    assert_eq!((materials.count, materials.unreadable), (1, 0));
    let states = materials.states();
    assert_eq!(materials.drawn_and_bent_by, 0);
    let line = states.lines().nth(1).unwrap();
    // "modulate" in tests/tev/materials.txt, written by the C++ side.
    let modulate = "010e77000000000003000000000000008ffa47750010100c1c0004e4e4000000";
    assert_eq!(line, format!("{modulate} 1 material"));

    // Its one stage draws map 0. Now an indirect stage bends that by a map, too.
    for (map, count) in [(1, 0), (0, 1)] {
        let mut bending = model[0x20..].to_vec();
        let at = bending.len() as u32;
        put(&mut bending, 0x18, at);
        let mut indirect = [0u8; 0x138];
        (indirect[0], indirect[1], indirect[5], indirect[0x7B]) = (1, 1, map, 1);
        bending.extend(indirect);
        let size = bending.len() as u32;
        put(&mut bending, 4, size);
        let mut materials = tev::Materials::default();
        materials.add(&[&model[..0x20], &bending[..]].concat());
        assert_eq!(
            (materials.unreadable, materials.drawn_and_bent_by),
            (0, count)
        );
    }
}

/// The whole way from a disc to the report: textures that an animation puts on a map that an indirect stage reads.
#[test]
fn animated_offsets_are_counted() {
    use crate::conv::j3d::tests::{bending_model, texture_animation};
    use crate::conv::rarc::tests::{rarc, Node::File};
    let (model, material, map) = bending_model();
    let track = |map| texture_animation(&material, map, &[0, 1]);
    let whole = rarc(&[File(b"a.bdl", model), File(b"a.btp", track(map))]);
    let other = rarc(&[File(b"b.btp", track(map)), File(b"c.btp", track(map + 1))]);
    let mut disc = disc(&[("ObjectData/a.arc", &whole), ("ObjectData/b.arc", &other)]);
    let census = Census::take(&mut disc, &SceneList::default(), &mut |_, _| {}).unwrap();
    let report = census.report(CHECKED);
    let line = report.lines().find(|l| l.contains("(.btp)")).unwrap();
    for words in [
        "3 tracks. 1 of them put 2 textures",
        "1 pairs of an animation",
        "1 materials, 1 of them with an indirect stage; 1 tracks have",
        "0 files could not be read",
    ] {
        assert!(line.contains(words), "{words}: {line}");
    }
    assert!(census.bends().contains("b.arc/b.btp"), "{}", census.bends());
}
