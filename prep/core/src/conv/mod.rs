//! Converters from Wii data to what the console loads.
//!
//! One source file goes in as bytes and a path; one or more pack files come out, each with its type and flags.
//! A file that no converter claims is an error, never a copy: an unswapped file would only show up later as a
//! crash on the console. Files that really are kept as is need a converter that says so by name.

use std::collections::BTreeMap;
use std::fmt;
use std::sync::Arc;

use crate::pack::format::Kind;
use j3d::pattern::Pattern;
use tex::exceptions::Rule;

// To add a converter, put one `mod` line here and one line in `CONVERTERS`, both directly under your card's marker.
// The markers keep the lines of different cards apart, so branches merge without conflicts. Leave them all in place.

// P03
pub mod bcsv;
pub mod rarc;
pub mod yaz0;

// P04
pub mod tex;

// P05
pub mod dol;
pub mod j3d;

// P06
pub mod bmg;
pub mod cam;
pub mod font;
pub mod jpc;
pub mod kcl;
pub mod lyt;
pub mod thp;

// P09
pub mod skip;

// P10
pub mod snd;

// P12
pub mod ghost;
pub mod txt;

/// Every converter. Order doesn't matter: a file that two of them claim is an error.
pub static CONVERTERS: &[&dyn Converter] = &[
    // P03
    &bcsv::Table,
    &rarc::Archive,
    &yaz0::Compressed,
    // P04
    &tex::file::TextureFile,
    // P05
    &dol::Program,
    &j3d::Animation,
    &j3d::Model,
    &j3d::SoundAnimation,
    // P06
    &bmg::Messages,
    &cam::Parameters,
    &cam::Path,
    &font::Font,
    &jpc::Particles,
    &kcl::Collision,
    &lyt::Animation,
    &lyt::Layout,
    &thp::Movie,
    // P10
    &snd::Archive,
    &snd::Waves,
    &snd::Stream,
    &snd::Sequence,
    &snd::PHRASES,
    &snd::PHRASE_NAMES,
    &snd::CHORDS,
    &snd::REMIXES,
    &snd::SPEAKER_TABLE,
    &snd::SPEAKER_WAVES,
    // P12
    &ghost::Recording,
    &skip::Unused,
    &txt::Settings,
];

/// Archives can hold archives. Each archive and each layer of compression is a level, so this is three compressed
/// archives inside each other. More is a damaged or hostile file.
pub const MAX_DEPTH: u8 = 6;

/// One source file.
#[derive(Clone, Copy)]
pub struct Input<'a> {
    /// Path on the disc, `/` between folders, no leading `/`.
    pub path: &'a str,
    pub data: &'a [u8],
    /// The short form of the other file this one [needs](Converter::needs), from [`Companions::of`].
    companion: Option<&'a [u8]>,
    /// See [`Self::moving_another`].
    moves: Option<Rule>,
    /// What the animations of textures in the same archive do.
    patterns: &'a [Pattern],
    depth: u8,
    /// What [`convert`] picks from, so that files inside this one get the same list.
    list: &'a [&'a dyn Converter],
}

impl<'a> Input<'a> {
    pub fn new(path: &'a str, data: &'a [u8]) -> Self {
        Input {
            path,
            data,
            companion: None,
            moves: None,
            patterns: &[],
            depth: 0,
            list: CONVERTERS,
        }
    }

    /// A file found inside this one. Pass the result to [`convert`]. Its path starts with this one's, so messages
    /// show where it was.
    pub fn nested<'b>(&self, path: &'b str, data: &'b [u8]) -> Result<Input<'b>, ConvertError>
    where
        'a: 'b,
    {
        if self.depth >= MAX_DEPTH {
            return Err(ConvertError::TooDeep { path: path.into() });
        }
        Ok(Input {
            path,
            data,
            // Unpacked, it is still the same file.
            companion: self.companion.filter(|_| path == self.path),
            moves: self.moves.filter(|_| path == self.path),
            patterns: if path == self.path {
                self.patterns
            } else {
                &[]
            },
            depth: self.depth + 1,
            list: self.list,
        })
    }

    /// The same file along with what [`Companions::of`] gave for it.
    pub fn with(self, companion: Option<&'a [u8]>) -> Self {
        Input { companion, ..self }
    }

    /// The same file, of which another one in its archive says that it is a texture whose texels move a picture: [`Rule::for_uses`].
    pub fn moving_another(self, moves: Option<Rule>) -> Self {
        Input { moves, ..self }
    }

    /// The same file, with the animations of textures in its archive.
    pub fn animated_by(self, patterns: &'a [Pattern]) -> Self {
        Input { patterns, ..self }
    }

    /// For converters: the short form of the file they need.
    pub fn needed(&self, converter: &dyn Converter) -> Result<&'a [u8], ConvertError> {
        self.companion.ok_or_else(|| {
            let path = converter.needs().map_or("another file", |n| n.path);
            self.bad(
                converter.name(),
                format!("needs {path}, which wasn't passed along"),
            )
        })
    }

    /// Whether the name ends in `.` and one of these. Capitals don't count.
    pub fn has_extension(&self, extensions: &[&str]) -> bool {
        let name = self.path.rsplit('/').next().unwrap_or_default();
        name.rsplit_once('.')
            .is_some_and(|(_, e)| extensions.iter().any(|x| x.eq_ignore_ascii_case(e)))
    }

    /// The error for damaged or unexpected data in this file.
    pub fn bad(&self, converter: &'static str, reason: impl Into<String>) -> ConvertError {
        ConvertError::Bad {
            path: self.path.into(),
            converter,
            reason: reason.into(),
        }
    }
}

impl fmt::Debug for Input<'_> {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        write!(f, "{} ({} bytes)", self.path, self.data.len())
    }
}

/// One converted file, ready for the pack.
///
/// A source file may become several. Then exactly one of them, the main one, has the source file's path, and the
/// others have that path, a `/` and a name of their own: `a.arc/b.bdl` and `a.arc/b.bdl/textures`.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Output {
    pub path: String,
    pub kind: Kind,
    /// `FLAG_*` bits from [`crate::pack::format`].
    pub flags: u8,
    pub data: Vec<u8>,
}

/// Where outputs go, one at a time. Archives hold theirs until the last one, because the file list comes first; see
/// [`rarc::MAX_HELD`].
pub type Emit<'e> = dyn FnMut(Output) -> Result<(), ConvertError> + 'e;

/// What a file becomes that is left out of its archive ([`skip::Unused`]): an output without data, only there to be counted
/// and named. Whoever gets one lists it and doesn't store it. The pack writer refuses this kind.
pub const LEFT_OUT: Kind = Kind(0);

/// Another file of the disc that has to be read to convert one.
#[derive(Clone, Copy)]
pub struct Needed {
    /// Its path as in the pack: from the disc's root, in small letters.
    pub path: &'static str,
    /// Takes out what is needed of it, given the bytes on the disc. This runs once for a whole disc; the result is kept
    /// and goes along with every file that needs it, also from one worker of the page to another. So keep it small.
    pub shorten: fn(&[u8]) -> Result<Vec<u8>, String>,
}

type Short = Result<Arc<[u8]>, String>;
/// Gives a file of the disc by its path as in the pack, or None if there is none.
pub type ReadFile<'r> = dyn FnMut(&str) -> Result<Option<Vec<u8>>, String> + 'r;

/// The files that others need, each read and shortened once. Every caller of [`convert`] has one for its disc.
pub struct Companions<'l> {
    list: &'l [&'l dyn Converter],
    /// By converter and path: two converters may take different things out of a file.
    known: BTreeMap<(&'static str, &'static str), Short>,
}

impl Default for Companions<'_> {
    fn default() -> Self {
        Self::with_list(CONVERTERS)
    }
}

impl<'l> Companions<'l> {
    /// For [`convert_with`].
    pub fn with_list(list: &'l [&'l dyn Converter]) -> Self {
        Companions {
            list,
            known: BTreeMap::new(),
        }
    }

    /// What to pass along with the file at `path`, by [`Input::with`]. None for most files, which need
    /// nothing.
    pub fn of(
        &mut self,
        path: &str,
        read: &mut ReadFile,
    ) -> Result<Option<Arc<[u8]>>, ConvertError> {
        // Without its data, so that nobody has to hold it here. A file that has no claim or two now either is claimed by
        // its contents, or `convert` reports it.
        let input = Input::new(path, &[]);
        let Ok(converter) = claim(self.list, &input) else {
            return Ok(None);
        };
        let Some(needed) = converter.needs() else {
            return Ok(None);
        };
        let known = self.known.entry((converter.name(), needed.path));
        let short = known.or_insert_with(|| {
            let data = read(needed.path).map_err(|e| format!("which can't be read: {e}"))?;
            let data = data.ok_or("which isn't there")?;
            let short = (needed.shorten)(&data).map_err(|e| format!("which is damaged: {e}"))?;
            Ok(short.into())
        });
        match short {
            Ok(short) => Ok(Some(short.clone())),
            Err(e) => Err(input.bad(converter.name(), format!("needs {}, {e}", needed.path))),
        }
    }
}

pub trait Converter: Sync {
    /// Short name for messages, such as `yaz0`.
    fn name(&self) -> &'static str;

    /// Whether this converter handles the file. Look at the contents as well as the extension where possible.
    fn matches(&self, input: &Input) -> bool;

    /// True if [`matches`](Self::matches) goes by a signature that can't be there by chance, whatever the file is
    /// called. Such a claim wins over claims by name: a compressed `x.bcsv` has to be unpacked first.
    fn by_signature(&self) -> bool {
        false
    }

    /// The other file it has to read, for files directly on the disc. Such a converter has to know its files by name
    /// alone. The converter gets it from [`Input::needed`].
    fn needs(&self) -> Option<Needed> {
        None
    }

    /// Whether a file that is Yaz0 inside an archive goes into the pack as it is. Only for files that the game copies out
    /// of the archive with `readResource`, which unpacks on the way, and that conversion doesn't change.
    fn stays_packed(&self) -> bool {
        false
    }

    /// Must be deterministic: integer math, outputs in a fixed order.
    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError>;
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum ConvertError {
    /// No converter claims the file.
    UnknownType {
        path: String,
    },
    /// Two converters claim it, so which one ran would depend on list order.
    Ambiguous {
        path: String,
        first: &'static str,
        second: &'static str,
    },
    TooDeep {
        path: String,
    },
    /// The converter found something wrong in the data.
    Bad {
        path: String,
        converter: &'static str,
        reason: String,
    },
    /// The receiver of an output failed, for example the pack writer.
    Output(String),
}

impl fmt::Display for ConvertError {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        match self {
            Self::UnknownType { path } => {
                write!(f, "{path}: unknown file type, no converter for it")
            }
            Self::Ambiguous {
                path,
                first,
                second,
            } => write!(f, "{path}: claimed by both {first} and {second}"),
            Self::TooDeep { path } => write!(f, "{path}: more than {MAX_DEPTH} archives deep"),
            Self::Bad {
                path,
                converter,
                reason,
            } => write!(f, "{path}: {converter}: {reason}"),
            Self::Output(reason) => f.write_str(reason),
        }
    }
}

impl std::error::Error for ConvertError {}

/// A "copy as is" rule: files the console reads exactly as they are on the disc. List one per type, with a comment
/// that says why its bytes need no swapping.
pub struct CopyAsIs {
    pub name: &'static str,
    pub extensions: &'static [&'static str],
    pub kind: Kind,
    pub flags: u8,
}

impl Converter for CopyAsIs {
    fn name(&self) -> &'static str {
        self.name
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(self.extensions)
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        emit(Output {
            path: input.path.into(),
            kind: self.kind,
            flags: self.flags,
            data: input.data.to_vec(),
        })
    }
}

/// Converts one file with [`CONVERTERS`], or with the list its container was given.
pub fn convert(input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
    convert_with(input.list, input, emit)
}

/// Same, with a given list, which also applies to files inside this one.
pub fn convert_with(
    list: &[&dyn Converter],
    input: &Input,
    emit: &mut Emit,
) -> Result<(), ConvertError> {
    let input = &Input { list, ..*input };
    // A caller that forgot to ask would otherwise pack a file that is meant to stay out.
    if input.depth == 0 && skip::find(input.path).is_some() {
        return Err(input.bad(
            "skip",
            "left out on purpose: ask conv::skip::find before converting",
        ));
    }
    claim(list, input)?.convert(input, emit)
}

/// The one converter that handles a file.
fn claim<'a>(list: &[&'a dyn Converter], input: &Input) -> Result<&'a dyn Converter, ConvertError> {
    let claims: Vec<_> = list.iter().filter(|c| c.matches(input)).collect();
    let signed = claims.iter().any(|c| c.by_signature());
    let mut claims = claims.iter().filter(|c| c.by_signature() == signed);
    let Some(first) = claims.next() else {
        return Err(ConvertError::UnknownType {
            path: input.path.into(),
        });
    };
    if let Some(second) = claims.next() {
        return Err(ConvertError::Ambiguous {
            path: input.path.into(),
            first: first.name(),
            second: second.name(),
        });
    }
    Ok(**first)
}

/// Big-endian reads for converters. `None` past the end, so a damaged file can't cause a panic.
pub(crate) mod be {
    pub fn u32(data: &[u8], at: usize) -> Option<u32> {
        let bytes = data.get(at..at.checked_add(4)?)?.try_into().ok()?;
        Some(u32::from_be_bytes(bytes))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    struct Ext(&'static str);
    impl Converter for Ext {
        fn name(&self) -> &'static str {
            self.0
        }
        fn matches(&self, input: &Input) -> bool {
            input.path.ends_with(self.0)
        }
        fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
            emit(Output {
                path: input.path.into(),
                kind: Kind::RAW,
                flags: 0,
                data: input.data.to_vec(),
            })
        }
    }

    fn run(list: &[&dyn Converter], path: &str) -> Result<Vec<Output>, ConvertError> {
        let mut out = Vec::new();
        convert_with(list, &Input::new(path, b"abc"), &mut |o| {
            out.push(o);
            Ok(())
        })?;
        Ok(out)
    }

    #[test]
    fn unknown_type_is_an_error() {
        let e = run(&[&Ext(".a")], "x.b").unwrap_err();
        assert_eq!(e, ConvertError::UnknownType { path: "x.b".into() });
        let e = convert(&Input::new("x.nope", b""), &mut |_| Ok(())).unwrap_err();
        assert!(matches!(e, ConvertError::UnknownType { .. }));
    }

    #[test]
    fn one_claim_converts_and_two_are_an_error() {
        assert_eq!(run(&[&Ext(".a"), &Ext(".b")], "x.b").unwrap().len(), 1);
        let e = run(&[&Ext(".b"), &Ext("x.b")], "x.b").unwrap_err();
        assert!(matches!(e, ConvertError::Ambiguous { .. }));
    }

    #[test]
    fn copying_needs_a_named_rule() {
        let rule = CopyAsIs {
            name: "movie",
            extensions: &["thp"],
            kind: Kind::MOVIE,
            flags: 0,
        };
        let out = run(&[&rule], "a.b/x.THP").unwrap();
        assert_eq!(
            (out[0].kind, out[0].data.as_slice()),
            (Kind::MOVIE, &b"abc"[..])
        );
        for path in ["a.thp/x", "thp", "x.thp2", "x.thp."] {
            assert!(matches!(
                run(&[&rule], path),
                Err(ConvertError::UnknownType { .. })
            ));
        }
    }

    #[test]
    fn a_skipped_file_does_not_convert_by_mistake() {
        let e = run(&[&Ext(".bnr")], "Opening.bnr").unwrap_err();
        assert!(matches!(
            e,
            ConvertError::Bad {
                converter: "skip",
                ..
            }
        ));
    }

    #[test]
    fn nesting_stops() {
        let mut input = Input::new("a", b"");
        for _ in 0..MAX_DEPTH {
            input = input.nested("a", b"").unwrap();
        }
        assert!(input.nested("a", b"").is_err());
    }
}
