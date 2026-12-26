//! Is this dump the disc the game was made from? The checks run in the order of `docs/prep-tool.md`, stopping at the
//! first that fails.

use std::cmp::Ordering;
use std::fmt;

use super::{
    Content, Disc, DiscError, FileEntry, Format, Found, Info, Input, Key, Manifest, Progress, Sum,
};
use crate::pack::sha1::{hex, sha1, Digest};

#[path = "../../../manifest/embed.rs"]
mod embed;

/// The disc a dump has to match.
#[derive(Clone, Debug)]
pub struct Target {
    pub disc_id: String,
    /// `None` takes any program, for test discs.
    pub main_dol: Option<Digest>,
    /// Size and SHA-1 of the whole image. A difference is only noted: an image can have unused parts erased, and
    /// the files are checked one by one.
    pub image: Option<(u64, Digest)>,
    /// Paths, sizes and hashes of all files, and the revision they are from.
    pub manifest: Option<Manifest>,
}

impl Target {
    /// The USA disc.
    pub fn rmge01() -> Result<Self, DiscError> {
        Ok(Target {
            disc_id: "RMGE01".into(),
            // From Petari's config.
            main_dol: Some([
                0x9a, 0x71, 0x00, 0x8a, 0xe1, 0xee, 0x90, 0x10, 0xe2, 0x67, 0xfa, 0x67, 0xd1, 0xf0,
                0xb0, 0xd4, 0xf0, 0xe8, 0x95, 0xdd,
            ]),
            // Every one-layer Wii disc has this size. The hash is from two public databases, and the owner's disc has it.
            image: Some((
                4_699_979_776,
                [
                    0xa3, 0x61, 0x05, 0xc9, 0xfb, 0xff, 0xf6, 0x04, 0x1d, 0xc5, 0xba, 0xbf, 0x43,
                    0x18, 0xc6, 0xa2, 0x16, 0xad, 0x47, 0x0a,
                ],
            )),
            manifest: embed::RMGE01.map(Manifest::from_json).transpose()?,
        })
    }

    /// The checks that need no more than the disc header, for an answer as soon as a file is dropped in.
    pub fn check_info(&self, info: &Info) -> Result<(), DiscError> {
        if info.id != self.disc_id {
            return Err(match (info.id.get(..3), info.id.get(3..4)) {
                (game, Some(region)) if game == self.disc_id.get(..3) => match region {
                    "P" => DiscError::WrongRegion("European"),
                    "J" => DiscError::WrongRegion("Japanese"),
                    "K" => DiscError::WrongRegion("Korean"),
                    _ => other_game(info),
                },
                _ => other_game(info),
            });
        }
        match &self.manifest {
            Some(m) if m.revision != info.revision => Err(DiscError::WrongRevision {
                found: info.revision,
                wanted: m.revision,
            }),
            _ => Ok(()),
        }
    }
}

fn other_game(info: &Info) -> DiscError {
    DiscError::WrongGame {
        id: info.id.clone(),
        title: info.title.clone(),
    }
}

/// Something worth telling that doesn't stop the player.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Note {
    /// This build has no manifest, so files were hashed but not compared.
    FilesNotCompared,
    /// Some data doesn't match the disc's own hashes, and the file says so itself.
    Unproven,
    Scrubbed,
    /// An ISO of another size, so there is no known hash for it.
    NotAFullImage,
    ImageMatches,
    ImageDiffers(Digest),
}

impl fmt::Display for Note {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        match self {
            Self::FilesNotCompared => write!(
                f,
                "Skipped: comparing each file with the original disc. This version of the tool has no list of the disc's files yet."
            ),
            Self::Unproven => write!(
                f,
                "Parts of this dump were changed before it was converted, so the disc's own hashes can't vouch for them."
            ),
            Self::Scrubbed => write!(
                f,
                "This image was scrubbed: unused parts of the disc were erased to save space. The game's own files are all there."
            ),
            Self::NotAFullImage => write!(
                f,
                "Skipped: the hash of the whole image. This file isn't the size of a full disc, but the game's files are all there."
            ),
            Self::ImageMatches => write!(f, "The whole image matches the known hash of the original disc."),
            Self::ImageDiffers(found) => write!(
                f,
                "The hash of the whole image ({}) isn't the original disc's. The game's files were checked one by one, so this doesn't stop you.",
                hex(found)
            ),
        }
    }
}

/// What a dump that passed is made of.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Report {
    pub info: Info,
    pub main_dol: Sum,
    /// In the order of [`Disc::files`]. From the same single read as the checks.
    pub files: Vec<Digest>,
    /// Every byte read matched the disc's own hashes. Never so for a folder, which doesn't have them.
    pub proven: bool,
    pub notes: Vec<Note>,
}

impl Report {
    pub fn manifest(&self, disc: &Disc) -> Manifest {
        let sum = |(f, sha1): (&FileEntry, &Digest)| {
            let sum = Sum {
                size: f.size,
                sha1: *sha1,
            };
            (f.path.clone(), sum)
        };
        Manifest {
            disc_id: self.info.id.clone(),
            revision: self.info.revision,
            main_dol: self.main_dol,
            files: disc.files().iter().zip(&self.files).map(sum).collect(),
        }
    }
}

/// Runs every check. The disc it gives back is ready to read files from.
pub fn validate(
    input: Input,
    key: Option<&Key>,
    target: &Target,
    progress: &mut dyn FnMut(Progress),
) -> Result<(Disc, Report), DiscError> {
    let found = Found::open(input)?;
    target.check_info(found.info())?;
    let mut disc = found.load(key)?;

    let dol = disc.main_dol()?;
    let main_dol = Sum {
        size: dol.len() as u32,
        sha1: sha1(&dol),
    };
    drop(dol);
    if target
        .main_dol
        .is_some_and(|wanted| wanted != main_dol.sha1)
    {
        return Err(DiscError::WrongDol {
            revision: disc.info.revision,
        });
    }
    if let Some(m) = &target.manifest {
        compare_lists(&disc.files, &m.files)?;
    }

    // The whole image is hashed while its files are read, not in a pass of its own.
    let full = match (&mut disc.content, &target.image) {
        (Content::Image(image, partition, _), Some((size, sha1)))
            if image.format == Format::Iso && image.disc_size() == Some(*size) =>
        {
            image.source.start_whole_hash(partition.sectors.clone());
            Some((*size, *sha1))
        }
        _ => None,
    };
    let game: u64 = disc.files.iter().map(|f| f.size as u64).sum();
    // With an image to finish, the files are most of the work but not all of it.
    let total = full.map_or(game, |(size, _)| size.max(game));
    let files = disc.hash_files(
        &mut |i, sha1| match &target.manifest {
            Some(m) if m.files[i].1.sha1 != *sha1 => Err(DiscError::FileHash(m.files[i].0.clone())),
            _ => Ok(()),
        },
        &mut |done| progress(Progress { done, total }),
    )?;

    let mut notes = Vec::new();
    if target.manifest.is_none() {
        notes.push(Note::FilesNotCompared);
    }
    let mut proven = false;
    if let Content::Image(image, partition, _) = &mut disc.content {
        proven = !partition.unproven;
        if partition.unproven {
            notes.push(Note::Unproven);
        }
        let mut scrubbed = image.leaves_out(&partition.sectors);
        let mut whole = None;
        if let Some((_, wanted)) = full {
            let mut rest = |done: u64| {
                let done = done.max(game).min(total);
                progress(Progress { done, total });
            };
            if let Some(file) = image.source.finish_whole_hash(&mut rest)? {
                scrubbed |= file.wiped_sectors > 0;
                whole = Some(match file.sha1 == wanted {
                    true => Note::ImageMatches,
                    false => Note::ImageDiffers(file.sha1),
                });
            }
        } else if image.format == Format::Iso && target.image.is_some() {
            whole = Some(Note::NotAFullImage);
        }
        if scrubbed {
            notes.push(Note::Scrubbed);
        }
        notes.extend(whole);
    }
    let report = Report {
        info: disc.info.clone(),
        main_dol,
        files,
        proven,
        notes,
    };
    Ok((disc, report))
}

/// Both are sorted the same way. After this, a place in one is the same place in the other.
fn compare_lists(found: &[FileEntry], wanted: &[(String, Sum)]) -> Result<(), DiscError> {
    let (mut found, mut wanted) = (found.iter(), wanted.iter());
    loop {
        let (f, w) = match (found.next(), wanted.next()) {
            (None, None) => return Ok(()),
            (Some(f), None) => return Err(DiscError::ExtraFile(f.path.clone())),
            (None, Some(w)) => return Err(DiscError::MissingFile(w.0.clone())),
            (Some(f), Some(w)) => (f, w),
        };
        let (a, b) = (f.path.to_ascii_lowercase(), w.0.to_ascii_lowercase());
        match a.cmp(&b) {
            Ordering::Less => return Err(DiscError::ExtraFile(f.path.clone())),
            Ordering::Greater => return Err(DiscError::MissingFile(w.0.clone())),
            Ordering::Equal if f.size != w.1.size => {
                return Err(DiscError::FileSize {
                    path: f.path.clone(),
                    found: f.size as u64,
                    wanted: w.1.size as u64,
                })
            }
            Ordering::Equal => {}
        }
    }
}
