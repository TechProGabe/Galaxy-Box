//! Makes up the discs that `test_page.mjs` drops on the page, with P02's disc writer. Nothing here is from a real disc.
//!
//! With `GXB_WEB_DISCS` set to a folder, writes them there; `GXB_WEB_BIG=<MB>` makes one big disc instead of the small
//! ones. Without, only checks that they do what the page's tests need.

use std::fs;
use std::path::Path;

use gxprep_core::conv::Companions;
use gxprep_core::disc::{validate, Folder as _, Input, Key, Target};
use gxprep_core::pack::sha1::{hex, sha1};
use gxprep_core::pack::SceneList;
use gxprep_core::plan::{self, Planned, Source};
use gxprep_web::steps;

#[allow(dead_code)]
#[path = "../../prep/core/src/disc/crypt.rs"]
pub mod crypt;
#[allow(dead_code)]
#[path = "../../prep/core/src/disc/tests/make.rs"]
mod make;
#[allow(dead_code)]
#[path = "../fixtures/gen/src/wii/sound.rs"]
mod sound;

// What those two find under these names inside the core.
use gxprep_core::disc::DiscError;
mod source {
    pub fn is_zero(data: &[u8]) -> bool {
        data.iter().all(|b| *b == 0)
    }
}
mod disc {
    pub use crate::crypt;
    pub use gxprep_core::disc::{Folder, Input, Key};
}
mod pack {
    pub use gxprep_core::pack::sha1;
}

use make::{noise, Disc, Wia};

type File = (&'static str, Vec<u8>);

fn words(out: &mut Vec<u8>, values: &[u32]) {
    values.iter().for_each(|v| out.extend(v.to_be_bytes()));
}

/// A table with two columns of numbers.
fn table(name: &str, rows: usize) -> Vec<u8> {
    let mut out = Vec::new();
    words(&mut out, &[rows as u32, 2, 40, 8]);
    words(&mut out, &[0x1234, u32::MAX, 0, 0x5678, u32::MAX, 4 << 16]);
    out.extend(noise(name, rows * 8));
    out
}

/// A movie with one long frame of noise.
fn movie(name: &str, size: usize) -> Vec<u8> {
    let mut out = b"THP\0".to_vec();
    let frame = size as u32;
    words(&mut out, &[0x11000, frame, 0, 30f32.to_bits(), 1, frame]);
    words(&mut out, &[frame, 0x30, 0, 0x50, 0x50, 1]);
    out.extend([0xFF; 16]);
    out[0x34] = 0;
    words(&mut out, &[640, 368, 0]);
    assert_eq!(out.len(), 0x50);
    words(&mut out, &[frame, frame, frame - 12]);
    out.extend(noise(name, size - 12));
    out
}

/// A square RGBA8 picture: smooth, so that it isn't all noise, but no two alike.
fn picture(name: &str, side: usize) -> Vec<u8> {
    let mut out = vec![6, 2];
    out.extend((side as u16).to_be_bytes().repeat(2));
    out.extend([1, 1, 0, 0, 0, 0]);
    words(&mut out, &[0, 0, 0x0101_0000, 0x0100_0000, 32]);
    let seed = noise(name, 4);
    out.extend((0..side * side * 4).map(|i| (i / 64) as u8 ^ (i / 4096) as u8 ^ seed[i / 32 % 4]));
    out
}

/// Compressed in name only: every byte is stored.
fn yaz0(data: &[u8]) -> Vec<u8> {
    let mut out = b"Yaz0".to_vec();
    words(&mut out, &[data.len() as u32, 0, 0]);
    for eight in data.chunks(8) {
        out.push(0xFF);
        out.extend(eight);
    }
    out
}

/// An archive with all files in its root folder.
fn archive(files: &[File]) -> Vec<u8> {
    let hash = |name: &str| {
        let add = |h: u16, b: u8| h.wrapping_mul(3).wrapping_add(b as u16);
        name.bytes().fold(0, add) as u32
    };
    let (mut entries, mut names, mut data) = (Vec::new(), b"root\0".to_vec(), Vec::new());
    let mut entry = |id: usize, name: &str, kind: u32, at: usize, size: usize| {
        words(
            &mut entries,
            &[
                (id as u32) << 16 | hash(name),
                kind << 24 | names.len() as u32,
            ],
        );
        words(&mut entries, &[at as u32, size as u32, 0]);
        names.extend(name.bytes().chain([0]));
    };
    for (i, (name, d)) in files.iter().enumerate() {
        entry(i, name, 0x11, data.len(), d.len());
        data.extend(d);
        data.resize(data.len().next_multiple_of(32), 0);
    }
    entry(0xFFFF, ".", 2, 0, 16);
    entry(0xFFFF, "..", 2, u32::MAX as usize, 16);
    names.resize(names.len().next_multiple_of(32), 0);

    let count = files.len() as u32 + 2;
    let names_at = 32 + 16 + entries.len().next_multiple_of(32);
    let data_at = (names_at + names.len()).next_multiple_of(32);
    let mut out = b"RARC".to_vec();
    let size = (data_at + 32 + data.len()) as u32;
    words(&mut out, &[size, 32, data_at as u32, data.len() as u32]);
    words(&mut out, &[0, 0, 0, 1, 32, count, 48]);
    words(&mut out, &[names.len() as u32, names_at as u32]);
    words(&mut out, &[count << 16 | 0x100, 0]);
    out.extend(b"ROOT");
    words(&mut out, &[0, hash("root") << 16 | count, 0]);
    out.extend(entries);
    out.resize(32 + names_at, 0);
    out.extend(names);
    out.resize(32 + data_at, 0);
    out.extend(data);
    out
}

fn small_files() -> Vec<File> {
    let inner = archive(&[
        ("a.bti", picture("inner", 64)),
        ("b.bcsv", table("in", 500)),
    ]);
    let mut files: Vec<File> = vec![
        ("AlphaData/Table.bcsv", table("alpha", 3000)),
        ("AlphaData/jmp/Info", table("info", 20)),
        ("Movies/Intro.thp", movie("intro", 1_500_000)),
        ("ObjectData/Big.arc", {
            let list: Vec<File> = vec![
                ("one.bti", picture("one", 256)),
                ("two.bti", picture("two", 128)),
                ("nested.arc", yaz0(&inner)),
                ("words.tbl", table("words", 9000)),
            ];
            yaz0(&archive(&list))
        }),
        ("Zeta.bcsv", table("zeta", 1)),
        // Left out of the pack on purpose.
        ("opening.bnr", noise("banner", 3000)),
    ];
    // Wave files, which can only be converted with what stands in the archive.
    let (archive, waves) = sound::archive("AudioRes/Stream/Made.ast");
    files.push(("AudioRes/SMR.szs", yaz0(&archive)));
    files.push(("AudioRes/Stream/Made.ast", sound::made_stream()));
    for (name, data) in waves {
        files.push((format!("AudioRes/Waves/{name}").leak(), data));
    }
    // Enough small ones that several workers finish out of order.
    for i in 0..40 {
        let name: &'static str = format!("Many/File{i:02}.bti").leak();
        files.push((name, picture(name, if i % 7 == 0 { 256 } else { 32 })));
    }
    files
}

fn big_files(mb: usize) -> Vec<File> {
    let mut files = small_files();
    files.push(("Movies/Long.thp", movie("long", 90_000_000)));
    let mut left = (mb * 1_000_000).saturating_sub(100_000_000);
    for i in 0.. {
        if left == 0 {
            break;
        }
        let size = left.min(10_000_000);
        left -= size;
        let name: &'static str = format!("Stage/S{i:03}.arc").leak();
        let list = [
            ("sky.bti", picture(name, 512)),
            ("m.thp", movie(name, size - size / 8)),
        ];
        files.push((name, archive(&list)));
    }
    files
}

const RVZ: Wia = Wia {
    rvz: true,
    method: 5,
    chunk: 0x2_0000,
    packed: true,
    exceptions: 0,
};

fn disc(mut files: Vec<File>) -> Disc {
    files.sort_by_key(|(path, _)| path.to_ascii_lowercase());
    let size: usize = files.iter().map(|(_, d)| d.len() + 0x40).sum();
    Disc::with(files, size / 0x7C00 + 4)
}

fn write_tree<D: AsRef<[u8]>>(root: &Path, files: &[(String, D)]) {
    for (path, data) in files {
        let to = root.join(path);
        fs::create_dir_all(to.parent().unwrap()).unwrap();
        fs::write(to, data).unwrap();
    }
}

fn write_all(to: &Path, made: &Disc, big: bool) {
    let put = |name: &str, data: &[u8]| fs::write(to.join(name), data).unwrap();
    fs::create_dir_all(to).unwrap();
    for (path, data) in &made.files {
        write_tree(&to.join("files"), &[(path.to_string(), data)]);
    }
    put("dol.sha1", hex(&sha1(&made.dol)).as_bytes());
    put("test.key", &noise("outer", 16));
    // A full disc isn't held in memory once more.
    let mut file = fs::File::create(to.join("disc.iso")).unwrap();
    made.write_iso(&mut file).unwrap();
    if made.data.len() < 1 << 30 {
        put("disc.rvz", &made.wia(&RVZ));
    }
    if big {
        return;
    }
    let mut iso = made.iso();
    put("wrong.key", &noise("another", 16));
    put("short.iso", &iso[..iso.len() / 2]);
    let mut folder = made.folder();
    let list = folder.list().unwrap().into_iter();
    let list = list.map(|(path, _)| (path.clone(), folder.0[&path].clone()));
    write_tree(&to.join("extracted"), &list.collect::<Vec<_>>());

    // One byte in the middle of the movie, past the hashes at the start of its sector.
    let movie = &made.files.iter().find(|f| f.0.ends_with("Intro.thp"));
    let sought = &movie.unwrap().1[700_000..700_064];
    let at = made.data.windows(64).position(|w| w == sought).unwrap();
    let at = make::DATA + at / 0x7C00 * 0x8000 + 0x400 + at % 0x7C00;
    iso[at] ^= 1;
    put("damaged.iso", &iso);
    iso[at] ^= 1;
    // The disc's name is not encrypted, so this needs nothing else.
    iso[3] = b'P';
    put("european.iso", &iso);

    // Like a file of a kind that no converter knows.
    let mut files = small_files();
    files.push(("Movies/Strange.xyz", b"what is this".to_vec()));
    put("unknown.rvz", &disc(files).wia(&RVZ));
}

#[test]
fn discs() {
    let big = std::env::var("GXB_WEB_BIG").ok();
    let made = match &big {
        Some(mb) => disc(big_files(mb.parse().unwrap())),
        None => disc(small_files()),
    };
    if let Some(to) = std::env::var_os("GXB_WEB_DISCS") {
        write_all(Path::new(&to), &made, big.is_some());
    }
    if big.is_some() {
        return;
    }

    // The page's steps, without the page.
    let mut target: Target = steps::target(Some(sha1(&made.dol))).unwrap();
    target.image = None;
    let key = Key::from_file(&noise("outer", 16)).unwrap();
    let input = Input::Image(Box::new(made.iso()));
    let (mut disc, report) = validate(input, Some(&key), &target, &mut |_| {}).unwrap();
    let (line, notes) = steps::describe(&disc, &report);
    assert!(
        line.starts_with("Made-up disc (RMGE01, revision 0), ISO, "),
        "{line}"
    );
    // Only that there is no list of files yet, and not even that once there is one: it doesn't fit this disc.
    assert_eq!(notes.len(), 1, "{notes:?}");
    // A real disc's program goes through its converter too. That one takes only the real program, so here it says no.
    let scenes = SceneList::default();
    let plan = plan::plan(&disc, true, &scenes).unwrap().files;
    assert!(plan.windows(2).all(|w| w[0].path < w[1].path));
    let program = plan.iter().find(|f| f.source == Source::Program).unwrap();
    assert_eq!(program.path, "main.dol");
    let error = steps::convert("main.dol", &made.dol, None, &mut |_| Ok(())).unwrap_err();
    assert!(error.starts_with("main.dol: program: "), "{error}");

    let plan = plan::plan(&disc, false, &scenes).unwrap();
    assert_eq!(plan.skipped, [("opening.bnr".into(), "Wii Menu banner")]);
    assert_eq!(plan.files.len(), made.files.len() - 1);
    let mut companions = Companions::default();
    let mut with_companion = Vec::new();
    for (n, Planned { path, source, .. }) in plan.files.iter().enumerate() {
        let &Source::File(i) = source else {
            panic!("{path}");
        };
        let data = plan::whole(&mut disc, i).unwrap();
        let companion = plan::companion(&mut companions, &plan.files, n, &mut disc).unwrap();
        if companion.is_some() {
            with_companion.push(path.as_str());
        }
        let mut outputs = 0;
        steps::convert(path, &data, companion.as_deref(), &mut |_| {
            outputs += 1;
            Ok(())
        })
        .unwrap();
        assert!(outputs > 0);
    }
    let waves = ["audiores/waves/made1_0.aw", "audiores/waves/made2_0.aw"];
    assert_eq!(with_companion, waves);
    // Without the archive, both names are in the message.
    let alone = [Planned {
        path: waves[0].into(),
        source: Source::File(0),
        scene: 0,
    }];
    let missing = plan::companion(&mut Companions::default(), &alone, 0, &mut disc);
    let missing = missing.unwrap_err();
    assert_eq!(
        missing,
        format!(
            "{}: aw: needs audiores/smr.szs, which isn't there",
            waves[0]
        )
    );
    let error = steps::convert("a.xyz", b"", None, &mut |_| Ok(())).unwrap_err();
    assert_eq!(error, "a.xyz: unknown file type, no converter for it");
}
