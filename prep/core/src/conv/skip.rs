//! Files on the disc that the prep tool leaves out on purpose (card P09).
//!
//! All of them serve Wii features that the port removes (card D09). Whoever goes over a disc asks [`find`] before
//! [`convert`](super::convert), and counts and names what it skips in its report: nothing is left out silently.
//! `convert` refuses a listed file, so a caller that forgets to ask fails instead of packing it.
//! A file that isn't listed here and has no converter stays an error. The disc's update partition needs no entry:
//! only the game partition is ever read.
//!
//! | disc path | why it is left out |
//! |---|---|
//! | `HomeButton2/` | Wii HOME menu: speaker sounds, texts, settings (`HomeButtonLayout`) |
//! | `ModuleData/` | Wii HOME menu: its code module and symbol table (`HomeButtonMenuWrapper`) |
//! | `LayoutData/HomeButton.arc` | Wii HOME menu: its screens (`HomeButtonLayout`) |
//! | `ObjectData/MiiFaceDatabase.arc` | Mii faces: data for Nintendo's face library (`MiiFacePartsHolder`) |
//! | `ObjectData/AllCompleteImage.arc` | The picture in the letter to the Wii message board (`KinopioAstro::sendLetter`) |
//! | `opening.bnr` | Banner that the Wii Menu shows for the disc; the game never opens it |
//!
//! The game looks for a file under the language's folder first (`UsEnglish/LayoutData/...`), so each entry covers
//! those copies too.
//!
//! # Files inside archives (card P12)
//!
//! Archives also hold files that Nintendo's own tools left there and the game never asks for. [`Unused`] claims those of
//! [`UNUSED`], and gives an output of the kind [`LEFT_OUT`](super::LEFT_OUT) for each: the archive leaves the file off its
//! list, and whoever converts counts and names it. Without such a rule a file inside an archive stays an error too.
//!
//! A file may only get a rule if the game's code can't come to it: no name in the code leads there, and nothing goes over
//! its whole folder. The code that does go over folders is `ResourceHolder` and `LayoutHolder`, which only make a
//! table of names, `StageDataHolder` (`jmp`) and `StageFileLoader` (`arc`). So never leave a file out of those two folders.

use super::{ConvertError, Converter, Emit, Input, Output, LEFT_OUT};

/// One entry of a list.
#[derive(Debug, PartialEq, Eq)]
pub struct Skip {
    /// In [`SKIPPED`], a disc path, or a folder if it ends in `/`. In [`UNUSED`], a path in the pack, in small letters.
    pub path: &'static str,
    pub reason: &'static str,
}

pub static SKIPPED: &[Skip] = &[
    Skip {
        path: "HomeButton2/",
        reason: "Wii HOME menu: speaker sounds, texts, settings",
    },
    Skip {
        path: "ModuleData/",
        reason: "Wii HOME menu: code module and symbol table",
    },
    Skip {
        path: "LayoutData/HomeButton.arc",
        reason: "Wii HOME menu: screens",
    },
    Skip {
        path: "ObjectData/MiiFaceDatabase.arc",
        reason: "Mii faces: the face library's data",
    },
    Skip {
        path: "ObjectData/AllCompleteImage.arc",
        reason: "Wii message board: the picture in the letter",
    },
    Skip {
        path: "opening.bnr",
        reason: "Wii Menu banner",
    },
];

/// The folders of the languages a US disc can have.
const LANGUAGES: [&str; 3] = ["UsEnglish/", "UsFrench/", "UsSpanish/"];

/// The entry that covers a path, as it is on the disc: from the root, not inside an archive.
pub fn find(path: &str) -> Option<&'static Skip> {
    let starts = |path: &str, start: &str| {
        path.len() >= start.len()
            && path.as_bytes()[..start.len()].eq_ignore_ascii_case(start.as_bytes())
    };
    let path = LANGUAGES
        .iter()
        .find(|l| starts(path, l))
        .map_or(path, |l| &path[l.len()..]);
    SKIPPED
        .iter()
        .find(|s| starts(path, s.path) && (s.path.ends_with('/') || path.len() == s.path.len()))
}

/// Files inside archives that the game never asks for. `*` stands for any part of one name.
pub static UNUSED: &[Skip] = &[
    Skip {
        path: "objectdata/*.arc/collisionversion",
        reason: "version of the tool that made the collision; the game only reads the .kcl and .pa beside it",
    },
    Skip {
        path: "objectdata/*.arc/groupinfo",
        reason: "a tool's own list; no code asks for that name",
    },
    Skip {
        path: "objectdata/demosheet.arc/*progressinfo.txt",
        reason: "notes on the work on a cutscene; the game reads the sheets, which are .bcsv",
    },
    Skip {
        path: "objectdata/demosheet.arc/*version.txt",
        reason: "version of a cutscene's sheets",
    },
    Skip {
        path: "objectdata/demosheet.arc/*lockfile.txt",
        reason: "who was working on a cutscene's sheets",
    },
    Skip {
        path: "objectdata/lightdata.arc/lightversionfile.txt",
        reason: "version of the light tables; the game reads the .bcsv files",
    },
    Skip {
        path: "objectdata/bombbird.arc/cocks.dvmat",
        reason: "a modelling tool's file; no code asks for .dvmat",
    },
    Skip {
        path: "objectdata/honeyqueen.arc/wing.dvmat",
        reason: "a modelling tool's file; no code asks for .dvmat",
    },
    Skip {
        path: "objectdata/honeyqueen.arc/honeyqueen.dvw",
        reason: "a modelling tool's file; no code asks for .dvw",
    },
    Skip {
        path: "objectdata/rosetta.arc/spin.dck",
        reason: "an animation tool's file; the game reads .bck",
    },
    Skip {
        path: "objectdata/penguin.arc/reaction.dtp",
        reason: "an animation tool's file; the game reads .btp",
    },
    Skip {
        path: "objectdata/planetdisk.arc/gravity/g0.bgrv",
        reason: "gravity made by a tool; the game takes gravity from the stage's tables",
    },
    Skip {
        path: "objectdata/twistersanslim.arc/#sandstormparam.csv#",
        reason: "a text editor's backup; the game reads SandstormParam.bcsv",
    },
    Skip {
        path: "objectdata/demomario.arc/demomario.xnim",
        reason: "an animation tool's project",
    },
    Skip {
        path: "objectdata/bossstinkbug.arc/bossstinkbug.prj",
        reason: "a tool's project",
    },
    Skip {
        path: "objectdata/bathtubplanet.arc/jmap.ini",
        reason: "settings of the tool that makes tables",
    },
];

/// The rule for a file inside an archive, by its path as in the pack.
pub fn find_unused(path: &str) -> Option<&'static Skip> {
    UNUSED.iter().find(|s| is_like(path, s.path))
}

/// Folder by folder, each with at most one `*`.
fn is_like(path: &str, pattern: &str) -> bool {
    let mut names = path.split('/');
    let all = pattern.split('/').all(|pattern| {
        let Some(name) = names.next() else {
            return false;
        };
        match pattern.split_once('*') {
            None => name.eq_ignore_ascii_case(pattern),
            Some((start, end)) => {
                let name = name.to_ascii_lowercase();
                name.strip_prefix(start)
                    .is_some_and(|rest| rest.ends_with(end))
            }
        }
    });
    all && names.next().is_none()
}

/// Claims the files of [`UNUSED`].
pub struct Unused;

impl Converter for Unused {
    fn name(&self) -> &'static str {
        "unused"
    }

    fn matches(&self, input: &Input) -> bool {
        find_unused(input.path).is_some()
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        emit(Output {
            path: input.path.into(),
            kind: LEFT_OUT,
            flags: 0,
            data: Vec::new(),
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_the_listed_files() {
        for path in [
            "HomeButton2/home.csv",
            "homebutton2/x/y",
            "ModuleData/product.sel",
            "LayoutData/HomeButton.arc",
            "UsFrench/LayoutData/homebutton.arc",
            "ObjectData/MiiFaceDatabase.arc",
            "ObjectData/AllCompleteImage.arc",
            "opening.bnr",
        ] {
            assert!(find(path).is_some(), "{path}");
        }
        for path in [
            "HomeButton2",
            "HomeButton3/home.csv",
            "LayoutData/HomeButton.arc.bak",
            "LayoutData/HomeButton.arcx",
            "LayoutData/MiiFont.arc",
            "ObjectData/SaveIconBanner.arc",
            "AudioRes/SpkRes/SpkRes.arc",
            "x/opening.bnr",
            "ObjectData/ModuleData/a",
        ] {
            assert!(find(path).is_none(), "{path}");
        }
    }

    #[test]
    fn unused_files_go_by_place_and_name() {
        for path in [
            "objectdata/sometimes.arc/collisionversion",
            "objectdata/sometimes.arc/GroupInfo",
            "objectdata/demosheet.arc/demosomethingprogressinfo.txt",
            "objectdata/demosheet.arc/demosomethingversion.txt",
            "objectdata/twistersanslim.arc/#sandstormparam.csv#",
            "objectdata/planetdisk.arc/gravity/g0.bgrv",
        ] {
            assert!(find_unused(path).is_some(), "{path}");
        }
        for path in [
            "collisionversion",
            "objectdata/collisionversion",
            "objectdata/a.arc/b/collisionversion",
            "objectdata/a.arc/collisionversion/b",
            "objectdata/a.arc/collisionversion2",
            "stagedata/a.arc/collisionversion",
            "objectdata/demosheet.arc/other.txt",
            "objectdata/demosheet.arc/demosomethingtime.bcsv",
            "objectdata/twistersanslim.arc/sandstormparam.bcsv",
            "objectdata/rosetta.arc/spin.bck",
        ] {
            assert!(find_unused(path).is_none(), "{path}");
        }
        // Two halves of a name may not share letters.
        assert!(!is_like("aba", "ab*ba"));
        // The folders that the game goes over as a whole.
        for rule in UNUSED {
            assert!(rule.path.split('/').all(|p| p != "jmp" && p != "arc"));
            assert!(rule.path.starts_with("objectdata/"), "{}", rule.path);
        }
    }
}
