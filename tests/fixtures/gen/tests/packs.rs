use std::collections::BTreeSet;

use gxfixture::{disc_image, make, Made, Size};
use gxprep_core::conv::CONVERTERS;
use gxprep_core::pack::format::Kind;
use gxprep_core::pack::sha1::{hex, sha1};
use gxprep_core::pack::{MemoryParts, Pack};

/// Types that no converter makes yet, and who will. When one is there, take it off this list and put a file of that
/// type into `lists/tiny.txt`.
const WAITING: [(Kind, &str); 1] = [(Kind::RAW, "nobody: only for packs made with --raw")];

/// SHA-1 of the disc image, and the root hash of the pack. The first changes when the lists or this crate change, the
/// second also when a converter's results do. If that was on purpose, put the new numbers here.
const GOLDEN: [(Size, &str, &str); 2] = [
    (
        Size::Tiny,
        "1a654d2b4d055d1246983ad7f8d84fbea5e3bc3a",
        "01e7445d5b2c13bd1458e933efadb1d5170dde8f",
    ),
    (
        Size::Stage,
        "0554f79a1fb2ac8c2e367457a5561ad71cee21a2",
        "59fb1e32de0d2733f3f82df99edd278a41863d84",
    ),
];

fn made(size: Size) -> (Made, MemoryParts) {
    make(size, MemoryParts::default()).unwrap_or_else(|e| panic!("{}: {e}", size.name()))
}

#[test]
fn tiny_has_a_file_for_every_converter_and_every_type() {
    let (tiny, _) = made(Size::Tiny);
    for c in CONVERTERS {
        let name = c.name();
        assert!(
            tiny.converters.contains(name),
            "nothing in lists/tiny.txt goes through the converter '{name}': add a file for it (README.md says how)"
        );
    }
    let there: BTreeSet<u16> = tiny.entries.iter().map(|e| e.kind.0).collect();
    for kind in (0..=u16::MAX).map(Kind) {
        let Some(name) = kind.name() else { continue };
        let waiting = WAITING.iter().find(|w| w.0 == kind);
        match (there.contains(&kind.0), waiting) {
            (false, None) => panic!(
                "no file in lists/tiny.txt becomes type '{name}': add one (README.md says how)"
            ),
            (true, Some((_, who))) => {
                panic!("type '{name}' is there now: it no longer waits for {who}")
            }
            _ => {}
        }
    }
}

#[test]
fn the_same_everywhere() {
    for (size, disc, root) in GOLDEN {
        let name = size.name();
        let image = disc_image(size).unwrap();
        let got = hex(&sha1(&image));
        let (made, _) = made(size);
        let root_now = hex(&made.summary.root);
        assert_eq!(
            (got.as_str(), root_now.as_str()),
            (disc, root),
            "{name}: other bytes than before"
        );
    }
}

#[test]
fn packs_are_whole_and_the_manifest_lists_them() {
    for size in Size::ALL {
        let (made, parts) = made(size);
        let mut pack = Pack::open(parts).unwrap();
        assert!(pack.verify(&mut |_| {}).unwrap().is_empty());
        assert_eq!(pack.root(), &made.summary.root);
        let manifest = made.manifest(size);
        let lines: Vec<&str> = manifest.lines().filter(|l| !l.starts_with('#')).collect();
        let files: Vec<&str> = pack.files_in_data_order().map(|(path, _)| path).collect();
        assert_eq!(lines.len(), files.len());
        for (line, path) in lines.iter().zip(files) {
            let cells: Vec<&str> = line.split('\t').collect();
            assert_eq!((cells.len(), cells[4]), (6, path));
            assert!(!cells[3].is_empty() && !cells[5].is_empty(), "{line}");
        }
    }
}

#[test]
fn tiny_stays_small() {
    let (made, _) = made(Size::Tiny);
    let size = made.summary.bytes;
    assert!(size < 600 * 1024, "{size} bytes");
}

/// What the game opens before its first scene, whatever the scene.
#[test]
fn stage_boots() {
    let (stage, _) = made(Size::Stage);
    let there: BTreeSet<&str> = stage.entries.iter().map(|e| e.path.as_str()).collect();
    for path in [
        "programdata/errormessagearchive.arc/usenglish/messagedata/system.arc/messageid.tbl",
        "programdata/errormessagearchive.arc/layoutdata/embeddedfont.arc/messagefont26.brfnt",
        "layoutdata/wiiremotestrap.arc/anim/strap.brlan",
        "layoutdata/font.arc/numberfont.brfnt",
        "particledata/effect.arc/particles.jpc",
        "objectdata/mario.arc/mario.bdl",
        "objectdata/marioanime.arc/wait.bck",
        "stagedata/fileselect/fileselectscenario.arc/zonelist.bcsv",
        "stagedata/fileselect.arc/jmp/placement/common/objinfo",
        "layoutdata/titlelogo.arc/blyt/titlelogo.brlyt",
    ] {
        assert!(there.contains(path), "{path}");
    }
}

/// `tiny` has a file in an archive that no code asks for.
#[test]
fn tiny_leaves_a_tools_file_out_of_its_archive() {
    let (tiny, _) = made(Size::Tiny);
    let path = "objectdata/floor.arc/collisionversion";
    let skipped: Vec<&str> = tiny.skipped.iter().map(|(p, _)| p.as_str()).collect();
    assert_eq!(skipped, [path]);
    assert!(tiny.entries.iter().all(|e| e.path != path));
    assert!(tiny
        .entries
        .iter()
        .any(|e| e.path == "objectdata/floor.arc/floor.kcl"));
}

/// The stage list has the HOME menu's layout on its disc.
#[test]
fn stage_leaves_out_the_home_menu_and_says_so() {
    let (stage, parts) = made(Size::Stage);
    let skipped: Vec<&str> = stage.skipped.iter().map(|(p, _)| p.as_str()).collect();
    assert_eq!(skipped, ["layoutdata/homebutton.arc"]);
    assert!(stage
        .manifest(Size::Stage)
        .contains("\n# left out on purpose: layoutdata/homebutton.arc: "));
    let pack = Pack::open(parts).unwrap();
    assert!(pack
        .files_in_data_order()
        .all(|(path, _)| !path.starts_with("layoutdata/homebutton.arc")));
}
