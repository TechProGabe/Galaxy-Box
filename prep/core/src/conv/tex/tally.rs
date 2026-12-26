//! Counts for the census: formats, sizes and quality, and no names.

use std::collections::BTreeMap;
use std::fmt;

use super::gx::GxFormat;
use super::nv::NvFormat;
use super::Texture;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Line {
    pub count: u32,
    pub bytes_before: u64,
    pub bytes_after: u64,
    /// Lowest color or alpha PSNR, in hundredths of a dB.
    pub worst_psnr: u16,
    pub worst_block_psnr: u16,
}

/// One line per pair of source and stored format.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Tally(pub BTreeMap<(GxFormat, NvFormat), Line>);

impl Tally {
    pub fn add(&mut self, t: &Texture) {
        let line = self
            .0
            .entry((t.record.gx_format, t.record.format))
            .or_insert(Line {
                worst_psnr: u16::MAX,
                worst_block_psnr: u16::MAX,
                ..Line::default()
            });
        line.count += 1;
        line.bytes_before += t.source_size as u64;
        line.bytes_after += t.pixels.len() as u64;
        line.worst_psnr = line.worst_psnr.min(t.score.worst());
        line.worst_block_psnr = line.worst_block_psnr.min(t.score.block);
    }
}

impl fmt::Display for Tally {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        writeln!(
            f,
            "from     to         count  KB before   KB after  worst dB  block dB"
        )?;
        for ((from, to), l) in &self.0 {
            let db = |v: u16| format!("{}.{:02}", v / 100, v % 100);
            writeln!(
                f,
                "{:<8} {:<9} {:>6} {:>10} {:>10} {:>9} {:>9}",
                from.name(),
                to.name(),
                l.count,
                l.bytes_before.div_ceil(1024),
                l.bytes_after.div_ceil(1024),
                db(l.worst_psnr),
                db(l.worst_block_psnr),
            )?;
        }
        Ok(())
    }
}
