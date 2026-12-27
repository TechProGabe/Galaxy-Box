//! The exception list: which textures get a fixed format. The list itself is `exceptions.txt`.

use super::nv::NvFormat;
use super::TexError;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Rule {
    Format(NvFormat),
    Exact,
    /// [`Self::Exact`], and a format whose bytes the console can use to move another texture: not a compressed one, however
    /// exact, and none with fewer than 5 bits a channel (`resolve_offsets` in `src/sdk/gx/draw.cpp`).
    Offsets,
    /// Moves another texture and is drawn as a picture too: stored twice, as a picture like any other and by [`Self::OnlyOffsets`].
    Both,
    /// [`Self::Offsets`] for what is never drawn and what no code of the game writes to: red, which GX doesn't read there, may be left out,
    /// and archives may share it.
    OnlyOffsets,
    KeepGx,
}

impl Rule {
    pub fn offsets(self) -> bool {
        matches!(self, Rule::Offsets | Rule::OnlyOffsets)
    }

    /// For a texture that indirect stages read, or not, and that is drawn itself, or not.
    pub fn for_uses(moves: bool, drawn: bool) -> Option<Rule> {
        moves.then_some(if drawn { Rule::Both } else { Rule::Offsets })
    }
}

/// The rule for a texture, if the built-in list has one.
pub fn rule_for(name: &str) -> Option<Rule> {
    // The list is a dozen lines, and a test checks that it parses.
    find(include_str!("exceptions.txt"), name).unwrap_or(None)
}

/// The first rule in `list` whose pattern matches. Fails if any line up to there is malformed.
pub fn find(list: &str, name: &str) -> Result<Option<Rule>, TexError> {
    let name = name.to_ascii_lowercase();
    for line in list.lines().map(str::trim) {
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let (pattern, rule) = line
            .rsplit_once('=')
            .ok_or(TexError("exception list: a line has no '='"))?;
        let rule = match rule.trim() {
            "exact" => Rule::Exact,
            "offsets" => Rule::Offsets,
            "both" => Rule::Both,
            "gx" => Rule::KeepGx,
            f => Rule::Format(
                NvFormat::from_name(f).ok_or(TexError("exception list: unknown rule"))?,
            ),
        };
        let pattern = pattern.trim().to_ascii_lowercase();
        if glob(pattern.as_bytes(), name.as_bytes()) {
            return Ok(Some(rule));
        }
    }
    Ok(None)
}

fn glob(pattern: &[u8], text: &[u8]) -> bool {
    let (mut p, mut t) = (0, 0);
    // Where to go on from if a guess for the last * turns out wrong.
    let mut retry = None;
    while t < text.len() {
        match pattern.get(p) {
            Some(b'*') => {
                retry = Some((p + 1, t));
                p += 1;
            }
            Some(c) if *c == b'?' || *c == text[t] => {
                p += 1;
                t += 1;
            }
            _ => {
                let Some((after, from)) = retry else {
                    return false;
                };
                retry = Some((after, from + 1));
                (p, t) = (after, from + 1);
            }
        }
    }
    pattern[p..].iter().all(|c| *c == b'*')
}
