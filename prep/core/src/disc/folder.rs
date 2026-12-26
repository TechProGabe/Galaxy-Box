//! The folder Dolphin's "Extract Entire Disc" makes: `DATA/sys`, `DATA/files` and a few files this tool doesn't need.
//! Extracting only the game partition gives the same without `DATA/`.

use std::collections::HashMap;

use super::fst::{dol_size, parse_boot, parse_fst, FileEntry, BOOT, DOL_HEAD, MAX_DOL};
use super::source::Folder;
use super::DiscError;

pub(super) struct FolderDisc {
    folder: Box<dyn Folder>,
    /// Files by lowercase path inside the partition's folder, as the folder spells them, with their sizes.
    listed: HashMap<String, (String, u64)>,
    /// The spelling of each game file.
    game: Vec<String>,
}

impl FolderDisc {
    pub fn open(mut folder: Box<dyn Folder>) -> Result<(Self, [u8; BOOT]), DiscError> {
        let all = folder.list()?;
        // What was dropped in may be a folder around the one we need.
        let mut roots: Vec<String> = all
            .iter()
            .filter_map(|(p, _)| {
                Some(
                    p.to_ascii_lowercase()
                        .strip_suffix("sys/boot.bin")?
                        .to_string(),
                )
            })
            .filter(|root| root.is_empty() || root.ends_with('/'))
            .collect();
        if roots.len() > 1 {
            // Update and channel partitions are extracted beside the game.
            roots.retain(|root| root == "data/" || root.ends_with("/data/"));
        }
        let [root] = roots.as_slice() else {
            return Err(DiscError::NotAnExtractedDisc);
        };
        let listed = all
            .into_iter()
            .filter_map(|(path, size)| {
                let inside = path.to_ascii_lowercase().strip_prefix(root)?.to_string();
                Some((inside, (path, size)))
            })
            .collect();
        let mut disc = FolderDisc {
            folder,
            listed,
            game: Vec::new(),
        };
        let boot = disc.whole("sys/boot.bin", BOOT as u64)?;
        let boot = boot.try_into().map_err(|_| DiscError::NotAnExtractedDisc)?;
        Ok((disc, boot))
    }

    fn find(&self, path: &str) -> Result<&(String, u64), DiscError> {
        let file = self.listed.get(&path.to_ascii_lowercase());
        file.ok_or_else(|| DiscError::MissingFile(path.into()))
    }

    fn whole(&mut self, path: &str, most: u64) -> Result<Vec<u8>, DiscError> {
        let (name, size) = self.find(path)?.clone();
        if size > most {
            return Err(DiscError::damaged(path));
        }
        let mut data = vec![0; size as usize];
        self.folder.read_at(&name, 0, &mut data)?;
        Ok(data)
    }

    /// The game's files, after checking that each is there with the size the file table gives.
    pub fn load(&mut self, boot: &[u8; BOOT]) -> Result<Vec<FileEntry>, DiscError> {
        let size = parse_boot(boot)?.fst_size as u64;
        let fst = self.whole("sys/fst.bin", size)?;
        let files = parse_fst(&fst)?;
        for f in &files {
            let (name, found) = self
                .find(&format!("files/{}", f.path))
                .map_err(|_| DiscError::MissingFile(f.path.clone()))?;
            if *found != f.size as u64 {
                return Err(DiscError::FileSize {
                    path: f.path.clone(),
                    found: *found,
                    wanted: f.size as u64,
                });
            }
            self.game.push(name.clone());
        }
        Ok(files)
    }

    pub fn main_dol(&mut self) -> Result<Vec<u8>, DiscError> {
        let path = "sys/main.dol";
        let dol = self.whole(path, MAX_DOL)?;
        let head = dol
            .first_chunk::<DOL_HEAD>()
            .ok_or_else(|| DiscError::damaged(path))?;
        if dol_size(head)? as usize != dol.len() {
            return Err(DiscError::damaged(path));
        }
        Ok(dol)
    }

    pub fn read(&mut self, file: usize, offset: u64, buf: &mut [u8]) -> Result<(), DiscError> {
        Ok(self.folder.read_at(&self.game[file], offset, buf)?)
    }
}
