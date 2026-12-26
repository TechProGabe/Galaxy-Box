//! Converters from Wii data to what the console loads.
//!
//! One source file goes in as bytes and a path; one or more pack files come out, each with its type and flags.
//! A file that no converter claims is an error, never a copy: an unswapped file would only show up later as a
//! crash on the console. Files that really are kept as is need a converter that says so by name.

use std::fmt;

use crate::pack::format::Kind;

/// Archives can hold archives. More levels than this is a damaged or hostile file.
pub const MAX_DEPTH: u8 = 4;

/// One source file.
#[derive(Clone, Copy, Debug)]
pub struct Input<'a> {
    /// Path on the disc, `/` between folders, no leading `/`.
    pub path: &'a str,
    pub data: &'a [u8],
    depth: u8,
}

impl<'a> Input<'a> {
    pub fn new(path: &'a str, data: &'a [u8]) -> Self {
        Input {
            path,
            data,
            depth: 0,
        }
    }

    /// A file found inside this one. Pass the result to [`convert`].
    pub fn nested<'b>(&self, path: &'b str, data: &'b [u8]) -> Result<Input<'b>, ConvertError> {
        if self.depth >= MAX_DEPTH {
            return Err(ConvertError::TooDeep { path: path.into() });
        }
        Ok(Input {
            path,
            data,
            depth: self.depth + 1,
        })
    }
}

/// One converted file, ready for the pack.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Output {
    pub path: String,
    pub kind: Kind,
    /// `FLAG_*` bits from [`crate::pack::format`].
    pub flags: u8,
    pub data: Vec<u8>,
}

/// Where outputs go, one at a time, so a big archive never has all its converted files in memory at once.
pub type Emit<'e> = dyn FnMut(Output) -> Result<(), ConvertError> + 'e;

pub trait Converter: Sync {
    /// Short name for messages, such as `yaz0`.
    fn name(&self) -> &'static str;

    /// Whether this converter handles the file. Look at the contents as well as the extension where possible.
    fn matches(&self, input: &Input) -> bool;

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

/// Every converter. Add yours here.
pub static CONVERTERS: &[&dyn Converter] = &[];

/// Converts one file with [`CONVERTERS`].
pub fn convert(input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
    convert_with(CONVERTERS, input, emit)
}

/// Same, with a given list.
pub fn convert_with(
    list: &[&dyn Converter],
    input: &Input,
    emit: &mut Emit,
) -> Result<(), ConvertError> {
    let mut claims = list.iter().filter(|c| c.matches(input));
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
    first.convert(input, emit)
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
    fn nesting_stops() {
        let mut input = Input::new("a", b"");
        for _ in 0..MAX_DEPTH {
            input = input.nested("a", b"").unwrap();
        }
        assert!(input.nested("a", b"").is_err());
    }
}
