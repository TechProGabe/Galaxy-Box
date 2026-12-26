//! Settings that the game reads as text (card P12).
//!
//! | file | read by |
//! |---|---|
//! | `<material>.fur.txt` | `MR::initMultiFur`, `MR::initFurParamFromDvd` |
//! | `<model>.nrm.txt` | `NormalMapBase::loadData` |
//!
//! Both go through the text byte by byte, up to the file's size, look for names in each line and read the numbers with
//! `sscanf`. So the bytes stay as they are, Shift-JIS names included, and so does the size. No other `.txt` has a
//! reader: any that turns up is an error, or left out by a rule in [`skip`](super::skip).

use super::{ConvertError, Converter, Emit, Input, Output};
use crate::pack::format::Kind;

pub struct Settings;

impl Converter for Settings {
    fn name(&self) -> &'static str {
        "txt"
    }

    fn matches(&self, input: &Input) -> bool {
        let path = input.path.to_ascii_lowercase();
        [".fur.txt", ".nrm.txt"].iter().any(|e| path.ends_with(e))
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        // Not a word of what the file says: only whether it can be text at all.
        if input.data.contains(&0) {
            return Err(input.bad(self.name(), "not text: it has a zero byte"));
        }
        emit(Output {
            path: input.path.into(),
            kind: Kind::TEXT,
            flags: 0,
            data: input.data.to_vec(),
        })
    }
}

#[cfg(test)]
mod tests {
    use super::super::convert;
    use super::*;

    fn run(path: &str, data: &[u8]) -> Result<Vec<u8>, ConvertError> {
        let mut out = Vec::new();
        convert(&Input::new(path, data), &mut |o| {
            assert_eq!((o.path.as_str(), o.kind), (path, Kind::TEXT));
            out = o.data;
            Ok(())
        })?;
        Ok(out)
    }

    #[test]
    fn only_text_that_the_game_reads() {
        let text = b"\t20\t\x83\x8C\x83C\x83\x84\x90\x94\r\n";
        for path in ["a.arc/Fur_v.fur.txt", "a.arc/a.nrm.txt"] {
            assert_eq!(run(path, text).unwrap(), text);
            assert!(matches!(run(path, b"1\0"), Err(ConvertError::Bad { .. })));
        }
        for path in ["a.arc/fur.txt", "a.arc/a.txt", "a.arc/a.nrm.txt.old"] {
            let e = run(path, text).unwrap_err();
            assert!(matches!(e, ConvertError::UnknownType { .. }), "{path}");
        }
    }
}
