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
//! | `opening.bnr` | Banner that the Wii Menu shows for the disc; the game never opens it |
//!
//! The game looks for a file under the language's folder first (`UsEnglish/LayoutData/...`), so each entry covers
//! those copies too.

/// One entry of the list.
#[derive(Debug, PartialEq, Eq)]
pub struct Skip {
    /// A disc path, or a folder if it ends in `/`. Capitals don't count.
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
}
