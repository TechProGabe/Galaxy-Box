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

use super::{yaz0, ConvertError, Converter, CopyAsIs, Emit, Input, Needed, Output};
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
        let (data, _) = tables::archive(input.data).map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::SOUND_BANK,
            flags: 0,
            data,
        })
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
                let (_, records) = tables::archive(data)?;
                Ok(waves::layout(&records).write())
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

/// Sequences: the game reads them byte by byte and puts bigger numbers together itself.
pub static SEQUENCE: CopyAsIs = CopyAsIs {
    name: "bms",
    extensions: &["bms"],
    kind: Kind::SEQUENCE,
    flags: 0,
};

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
