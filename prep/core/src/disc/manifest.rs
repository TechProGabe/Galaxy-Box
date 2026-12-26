//! The list of a disc's files: paths, sizes and hashes only. Made once by the owner, see `prep/manifest/README.md`.

use std::fmt::Write;

use super::DiscError;
use crate::pack::sha1::{hex, Digest};

const FORMAT: u32 = 1;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Sum {
    pub size: u32,
    pub sha1: Digest,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Manifest {
    pub disc_id: String,
    pub revision: u8,
    pub main_dol: Sum,
    /// Sorted by path without regard to capitals.
    pub files: Vec<(String, Sum)>,
}

impl Manifest {
    /// The same manifest always gives the same bytes.
    pub fn to_json(&self) -> String {
        let sum = |s: &Sum| format!("\"size\": {}, \"sha1\": \"{}\"", s.size, hex(&s.sha1));
        let mut out = format!(
            "{{\n  \"format\": {FORMAT},\n  \"disc_id\": {},\n  \"revision\": {},\n  \"main_dol\": {{{}}},\n  \"files\": [",
            quoted(&self.disc_id),
            self.revision,
            sum(&self.main_dol)
        );
        for (i, (path, s)) in self.files.iter().enumerate() {
            let comma = if i > 0 { "," } else { "" };
            let _ = write!(
                out,
                "{comma}\n    {{\"path\": {}, {}}}",
                quoted(path),
                sum(s)
            );
        }
        out.push_str("\n  ]\n}\n");
        out
    }

    /// Reads what [`Manifest::to_json`] wrote. Line endings and spacing may differ, the order of the fields may not.
    pub fn from_json(text: &str) -> Result<Self, DiscError> {
        let mut p = Parser(text);
        p.all(&["{", "\"format\"", ":"])?;
        if p.number()? != FORMAT {
            return Err(DiscError::BadManifest(
                "made for another version of the tool",
            ));
        }
        p.all(&[",", "\"disc_id\"", ":"])?;
        let disc_id = p.string()?;
        p.all(&[",", "\"revision\"", ":"])?;
        let revision = u8::try_from(p.number()?).map_err(|_| BAD)?;
        p.all(&[",", "\"main_dol\"", ":", "{"])?;
        let main_dol = p.sum()?;
        p.all(&["}", ",", "\"files\"", ":", "["])?;
        let mut files = Vec::new();
        while p.next("{") {
            p.all(&["\"path\"", ":"])?;
            let path = p.string()?;
            p.all(&[","])?;
            files.push((path, p.sum()?));
            p.all(&["}"])?;
            if !p.next(",") {
                break;
            }
        }
        p.all(&["]", "}"])?;
        let sorted =
            |w: &[(String, Sum)]| w[0].0.to_ascii_lowercase() < w[1].0.to_ascii_lowercase();
        if !p.0.trim_start().is_empty() || !files.windows(2).all(sorted) {
            return Err(BAD);
        }
        Ok(Manifest {
            disc_id,
            revision,
            main_dol,
            files,
        })
    }
}

const BAD: DiscError = DiscError::BadManifest("it isn't as the tool wrote it");

/// Disc paths are printable ASCII without backslashes, so a quote is all there is to escape.
fn quoted(s: &str) -> String {
    format!("\"{}\"", s.replace('"', "\\\""))
}

struct Parser<'a>(&'a str);

impl Parser<'_> {
    fn next(&mut self, token: &str) -> bool {
        match self.0.trim_start().strip_prefix(token) {
            Some(rest) => {
                self.0 = rest;
                true
            }
            None => false,
        }
    }

    fn all(&mut self, tokens: &[&str]) -> Result<(), DiscError> {
        tokens.iter().all(|t| self.next(t)).then_some(()).ok_or(BAD)
    }

    fn number(&mut self) -> Result<u32, DiscError> {
        let text = self.0.trim_start();
        let end = text
            .find(|c: char| !c.is_ascii_digit())
            .unwrap_or(text.len());
        self.0 = &text[end..];
        text[..end].parse().map_err(|_| BAD)
    }

    fn string(&mut self) -> Result<String, DiscError> {
        self.all(&["\""])?;
        let mut out = String::new();
        let mut chars = self.0.chars();
        loop {
            match chars.next() {
                Some('"') => break,
                Some('\\') => out.push(chars.next().filter(|c| *c == '"').ok_or(BAD)?),
                Some(c) => out.push(c),
                None => return Err(BAD),
            }
        }
        self.0 = chars.as_str();
        Ok(out)
    }

    fn sum(&mut self) -> Result<Sum, DiscError> {
        self.all(&["\"size\"", ":"])?;
        let size = self.number()?;
        self.all(&[",", "\"sha1\"", ":"])?;
        let text = self.string()?;
        let mut sha1 = Digest::default();
        if text.len() != sha1.len() * 2 {
            return Err(BAD);
        }
        for (d, pair) in sha1.iter_mut().zip(text.as_bytes().chunks_exact(2)) {
            let digit = |b: u8| (b as char).to_digit(16).ok_or(BAD);
            *d = (digit(pair[0])? << 4 | digit(pair[1])?) as u8;
        }
        Ok(Sum { size, sha1 })
    }
}
