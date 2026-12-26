//! The small tables in archives of their own. Each has one function, which swaps the whole file.

use super::swap::{plus, Swap};

/// `.bme`, melody phrases (`AudMeSeq`): a count and where each starts. The phrases are read byte by byte.
pub fn phrases(s: &mut Swap, size: usize) -> Result<(), String> {
    for start in s.list(0)? {
        if start > size {
            return Err(format!("a phrase at {start:#x}, behind the end"));
        }
    }
    s.rest(0, size)
}

/// `.bmt`, the phrases' names and settings (`AudMePlayingParamsHolder`).
pub fn phrase_names(s: &mut Swap, _: usize) -> Result<(), String> {
    s.words(0, 3)?;
    let (count, entries, names) = (s.word(0)?, s.word(4)?, s.word(8)?);
    for i in 0..count {
        let at = plus(entries, i.saturating_mul(8))?;
        s.bytes(at, 4)?;
        s.halves(at + 4, 1)?;
        s.bytes(at + 6, 2)?;
    }
    for text in s.array(names, count)? {
        s.text(text)?;
    }
    Ok(())
}

/// `.cit`, chords and scales (`AudChordTable`).
pub fn chords(s: &mut Swap, _: usize) -> Result<(), String> {
    // The first word says whether the game has made addresses of the offsets.
    if s.take(0)? != 0 || s.tag(4)? != b"CITS" {
        return Err("not a table of chords".into());
    }
    s.bytes(4, 4)?;
    s.words(8, 1)?;
    s.halves(12, 2)?;
    let counts = s.word(12)?;
    let (chords, scales) = (counts >> 16, counts & 0xFFFF);
    for at in s.array(16, chords)? {
        s.bytes(at, 8)?;
    }
    for at in s.array(16 + chords * 4, scales)? {
        for notes in s.array(at, 2)? {
            s.bytes(notes, 12)?;
        }
    }
    Ok(())
}

/// `.brs`, notes to collect (`AudRemixMgr::setRemixSeqResource`).
pub fn remixes(s: &mut Swap, size: usize) -> Result<(), String> {
    let groups = s.list(0)?.len();
    let mut at = 4 + groups * 4;
    for _ in 0..groups {
        s.words(at, 2)?;
        let (tracks, notes) = (s.word(at)?, s.word(at + 4)?);
        // A time for each note, then for each track a word and four words a note.
        s.words(at + 8, notes)?;
        at = plus(at + 8, notes.saturating_mul(4))?;
        for _ in 0..tracks {
            let words = notes.saturating_mul(4).saturating_add(1);
            s.words(at, words)?;
            at += words * 4;
        }
    }
    s.rest(at, size)
}

/// `.bct`, the sounds of the Remote's speaker (`SpkTable`).
pub fn speaker_table(s: &mut Swap, _: usize) -> Result<(), String> {
    s.words(0, 4)?;
    let (count, entries, names) = (s.word(0)?, s.word(4)?, s.word(8)?);
    if s.word(12)? != 0 {
        return Err("already has addresses in it".into());
    }
    for i in 0..count {
        let at = plus(entries, i.saturating_mul(8))?;
        s.halves(at, 1)?;
        s.bytes(at + 2, 2)?;
        s.halves(at + 4, 2)?;
    }
    for text in s.array(names, count)? {
        s.text(text)?;
    }
    Ok(())
}

/// `.csw`, their samples (`SpkWave`): 16-bit, which the game mixes itself.
pub fn speaker_waves(s: &mut Swap, _: usize) -> Result<(), String> {
    s.words(0, 1)?;
    for at in s.list(4)? {
        let size = s.take(at)?;
        s.words(at, 3)?;
        s.halves(at + 12, size / 2)?;
    }
    Ok(())
}
