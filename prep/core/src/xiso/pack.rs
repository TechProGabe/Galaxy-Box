//! An image of the program and a pack that is still being written.

use std::io;

use super::{layout, Entry, Layout, XisoError, SECTOR};
use crate::pack::format::{part_extension, HEADER_SIZE};
use crate::pack::PartSink;

/// Gets the parts of a pack and writes one image, as part 0 of `out`.
///
/// The directory at the front has the parts' sizes, which nobody knows before the end. All parts but the last are full, so
/// where each begins is known. What is in front of the first file stays zero until [`finish`](Self::finish), so an image that
/// was interrupted has no directory, and nothing takes it for a disc.
pub struct PackImage<S: PartSink> {
    pub(super) out: S,
    program: u64,
    /// Bytes of a full part, header included.
    full: u64,
    /// Of each part so far.
    sizes: Vec<u64>,
}

/// The first file. The directory of one folder with a few names is one sector.
const START: u64 = (layout::DESCRIPTOR_SECTOR + 2) * SECTOR;

impl<S: PartSink> PackImage<S> {
    /// `program`: the size of `default.xbe`. Its data has to come before the pack's, through [`program`](Self::program).
    pub fn new(mut out: S, program: u64, part_data_bytes: u64) -> io::Result<Self> {
        out.write_at(0, 0, &[0; START as usize])?;
        Ok(PackImage {
            out,
            program,
            full: HEADER_SIZE as u64 + part_data_bytes,
            sizes: Vec::new(),
        })
    }

    pub fn program(&mut self, offset: u64, data: &[u8]) -> io::Result<()> {
        self.out.write_at(0, START + offset, data)?;
        let end = offset + data.len() as u64;
        if end == self.program {
            let filled = end.next_multiple_of(SECTOR) - end;
            self.out
                .write_at(0, START + end, &[0; SECTOR as usize][..filled as usize])?;
        }
        Ok(())
    }

    fn start(&self, part: u32) -> u64 {
        START + self.program.next_multiple_of(SECTOR) + part as u64 * self.full
    }

    /// Writes the end and the directory, once the pack is finished.
    pub fn finish(mut self) -> Result<S, XisoError> {
        let names: Vec<String> = (0..self.sizes.len() as u32)
            .map(|part| format!("GALAXY.{}", part_extension(part)))
            .collect();
        let mut entries = vec![Entry::file("default.xbe", self.program)];
        entries.extend(
            names
                .iter()
                .zip(&self.sizes)
                .map(|(n, size)| Entry::file(n, *size)),
        );
        let layout = Layout::in_order(&entries, 0)?;
        let starts = (0..self.sizes.len() as u32).map(|part| self.start(part));
        let placed = layout.files.iter().map(|f| f.sector as u64 * SECTOR);
        if !placed.eq([START].into_iter().chain(starts)) {
            // More parts than one sector of names holds, or a part that isn't full before the last.
            return Err(XisoError::FolderFull(String::new()));
        }
        let end = self.start(0) + self.sizes.iter().sum::<u64>();
        let more = vec![0; (layout.image_size() - end) as usize];
        self.out.write_at(0, end, &more)?;
        let head = layout::DESCRIPTOR_SECTOR * SECTOR;
        self.out.write_at(0, head, &layout.head)?;
        Ok(self.out)
    }
}

impl<S: PartSink> PartSink for PackImage<S> {
    fn write_at(&mut self, part: u32, offset: u64, data: &[u8]) -> io::Result<()> {
        self.out.write_at(0, self.start(part) + offset, data)?;
        let n = part as usize;
        if self.sizes.len() <= n {
            self.sizes.resize(n + 1, 0);
        }
        self.sizes[n] = self.sizes[n].max(offset + data.len() as u64);
        Ok(())
    }
}
