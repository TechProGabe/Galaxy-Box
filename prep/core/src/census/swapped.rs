//! Textures that an animation (`.btp`) puts on a map that an indirect stage reads. The converter marks them for models in the same archive
//! (`conv/j3d/pattern.rs`). It can't for a model in another one, so those are listed here.

use std::collections::BTreeSet;
use std::fmt::Write;

use crate::conv::j3d::pattern::{self, Pattern};

#[derive(Default)]
pub(super) struct Swapped {
    /// With the animation's path.
    tracks: Vec<(String, Pattern)>,
    /// The model's path, the material's name, the maps that its indirect stages read.
    materials: Vec<(String, Vec<u8>, Vec<u8>)>,
    /// Damaged ones, or a layout that `pattern.rs` doesn't understand: nothing is known of those.
    unread: usize,
}

#[derive(Default, Debug, PartialEq)]
pub(super) struct Found {
    /// All tracks of all animations.
    pub tracks: usize,
    /// Those whose material is in a model of the same archive, whatever map it is.
    pub known: usize,
    /// All materials of all models, and those with an indirect stage. Without any, the other numbers say nothing.
    pub materials: usize,
    pub bending: usize,
    pub unread: usize,
    /// Those that change such a map of a model in the same archive, and the textures of those models.
    pub inside: usize,
    pub textures: usize,
    /// Those whose own archive has no such material, and another one has it with such a map: animation, material, map, model.
    pub outside: BTreeSet<(String, String, u8, String)>,
}

impl Swapped {
    pub fn add(&mut self, path: &str, file: &[u8]) {
        if file.starts_with(b"J3D1btp1") {
            match pattern::patterns(file) {
                Some(all) => self
                    .tracks
                    .extend(all.into_iter().map(|p| (path.into(), p))),
                None => self.unread += 1,
            }
        }
        match pattern::materials(file) {
            Some(all) => self.materials.extend(
                all.into_iter()
                    .map(|(name, maps)| (path.into(), name, maps)),
            ),
            None => self.unread += 1,
        }
    }

    pub fn find(&self) -> Found {
        let mut found = Found {
            tracks: self.tracks.len(),
            materials: self.materials.len(),
            bending: self.materials.iter().filter(|m| !m.2.is_empty()).count(),
            unread: self.unread,
            ..Found::default()
        };
        let mut textures = BTreeSet::new();
        for (path, track) in &self.tracks {
            let same_name = self
                .materials
                .iter()
                .filter(|(_, name, _)| *name == track.material);
            let (own, other): (Vec<_>, Vec<_>) =
                same_name.partition(|(model, ..)| archive(model) == archive(path));
            let reads = |maps: &[u8]| maps.contains(&track.map);
            found.known += usize::from(!own.is_empty());
            let before = found.inside;
            for (model, _, maps) in &own {
                if reads(maps) {
                    found.inside = before + 1;
                    textures.extend(track.textures.iter().map(|t| (model, *t)));
                }
            }
            if own.is_empty() {
                for (model, name, maps) in other {
                    if reads(maps) {
                        let name = name.escape_ascii().to_string();
                        let row = (path.clone(), name, track.map, model.clone());
                        found.outside.insert(row);
                    }
                }
            }
        }
        found.textures = textures.len();
        found
    }
}

/// The innermost one that a file is in.
fn archive(path: &str) -> &str {
    let lower = path.to_ascii_lowercase();
    lower.rfind(".arc/").map_or("", |i| &path[..i])
}

/// For the list with names.
pub(super) fn write(found: &Found) -> String {
    let mut out = String::from(
        "# Animations of textures whose model isn't in their archive, where a material of that name has an indirect stage that reads the map:\n\
         animation\tmaterial\tmap\tmodel\n",
    );
    for (animation, material, map, model) in &found.outside {
        let _ = writeln!(out, "{animation}\t{material}\t{map}\t{model}");
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn inside_and_outside() {
        let track = |path: &str, material: &str, map, textures: &[u16]| {
            let material = material.as_bytes().to_vec();
            let textures = textures.to_vec();
            let p = Pattern {
                material,
                map,
                textures,
            };
            (path.to_string(), p)
        };
        let material = |path: &str, name: &str, maps: &[u8]| {
            (path.to_string(), name.as_bytes().to_vec(), maps.to_vec())
        };
        let s = Swapped {
            tracks: vec![
                track("a.arc/x.btp", "wave", 1, &[3, 4]),
                track("a.arc/y.btp", "wave", 1, &[4]),
                track("a.arc/y.btp", "wave", 0, &[5]),
                track("moves.arc/x.btp", "wave", 1, &[1]),
                track("moves.arc/x.btp", "wave", 2, &[1]),
                track("moves.arc/x.btp", "nobody", 1, &[1]),
            ],
            materials: vec![
                material("a.arc/x.bdl", "wave", &[1]),
                material("b.arc/x.bdl", "wave", &[]),
            ],
            unread: 0,
        };
        let found = s.find();
        assert_eq!((found.tracks, found.inside, found.textures), (6, 2, 2));
        assert_eq!((found.known, found.materials, found.bending), (3, 2, 1));
        let row = |a: &str, m: &str, map, b: &str| (a.into(), m.into(), map, b.into());
        let want = [row("moves.arc/x.btp", "wave", 1, "a.arc/x.bdl")];
        assert_eq!(found.outside, BTreeSet::from(want));
        assert!(write(&found).ends_with("moves.arc/x.btp\twave\t1\ta.arc/x.bdl\n"));
    }
}
