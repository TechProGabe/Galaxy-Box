//! Sound (card P10). `docs/audio-format.md` has the formats and the reasons.

pub mod adpcm;
pub mod afc;
pub mod fit;
mod small;
mod stream;
mod swap;
mod tables;
#[cfg(test)]
pub(crate) mod tests;
mod waves;

use super::{yaz0, ConvertError, Converter, Emit, Input, Needed, Output};
use crate::pack::format::Kind;
use swap::Swap;

/// The sound archive, `AudioRes/SMR.szs`: wave tables, banks, sound tables and the effects' sequences.
pub struct Archive;

impl Converter for Archive {
    fn name(&self) -> &'static str {
        "baa"
    }

    fn matches(&self, input: &Input) -> bool {
        waves::is_archive(input.data)
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let archive = tables::archive(input.data).map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::SOUND_BANK,
            flags: 0,
            data: archive.data,
        })
    }
}

/// How many banks of a sound archive say a wrong size on the disc. None: it isn't one.
pub(crate) fn corrected_banks(data: &[u8]) -> Option<usize> {
    let archive = |data: &[u8]| Some(tables::archive(data).ok()?.corrected);
    match yaz0::is_compressed(data) {
        true => archive(&yaz0::decompress(data).ok()?),
        false => archive(data),
    }
}

/// Wave files. They are samples and nothing else: which wave is where stands in the sound archive.
pub struct Waves;

impl Converter for Waves {
    fn name(&self) -> &'static str {
        "aw"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["aw"])
    }

    fn needs(&self) -> Option<Needed> {
        Some(Needed {
            path: "audiores/smr.szs",
            shorten: |data| {
                let open;
                let data = match yaz0::is_compressed(data) {
                    true => {
                        open = yaz0::decompress(data)?;
                        &open
                    }
                    false => data,
                };
                let archive = tables::archive(data)?;
                Ok(waves::layout(&archive.waves).write())
            },
        })
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let short = input.needed(self)?;
        let data = waves::convert_file(input.path, input.data, short);
        emit(Output {
            path: input.path.into(),
            kind: Kind::SOUND_BANK,
            flags: 0,
            data: data.map_err(|e| input.bad(self.name(), e))?,
        })
    }
}

/// Streamed music.
pub struct Stream;

impl Converter for Stream {
    fn name(&self) -> &'static str {
        "ast"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["ast"])
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        emit(Output {
            path: input.path.into(),
            kind: Kind::STREAM,
            flags: 0,
            data: stream::convert(input.data).map_err(|e| input.bad(self.name(), e))?,
        })
    }
}

/// Sequences, unchanged: the game reads them byte by byte and puts bigger numbers together itself (`JASSeqReader`).
///
/// Those of the disc are in `AudioRes/Seqs/JaiSeq.arc`, which `JAUDynamicSeqDataBlocks` reads by file ID, and there all
/// are called `.szs`, also once they are unpacked. The sound archive has that extension too, so the folder decides.
pub struct Sequence;

impl Converter for Sequence {
    fn name(&self) -> &'static str {
        "bms"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["bms"])
            || (input.has_extension(&["szs"]) && starts_with(input.path, "AudioRes/Seqs/"))
    }

    /// All 105 lie in the sound heap from start to end, and few of them ever play. Packed they take 142 KB, else 913.
    fn stays_packed(&self) -> bool {
        true
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        emit(Output {
            path: input.path.into(),
            kind: Kind::SEQUENCE,
            flags: 0,
            data: input.data.to_vec(),
        })
    }
}

/// Capitals don't count.
fn starts_with(path: &str, folder: &str) -> bool {
    let start = path.as_bytes().get(..folder.len());
    start.is_some_and(|s| s.eq_ignore_ascii_case(folder.as_bytes()))
}

/// A small file whose numbers are swapped in place.
pub struct Small {
    extension: &'static str,
    kind: Kind,
    swap: fn(&mut Swap, usize) -> Result<(), String>,
}

impl Small {
    const fn new(
        extension: &'static str,
        kind: Kind,
        swap: fn(&mut Swap, usize) -> Result<(), String>,
    ) -> Self {
        Small {
            extension,
            kind,
            swap,
        }
    }
}

pub static PHRASES: Small = Small::new("bme", Kind::SEQUENCE, small::phrases);
pub static PHRASE_NAMES: Small = Small::new("bmt", Kind::SOUND_BANK, small::phrase_names);
pub static CHORDS: Small = Small::new("cit", Kind::SOUND_BANK, small::chords);
pub static REMIXES: Small = Small::new("brs", Kind::SEQUENCE, small::remixes);
pub static SPEAKER_TABLE: Small = Small::new("bct", Kind::SOUND_BANK, small::speaker_table);
pub static SPEAKER_WAVES: Small = Small::new("csw", Kind::SOUND_BANK, small::speaker_waves);

impl Converter for Small {
    fn name(&self) -> &'static str {
        self.extension
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&[self.extension])
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let mut swap = Swap::new(input.data);
        (self.swap)(&mut swap, input.data.len()).map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: self.kind,
            flags: 0,
            data: swap.finish(),
        })
    }
}
