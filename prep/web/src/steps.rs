//! What `gxprep check` and `gxprep pack` do, cut into steps that the page's workers can share out.

use std::collections::HashMap;
use std::io;

use gxprep_core::conv::{self, Emit, LEFT_OUT};
use gxprep_core::disc::{Disc, DiscError, Folder, Note, ReadAt, Report, Target};
use gxprep_core::pack::sha1::Digest;

/// The files the player chose, by number. The page implements it with slices of `File` objects.
pub trait Files: Clone + 'static {
    fn size(&self, file: u32) -> u64;
    /// Fills `buf` or fails.
    fn read(&self, file: u32, offset: u64, buf: &mut [u8]) -> io::Result<()>;
}

/// File 0 as a disc image.
pub struct Image<F>(pub F);

impl<F: Files> ReadAt for Image<F> {
    fn size(&mut self) -> io::Result<u64> {
        Ok(self.0.size(0))
    }

    fn read_at(&mut self, offset: u64, buf: &mut [u8]) -> io::Result<()> {
        self.0.read(0, offset, buf)
    }
}

/// All files, as an extracted disc.
pub struct Extracted<F> {
    files: F,
    numbers: HashMap<String, u32>,
}

impl<F: Files> Extracted<F> {
    /// `paths` has the path of each file in order, with a zero byte between them: any other byte can be in a name.
    pub fn new(files: F, paths: &str) -> Self {
        let numbers = paths.split('\0').zip(0..);
        Extracted {
            files,
            numbers: numbers.map(|(path, n)| (path.to_string(), n)).collect(),
        }
    }
}

impl<F: Files> Folder for Extracted<F> {
    fn list(&mut self) -> io::Result<Vec<(String, u64)>> {
        let files = self.numbers.iter();
        Ok(files
            .map(|(path, n)| (path.clone(), self.files.size(*n)))
            .collect())
    }

    fn read_at(&mut self, path: &str, offset: u64, buf: &mut [u8]) -> io::Result<()> {
        let n = self.numbers.get(path).ok_or(io::ErrorKind::NotFound)?;
        self.files.read(*n, offset, buf)
    }
}

/// The USA disc, or for tests a made-up one that differs only in its program.
pub fn target(test_dol: Option<Digest>) -> Result<Target, DiscError> {
    let mut target = Target::rmge01()?;
    if test_dol.is_some() {
        target.main_dol = test_dol;
        target.manifest = None;
    }
    Ok(target)
}

/// Whether the player can go on with the same dump by choosing a key file.
pub fn about_key(e: &DiscError) -> bool {
    matches!(
        e,
        DiscError::NeedsKey(_) | DiscError::BadKeyFile | DiscError::WrongKey
    )
}

/// What to tell about a dump that passed: one line on what it is, then the notes, each marked good or not.
pub fn describe(disc: &Disc, report: &Report) -> (String, Vec<(bool, String)>) {
    let info = &report.info;
    let bytes: u64 = disc.files().iter().map(|f| f.size as u64).sum();
    let line = format!(
        "{} ({}, revision {}), {}, {} files, {} MB",
        info.title,
        info.id,
        info.revision,
        info.format,
        disc.files().len(),
        bytes.div_ceil(1_000_000)
    );
    let notes = report.notes.iter();
    let notes = notes.map(|n| (*n == Note::ImageMatches, n.to_string()));
    (line, notes.collect())
}

/// `companion` is what [`plan::companion`](gxprep_core::plan::companion) gave.
pub fn convert(
    path: &str,
    data: &[u8],
    companion: Option<&[u8]>,
    emit: &mut Emit,
) -> Result<(), String> {
    let input = conv::Input::new(path, data).with(companion);
    let mut store = |o: conv::Output| match o.kind {
        // Tools' leftovers inside archives, hundreds of them. The page only names whole files of the disc.
        LEFT_OUT => Ok(()),
        _ => emit(o),
    };
    conv::convert(&input, &mut store).map_err(|e| e.to_string())
}
