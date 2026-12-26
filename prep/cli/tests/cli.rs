//! Runs the real binary on made-up folders.

use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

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
    let root = "5364b46e21cc6f7d52658fe2d0335886b758b485";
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
