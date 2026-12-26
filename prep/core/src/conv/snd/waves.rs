//! The waves: what the sound archive's wave tables say about them, and the `.aw` files that hold them.

use std::collections::BTreeMap;

use super::adpcm;
use super::afc::{Format, History};
use super::fit::{Fit, Sound};
use super::swap::{plus, Swap};
use crate::conv::be;

/// The chip counts a sound's samples with 24 bits.
const MOST_SAMPLES: usize = 1 << 24;
/// At the highest pitch the chip takes 128 samples in one step; it must not have to jump twice in one.
const SHORTEST_LOOP: usize = 256;
/// `DSBFREQUENCY_MIN` and `DSBFREQUENCY_MAX`.
const RATES: std::ops::RangeInclusive<f32> = 188.0..=191_983.0;

/// Everything that decides how a wave's samples are converted. Two entries that agree in all of it share one copy.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub struct Wave {
    offset: u32,
    format: u32,
    count: u32,
    /// Start and end, or both 0 without a loop.
    start: u32,
    end: u32,
    /// The decoder's history after a jump to the start of the loop.
    history: History,
}

impl Wave {
    /// Source samples that are ever heard.
    fn used(&self) -> usize {
        (if self.end > 0 { self.end } else { self.count }) as usize
    }

    fn looped(&self) -> Option<(usize, usize)> {
        (self.end > 0).then_some((self.start as usize, self.end as usize))
    }

    fn fit(&self) -> Result<Fit, String> {
        Fit::new(
            self.used(),
            self.looped(),
            adpcm::SAMPLES,
            SHORTEST_LOOP,
            MOST_SAMPLES,
        )
    }

    fn format(&self) -> Result<Format, String> {
        Format::from_number(self.format)
            .ok_or_else(|| format!("unknown sample format {}", self.format))
    }

    fn convert(&self, file: &[u8]) -> Result<Vec<u8>, String> {
        let (format, fit) = (self.format()?, self.fit()?);
        let from = self.offset as usize;
        let size = format.bytes(self.used());
        let data = from.checked_add(size).and_then(|end| file.get(from..end));
        let data = data.ok_or_else(|| {
            format!(
                "{size} bytes at {from:#x} of a wave are past the end ({:#x})",
                file.len()
            )
        })?;
        let mut samples = Vec::with_capacity(self.used());
        let mut history = [0; 2];
        // The loop as it is from the second time on: after its jump the Wii goes on with the stored history.
        let (start, end) = self.looped().unwrap_or((self.used(), self.used()));
        format.decode(data, 0, start, &mut history, &mut samples);
        history = self.history;
        format.decode(data, start, end, &mut history, &mut samples);
        let sound = Sound {
            samples: &samples,
            loop_start: self.looped().map(|l| l.0),
            fit,
        };
        Ok(sound.encode())
    }
}

/// The waves of every `.aw` file, by its name in small letters, in the order they are converted to.
#[derive(Default, Debug, PartialEq, Eq)]
pub struct Layout(BTreeMap<String, Vec<Wave>>);

/// Numbers of a [`Wave`] in the short form.
const NUMBERS: usize = 6;

impl Layout {
    fn add(&mut self, file: &str, wave: Wave) {
        let waves = self.0.entry(file.into()).or_default();
        // Sorted, so the result doesn't depend on which bank comes first.
        if let Err(at) = waves.binary_search(&wave) {
            waves.insert(at, wave);
        }
    }

    /// Where each wave of a file begins once converted, and the end.
    fn places(waves: &[Wave]) -> Result<Vec<usize>, String> {
        let mut at = 0;
        let mut places = vec![0];
        for w in waves {
            at += w.fit()?.samples / adpcm::SAMPLES * adpcm::BYTES;
            places.push(at);
        }
        Ok(places)
    }

    /// The short form, which goes along with every `.aw` file: words, then for each file its name.
    pub fn write(&self) -> Vec<u8> {
        let mut out = Vec::new();
        let mut word = |n: u32| out.extend_from_slice(&n.to_be_bytes());
        word(self.0.len() as u32);
        for (name, waves) in &self.0 {
            word(name.len() as u32);
            name.bytes().for_each(|b| word(b.into()));
            word(waves.len() as u32);
            for w in waves {
                let [last, before] = w.history.map(|h| u32::from(h as u16));
                [
                    w.offset,
                    w.format,
                    w.count,
                    w.start,
                    w.end,
                    last << 16 | before,
                ]
                .into_iter()
                .for_each(&mut word);
            }
        }
        out
    }

    /// The waves of one file, from the short form. None if no wave table names the file.
    fn find(short: &[u8], file: &str) -> Option<Vec<Wave>> {
        let mut words = short
            .chunks_exact(4)
            .map(|w| u32::from_be_bytes([w[0], w[1], w[2], w[3]]));
        for _ in 0..words.next()? {
            let length = words.next()? as usize;
            let name: Vec<u32> = words.by_ref().take(length).collect();
            let waves = words.next()? as usize;
            let numbers: Vec<u32> = words.by_ref().take(waves.checked_mul(NUMBERS)?).collect();
            if !name.iter().copied().eq(file.bytes().map(u32::from)) {
                continue;
            }
            let wave = |n: &[u32]| Wave {
                offset: n[0],
                format: n[1],
                count: n[2],
                start: n[3],
                end: n[4],
                history: [(n[5] >> 16) as i16, n[5] as i16],
            };
            return Some(numbers.chunks_exact(NUMBERS).map(wave).collect());
        }
        None
    }
}

/// Converts an `.aw` file. `short` is [`Layout::write`] of the sound archive that goes with it.
pub fn convert_file(path: &str, data: &[u8], short: &[u8]) -> Result<Vec<u8>, String> {
    let name = path.rsplit('/').next().unwrap_or(path).to_lowercase();
    // The game can't load a file that no table names.
    let waves = Layout::find(short, &name).unwrap_or_default();
    let mut out = Vec::new();
    for w in &waves {
        out.extend(w.convert(data)?);
    }
    Ok(out)
}

/// One wave's record in the archive.
pub struct Record {
    at: usize,
    file: String,
    wave: Wave,
    rate: f32,
}

/// `JASWSParser`: swaps the wave table at `base` and collects its waves.
pub fn table(s: &mut Swap, base: usize, records: &mut Vec<Record>) -> Result<(), String> {
    s.bytes(base, 4)?;
    s.words(base + 4, 5)?;
    let archives = plus(base, s.word(base + 0x10)?)?;
    let groups = plus(base, s.word(base + 0x14)?)?;
    s.bytes(archives, 4)?;
    let archives = s.list(archives + 4)?;
    s.bytes(groups, 4)?;
    s.words(groups + 4, 1)?;
    let groups = s.list(groups + 8)?;
    // The game goes by the groups.
    if groups.len() > archives.len() {
        return Err(format!(
            "{} wave groups, but {} files",
            groups.len(),
            archives.len()
        ));
    }
    for (group, archive) in groups.into_iter().zip(archives) {
        let (group, archive) = (plus(base, group)?, plus(base, archive)?);
        s.bytes(group, 4)?;
        s.words(group + 4, 3)?;
        let ids = plus(base, s.word(group + 12)?)?;
        s.bytes(ids, 4)?;
        let ids = s.list(ids + 4)?;
        s.bytes(archive, NAME)?;
        let waves = s.list(archive + NAME)?;
        if ids.len() > waves.len() {
            return Err(format!(
                "{} wave numbers, but {} waves",
                ids.len(),
                waves.len()
            ));
        }
        let file = name(s, archive)?;
        for (id, at) in ids.into_iter().zip(waves) {
            let (id, at) = (plus(base, id)?, plus(base, at)?);
            // Both halves at once, as the game reads them.
            let id = s.take(id)? & 0xFFFF;
            let record = record(s, at, &file).map_err(|e| format!("wave {id} of {file}: {e}"))?;
            records.push(record);
        }
    }
    Ok(())
}

const NAME: usize = 0x70;

fn name(s: &Swap, at: usize) -> Result<String, String> {
    let mut text = Vec::new();
    for i in (0..NAME).step_by(4) {
        text.extend_from_slice(s.tag(at + i)?);
    }
    let end = text.iter().position(|b| *b == 0).unwrap_or(NAME);
    match std::str::from_utf8(&text[..end]) {
        Ok(t) if t.is_ascii() && !t.contains('/') => Ok(t.to_lowercase()),
        _ => Err(format!("the wave file's name at {at:#x} is damaged")),
    }
}

fn record(s: &mut Swap, at: usize, file: &str) -> Result<Record, String> {
    s.bytes(at, 4)?;
    s.words(at + 4, 7)?;
    s.halves(at + 0x20, 2)?;
    let word = |i: usize| s.word(at + i).map(|n| n as u32);
    let (head, rate, last) = (word(0)?, f32::from_bits(word(4)?), word(0x20)?);
    if !RATES.contains(&rate) {
        return Err(format!("{rate} samples a second"));
    }
    let looped = word(0x10)? != 0;
    if looped && word(0x18)? == 0 {
        return Err("a loop that ends at sample 0".into());
    }
    let only = |n: u32| if looped { n } else { 0 };
    let last = only(last);
    let wave = Wave {
        format: head >> 16 & 0xFF,
        offset: word(8)?,
        // Behind the end of a loop nothing is ever played.
        count: if looped { 0 } else { word(0x1C)? },
        start: only(word(0x14)?),
        end: only(word(0x18)?),
        history: [(last >> 16) as i16, last as i16],
    };
    wave.format()?;
    wave.fit()?;
    Ok(Record {
        at,
        file: file.into(),
        wave,
        rate,
    })
}

pub fn layout(records: &[Record]) -> Layout {
    let mut layout = Layout::default();
    for r in records {
        layout.add(&r.file, r.wave);
    }
    layout
}

/// Writes what is new about the waves into the swapped archive.
pub fn update(out: &mut [u8], records: &[Record]) -> Result<(), String> {
    let layout = layout(records);
    let mut done: BTreeMap<usize, (&str, Wave)> = BTreeMap::new();
    let mut places = BTreeMap::new();
    for (file, waves) in &layout.0 {
        places.insert(file.as_str(), Layout::places(waves)?);
    }
    for r in records {
        // One record can stand in two groups, but it has only one place to put an offset in.
        let known = done.entry(r.at).or_insert((&r.file, r.wave));
        if *known != (&r.file, r.wave) {
            return Err(format!(
                "the wave at {:#x} belongs to {} and {}",
                r.at, known.0, r.file
            ));
        }
        let waves = &layout.0[&r.file];
        let n = waves.binary_search(&r.wave).expect("added above");
        let places = &places[r.file.as_str()];
        let fit = r.wave.fit()?;
        let mut put =
            |at: usize, bytes: &[u8]| out[r.at + at..][..bytes.len()].copy_from_slice(bytes);
        put(1, &[Format::Afc4 as u8]);
        put(4, &fit.rate(r.rate).to_le_bytes());
        if !RATES.contains(&fit.rate(r.rate)) {
            return Err(format!(
                "{} samples a second, resampled for its loop",
                fit.rate(r.rate)
            ));
        }
        let end = if fit.loop_start.is_some() {
            fit.samples
        } else {
            0
        };
        let numbers = [
            (8, places[n]),
            (0xC, places[n + 1] - places[n]),
            (0x14, fit.loop_start.unwrap_or(0)),
            (0x18, end),
            (0x1C, fit.samples),
        ];
        for (at, n) in numbers {
            let n = u32::try_from(n).map_err(|_| "a wave file over 4 GB")?;
            put(at, &n.to_le_bytes());
        }
        put(0x20, &fit.stretch().to_le_bytes());
        put(0x22, &(fit.padding as u16).to_le_bytes());
    }
    Ok(())
}

/// Whether the bytes are a sound archive: its first command, which no other file starts with.
pub fn is_archive(data: &[u8]) -> bool {
    be::u32(data, 0) == Some(u32::from_be_bytes(*b"AA_<"))
}
