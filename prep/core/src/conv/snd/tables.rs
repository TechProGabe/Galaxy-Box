//! The sound archive (`SMR.szs`, "BAA") and what lies in it besides waves: banks, sound tables, effect sequences.
//! The structs are those of JAudio2 in Petari, named at each function.

use super::swap::{plus, Swap};
use super::waves::{self, Record};

pub struct Archive {
    pub data: Vec<u8>,
    pub waves: Vec<Record>,
    /// Banks whose size had to be put right.
    pub corrected: usize,
}

/// `JAUAudioArcInterpreter::readCommand_`: a list of commands, most with offsets of what they are about.
pub fn archive(data: &[u8]) -> Result<Archive, String> {
    let mut swap = Swap::new(data);
    let s = &mut swap;
    let mut records = Vec::new();
    let (mut places, mut banks) = (vec![data.len()], Vec::new());
    // Names are compared as numbers.
    if s.tag(0)? != b"AA_<" {
        return Err("not a sound archive".into());
    }
    s.words(0, 1)?;
    let mut at = 4;
    loop {
        let tag = s.tag(at)?;
        let words = match tag {
            b"ws  " | b"bms " => 3,
            b"bnk " | b"bl_<" | b"bsc " | b"bst " | b"bstn" | b"vbnk" => 2,
            b"bmsa" | b"dsqb" | b"bsft" => 1,
            b">_bl" | b">_AA" | b"sect" => 0,
            _ => {
                let tag = tag.escape_ascii();
                return Err(format!("unknown command \"{tag}\" at {at:#x}"));
            }
        };
        s.words(at, 1)?;
        let n = s.array(at + 4, words)?;
        let failed = |e: String| format!("{} at {at:#x}: {e}", tag.escape_ascii());
        // Where something begins or ends.
        places.extend(match tag {
            b"ws  " | b"bnk " | b"bms " => &n[1..],
            b"bst " | b"bstn" | b"bsc " | b"bsft" => &n[..],
            _ => &[],
        });
        match tag {
            b">_AA" => break,
            b"ws  " => waves::table(s, n[1], &mut records).map_err(failed)?,
            b"bnk " => banks.push(bank(s, n[1]).map_err(failed)?),
            b"bsc " => effects(s, n[0], n[1]).map_err(failed)?,
            b"bst " => sounds(s, n[0]).map_err(failed)?,
            b"bstn" => names(s, n[0]).map_err(failed)?,
            // A sequence, which stays big-endian.
            b"bms " => s.rest(n[1], n[2]).map_err(failed)?,
            b"bsft" => files(s, n[0]).map_err(failed)?,
            b"sect" => {
                s.bytes(at + 4, 4)?;
                at += 4;
            }
            _ => {}
        }
        at += 4 + words * 4;
    }
    // Some of the disc's banks are 4 or 8 bytes longer than they say. The game never looks; the console's check of a damaged bank does.
    let mut corrected = 0;
    for bank in banks.iter().filter(|b| b.used > b.size) {
        let room = places.iter().filter(|p| **p > bank.base).min();
        let room = room.map_or(0, |p| p - bank.base);
        if bank.used > room {
            return Err(format!(
                "the bank at {:#x} takes {} bytes, and there are {room}",
                bank.base, bank.used
            ));
        }
        s.put(bank.base + 4, bank.used)?;
        corrected += 1;
    }
    let mut data = swap.finish();
    waves::update(&mut data, &records)?;
    Ok(Archive {
        data,
        waves: records,
        corrected,
    })
}

/// Where a bank is, how long it says that it is, and how long it is.
struct Bank {
    base: usize,
    size: usize,
    used: usize,
}

/// `JASBNKParser::Ver1`.
fn bank(s: &mut Swap, base: usize) -> Result<Bank, String> {
    s.end = base;
    if s.tag(base)? != b"IBNK" {
        return Err("not a bank".into());
    }
    s.words(base, 4)?;
    let (size, version) = (s.word(base + 4)?, s.word(base + 12)?);
    if version != 1 {
        return Err(format!("bank version {version}"));
    }
    let end = plus(base, size)?;
    let mut parts = base;
    let (mut oscillators, mut envelopes, mut list) = (None, None, None);
    let mut at = base + 0x20;
    // The game takes the first of each kind.
    while at < end {
        let tag = s.tag(at)?;
        s.words(at, 2)?;
        let size = s.word(at + 4)?;
        if envelopes.is_none() || oscillators.is_none() || list.is_none() {
            parts = plus(at + 8, size)?;
        }
        match tag {
            b"ENVT" if envelopes.is_none() => {
                // Points of an envelope: three s16 each.
                s.halves(at + 8, size / 2)?;
                envelopes = Some(size);
            }
            b"OSCT" if oscillators.is_none() => {
                let count = s.take(at + 8)?;
                for i in 0..count {
                    let o = plus(at + 12, i.saturating_mul(0x1C))?;
                    s.words(o, 1)?;
                    s.bytes(o + 4, 4)?;
                    s.words(o + 8, 5)?;
                }
                oscillators = Some((at + 12, count));
            }
            b"LIST" if list.is_none() => list = Some(s.list(at + 8)?),
            _ => {}
        }
        at = (plus(at, size)? + 0xB) & !3;
    }
    let (Some(envelopes), Some((first, oscillators)), Some(list)) = (envelopes, oscillators, list)
    else {
        return Err("a bank without ENVT, OSCT or LIST".into());
    };
    for i in 0..oscillators {
        let o = first + i * 0x1C;
        for at in [o + 0xC, o + 0x10] {
            // Both are places in the envelopes; the game makes addresses of them without a check.
            if s.word(at)? > envelopes {
                return Err(format!("oscillator {i} has its envelope outside ENVT"));
            }
        }
    }
    for (i, offset) in list.into_iter().enumerate().filter(|l| l.1 != 0) {
        instrument(s, base, offset, oscillators).map_err(|e| format!("instrument {i}: {e}"))?;
    }
    let used = s.end.max(parts) - base;
    Ok(Bank { base, size, used })
}

fn instrument(s: &mut Swap, base: usize, offset: usize, oscillators: usize) -> Result<(), String> {
    let at = plus(base, offset)?;
    let tag = s.tag(at)?;
    s.words(at, 1)?;
    match tag {
        b"Inst" => {
            let used = s.list(at + 4)?;
            // `JASBasicInst` has room for two.
            if used.len() > 2 || used.iter().any(|o| *o >= oscillators) {
                return Err(format!("oscillators {used:?} of {oscillators}"));
            }
            let at = at + 8 + used.len() * 4;
            let list = s.list(at)?;
            let mut at = at + 4 + list.len() * 4;
            effectors(s, base, list)?;
            let regions = s.take(at)?;
            at += 4;
            for _ in 0..regions {
                // The highest key is the top byte of a number.
                s.words(at, 1)?;
                at = velocities(s, at + 4)?;
            }
            s.words(at, 2)
        }
        b"Perc" => {
            for offset in s.list(at + 4)?.into_iter().filter(|o| *o != 0) {
                let at = plus(base, offset)?;
                s.words(at, 3)?;
                s.bytes(at + 12, 2)?;
                s.halves(at + 14, 1)?;
                let list = s.list(at + 16)?;
                let next = at + 20 + list.len() * 4;
                effectors(s, base, list)?;
                velocities(s, next)?;
            }
            Ok(())
        }
        _ => Err(format!("of the unknown kind \"{}\"", tag.escape_ascii())),
    }
}

/// `TVeloData`, after their count. Gives the place behind them.
fn velocities(s: &mut Swap, at: usize) -> Result<usize, String> {
    let count = s.take(at)?;
    let mut at = at + 4;
    for _ in 0..count {
        s.bytes(at, 4)?;
        s.words(at + 4, 3)?;
        at += 16;
    }
    Ok(at)
}

/// `createEffector`.
fn effectors(s: &mut Swap, base: usize, list: Vec<usize>) -> Result<(), String> {
    for offset in list {
        let at = plus(base, offset)?;
        let tag = s.tag(at)?;
        if tag != b"Rand" && tag != b"Sens" {
            return Err(format!("unknown effect \"{}\"", tag.escape_ascii()));
        }
        s.words(at, 1)?;
        s.bytes(at + 4, 4)?;
        s.words(at + 8, 2)?;
    }
    Ok(())
}

/// Offsets from `base`, without those that are 0 and stand for nothing.
fn below(base: usize, offsets: Vec<usize>) -> Result<Vec<usize>, String> {
    let there = offsets.into_iter().filter(|o| *o != 0);
    there.map(|o| plus(base, o)).collect()
}

/// The start of `JAUSoundTable` and `JAUSoundNameTable`. Gives the places of the sections.
fn root(s: &mut Swap, base: usize, tag: &[u8; 4]) -> Result<Vec<usize>, String> {
    if s.tag(base)? != tag {
        return Err(format!("not a {} table", tag.escape_ascii()));
    }
    s.words(base, 4)?;
    let root = plus(base, s.word(base + 12)?)?;
    let sections = s.list(root)?;
    below(base, sections)
}

/// `JAUSoundTable`.
fn sounds(s: &mut Swap, base: usize) -> Result<(), String> {
    for section in root(s, base, b"BST ")? {
        let groups = s.list(section)?;
        for group in below(base, groups)? {
            s.words(group, 2)?;
            let count = s.word(group)?;
            for item in s.array(group + 8, count)? {
                let (kind, offset) = (item >> 24, item & 0xFF_FFFF);
                if offset == 0 {
                    continue;
                }
                let at = plus(base, offset)?;
                s.bytes(at, 2)?;
                match kind & 0xF0 {
                    0x50 => s.halves(at + 2, 2)?,
                    0x60 => s.halves(at + 2, 3)?,
                    0x70 => {
                        s.halves(at + 2, 1)?;
                        let path = s.take(at + 4)?;
                        s.text(plus(base, path)?)?;
                    }
                    _ => return Err(format!("a sound of the unknown kind {kind:#x}")),
                }
            }
        }
    }
    Ok(())
}

/// `JAUSoundNameTable`: one more word in front of the groups, and the group's own name in front of the items.
fn names(s: &mut Swap, base: usize) -> Result<(), String> {
    for section in root(s, base, b"BSTN")? {
        s.words(section, 2)?;
        let count = s.word(section)?;
        let groups = s.array(section + 8, count)?;
        for group in below(base, groups)? {
            s.words(group, 2)?;
            let count = s.word(group)?;
            let mut texts = s.array(group + 8, count)?;
            texts.push(s.word(group + 4)?);
            for text in below(base, texts)? {
                s.text(text)?;
            }
        }
    }
    Ok(())
}

/// `JAUSeqCollection`: two levels of tables, then sequences, which stay big-endian.
fn effects(s: &mut Swap, base: usize, end: usize) -> Result<(), String> {
    if s.tag(base)?[..2] != *b"SC" {
        return Err("not a collection of sequences".into());
    }
    s.bytes(base, 2)?;
    s.halves(base + 2, 1)?;
    s.words(base + 4, 1)?;
    let groups = s.word(base)? & 0xFFFF;
    let mut first = plus(base, 8 + groups * 4)?;
    let tables = s.array(base + 8, groups)?;
    for table in below(base, tables)? {
        let sequences = s.list(table)?;
        first = first.max(table + 4 + sequences.len() * 4);
        for sequence in below(base, sequences)? {
            if sequence >= end {
                return Err(format!("a sequence at {sequence:#x}, behind the end"));
            }
        }
    }
    // Everything else, wherever it lies between the tables.
    s.rest(base, end)
}

/// `JAUStreamFileTable`.
fn files(s: &mut Swap, base: usize) -> Result<(), String> {
    if s.tag(base)? != b"bsft" {
        return Err("not a table of stream files".into());
    }
    s.bytes(base, 4)?;
    let paths = s.list(base + 4)?;
    for path in below(base, paths)? {
        s.text(path)?;
    }
    Ok(())
}
