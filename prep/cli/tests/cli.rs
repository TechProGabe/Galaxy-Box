//! Runs the real binary on made-up folders.

use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

use gxprep_core::conv::Companions;
use gxprep_core::disc::{validate, Disc, Input, Target};
use gxprep_core::pack::{FileMeta, MemoryParts, PackWriter, SceneList, WriterOptions};
use gxprep_core::plan::{self, Source};
use gxprep_web::steps;

fn gxprep(args: &[&str]) -> (i32, String) {
    let out = Command::new(env!("CARGO_BIN_EXE_gxprep"))
        .args(args)
        .output()
        .unwrap();
    let text = [out.stdout, out.stderr].concat();
    (
        out.status.code().unwrap(),
        String::from_utf8_lossy(&text).into_owned(),
    )
}

/// An empty folder for one test, inside Cargo's own target folder.
fn folder(name: &str) -> PathBuf {
    let f = Path::new(env!("CARGO_TARGET_TMPDIR")).join(name);
    let _ = fs::remove_dir_all(&f);
    fs::create_dir_all(f.join("in/Sub")).unwrap();
    f
}

fn sample(name: &str) -> (PathBuf, String, String) {
    let f = folder(name);
    let data: Vec<u8> = (0..2_500_000u32).map(|i| (i ^ (i >> 9)) as u8).collect();
    fs::write(f.join("in/Sub/Long.dat"), data).unwrap();
    fs::write(f.join("in/b.txt"), "second").unwrap();
    fs::write(f.join("in/A.txt"), "first").unwrap();
    fs::write(f.join("in/.DS_Store"), "litter").unwrap();
    fs::write(f.join("scenes.txt"), "5 sub/long.dat\n5 a.txt\n").unwrap();
    let input = f.join("in").to_str().unwrap().to_string();
    let output = f.join("out").to_str().unwrap().to_string();
    (f, input, output)
}

#[test]
fn pack_list_verify_root() {
    let (f, input, output) = sample("whole");
    let scenes = f.join("scenes.txt");
    let pack = ["pack", "--raw", "--part-mib", "1", "--scenes"];
    let (code, text) = gxprep(&[&pack[..], &[scenes.to_str().unwrap(), &input, &output]].concat());
    assert_eq!(code, 0, "{text}");
    assert!(text.contains("3 files, 3 parts"), "{text}");

    // The same on every system, whatever order its folders list in.
    let root = "2f05ea589710eccd235a414e561ce72d461878fc";
    let first = f.join("out/GALAXY.GXP");
    let first = first.to_str().unwrap();
    assert_eq!(gxprep(&["root", first]), (0, format!("{root}\n")));
    assert_eq!(gxprep(&["root", &output]).1, format!("{root}\n"));

    let (code, text) = gxprep(&["list", &output]);
    assert_eq!(code, 0);
    let names: Vec<_> = text
        .lines()
        .filter(|l| l.contains(" raw "))
        .map(|l| l.split_whitespace().last().unwrap())
        .collect();
    assert_eq!(names, ["b.txt", "sub/long.dat", "a.txt"]);

    assert_eq!(gxprep(&["verify", &output]).0, 0);
    let part = f.join("out/GALAXY.001");
    let mut data = fs::read(&part).unwrap();
    data[5000] ^= 1;
    fs::write(&part, &data).unwrap();
    let (code, text) = gxprep(&["verify", &output]);
    assert_eq!(code, 1);
    assert!(
        text.contains("chunk 1 ") && text.contains("GALAXY.001"),
        "{text}"
    );
    assert!(text.contains("\n  sub/long.dat\n"), "{text}");

    fs::remove_file(&part).unwrap();
    let (code, text) = gxprep(&["verify", &output]);
    assert_eq!(code, 1);
    assert!(text.contains("part 1 (.001) is missing"), "{text}");
}

#[test]
fn unknown_type_fails_and_leaves_nothing() {
    let (f, input, output) = sample("unknown");
    fs::write(f.join("in/a.neverknown"), "?").unwrap();
    let (code, text) = gxprep(&["pack", &input, &output]);
    assert_eq!(code, 1);
    assert!(text.contains("unknown file type"), "{text}");
    assert_eq!(fs::read_dir(&output).unwrap().count(), 0);
}

#[test]
fn never_replaces_a_pack() {
    let (f, input, output) = sample("replace");
    fs::create_dir_all(&output).unwrap();
    fs::write(f.join("out/galaxy.002"), "old").unwrap();
    let (code, text) = gxprep(&["pack", "--raw", &input, &output]);
    assert_eq!(code, 1);
    assert!(text.contains("already holds a pack"), "{text}");
    assert_eq!(fs::read(f.join("out/galaxy.002")).unwrap(), b"old");
}

#[test]
fn usage_errors() {
    for args in [
        &[][..],
        &["pack", "a"],
        &["list"],
        &["root", "a", "b"],
        &["list", "--raw", "a"],
    ] {
        assert_eq!(gxprep(args).0, 2, "{args:?}");
    }
    assert_eq!(gxprep(&["help"]).0, 0);
}

#[test]
fn pack_leaves_out_the_listed_files_and_says_so() {
    let f = folder("skipped");
    let input = f.join("in");
    // A table with no columns and no rows.
    let mut table = Vec::new();
    for v in [0u32, 0, 16, 0] {
        table.extend(v.to_be_bytes());
    }
    fs::write(input.join("Sub/a.bcsv"), table).unwrap();
    fs::write(input.join("opening.bnr"), "banner").unwrap();
    let output = f.join("out").to_str().unwrap().to_string();
    let (code, text) = gxprep(&["pack", input.to_str().unwrap(), &output]);
    assert_eq!(code, 0, "{text}");
    assert!(text.contains("1 files, 1 parts"), "{text}");
    assert!(
        text.contains("1 files left out on purpose:\n  opening.bnr: Wii Menu banner\n"),
        "{text}"
    );
    let (_, list) = gxprep(&["list", &output]);
    assert!(
        list.contains("sub/a.bcsv") && !list.contains("opening.bnr"),
        "{list}"
    );
}

/// The parts of a pack in a folder, by name.
fn parts(folder: &Path) -> Vec<(String, Vec<u8>)> {
    let read = |item: fs::DirEntry| {
        let name = item.file_name().into_string().unwrap();
        (name, fs::read(item.path()).unwrap())
    };
    let mut parts: Vec<_> = fs::read_dir(folder)
        .unwrap()
        .map(|item| read(item.unwrap()))
        .collect();
    parts.sort();
    parts
}

fn open(image: &[u8]) -> Disc {
    let target = Target {
        disc_id: "RMGE01".into(),
        main_dol: None,
        image: None,
        manifest: None,
    };
    let input = Input::Image(Box::new(image.to_vec()));
    validate(input, None, &target, &mut |_| {}).unwrap().0
}

/// What the page's workers do with a disc, one file after the other.
fn as_the_page_does(disc: &mut Disc) -> Vec<Vec<u8>> {
    let to = MemoryParts::default();
    let mut writer = PackWriter::new(to, &WriterOptions::default()).unwrap();
    let plan = plan::plan(disc, false, &SceneList::default()).unwrap();
    let mut companions = Companions::default();
    for (n, file) in plan.files.iter().enumerate() {
        let Source::File(i) = file.source else {
            unreachable!()
        };
        let companion = plan::companion(&mut companions, &plan.files, n, disc).unwrap();
        let data = plan::whole(disc, i).unwrap();
        steps::convert(&file.path, &data, companion.as_deref(), &mut |o| {
            let meta = FileMeta {
                path: &o.path,
                scene: 0,
                kind: o.kind,
                flags: o.flags,
            };
            writer.add(&meta, &mut o.data.as_slice()).unwrap();
            Ok(())
        })
        .unwrap();
    }
    writer.finish().unwrap().1 .0
}

#[test]
fn a_dump_gives_the_pack_of_its_files_and_of_the_page() {
    let f = folder("dump");
    let image = gxfixture::disc_image(gxfixture::Size::Tiny).unwrap();
    let mut disc = open(&image);
    fs::write(f.join("disc.rvz"), &image).unwrap();
    for i in 0..disc.files().len() {
        let to = f.join("in").join(&disc.files()[i].path);
        fs::create_dir_all(to.parent().unwrap()).unwrap();
        fs::write(to, plan::whole(&mut disc, i).unwrap()).unwrap();
    }
    let place = |name: &str| f.join(name).to_str().unwrap().to_string();
    let (dump, out) = (place("disc.rvz"), place("of the dump"));
    let pack = ["pack"];

    // Not the right disc, and that is seen before anything is written.
    let (code, text) = gxprep(&[&pack[..], &[&dump, &out]].concat());
    assert_eq!(code, 1, "{text}");
    assert!(!f.join("of the dump").exists());

    let (code, text) = gxprep(&[&pack[..], &["--unchecked", &dump, &out]].concat());
    assert_eq!(code, 0, "{text}");
    assert!(text.contains("(RMGE01, revision 0), RVZ"), "{text}");
    // Its program was asked for its data too.
    assert!(
        text.contains("  main.dol: not the game's program"),
        "{text}"
    );
    let (code, text) = gxprep(&[&pack[..], &[&place("in"), &place("of the files")]].concat());
    assert_eq!(code, 0, "{text}");

    let made = parts(&f.join("of the dump"));
    assert!(made == parts(&f.join("of the files")), "not the same");
    let made: Vec<_> = made.into_iter().map(|(_, bytes)| bytes).collect();
    assert!(
        made == as_the_page_does(&mut disc),
        "the page makes another"
    );
}

#[test]
fn replaces_a_pack_only_when_told_to_and_only_with_a_whole_one() {
    let (f, input, output) = sample("told");
    let raw = ["pack", "--raw", "--part-mib", "1"];
    assert_eq!(gxprep(&[&raw[..], &[&input, &output]].concat()).0, 0);
    let old = parts(&f.join("out"));
    assert_eq!(old.len(), 3);

    // What a run that was stopped leaves, and a file that is none of its business.
    fs::write(f.join("out/GALAXY.007.new"), "half").unwrap();
    fs::write(f.join("out/default.xbe"), "program").unwrap();
    let replace = ["pack", "--replace"];
    let (code, text) = gxprep(&[&replace[..], &[&input, &output]].concat());
    assert_eq!(code, 1, "{text}");
    let mut kept = parts(&f.join("out"));
    assert_eq!(kept.pop().unwrap().0, "default.xbe");
    assert!(kept == old, "the old pack was touched");

    fs::write(f.join("in/b.txt"), "another").unwrap();
    let (code, text) = gxprep(&[&replace[..], &["--raw", &input, &output]].concat());
    assert_eq!(code, 0, "{text}");
    let names: Vec<_> = parts(&f.join("out")).into_iter().map(|p| p.0).collect();
    assert_eq!(names, ["GALAXY.GXP", "default.xbe"]);
    assert_eq!(gxprep(&["verify", &output]).0, 0);
}
