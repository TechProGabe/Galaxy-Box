//! The samples: how big each bank is once converted, and what a stage needs of them (card A04 has the reasons, in
//! `docs/audio.md`). Which bank a stage loads is in `stages.txt`; the sizes are the disc's.

use std::collections::{BTreeMap, BTreeSet};

use super::bank::{self, Bank};
use super::le32;

/// The first command of a converted sound archive.
const ARCHIVE: &[u8] = b"<_AA";
/// The file's name in front of its waves.
const NAME: usize = 0x70;

/// One wave file of a bank, from the converted wave table.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub(super) struct WaveFile {
    pub bank: u32,
    /// Its number in the bank.
    pub number: u32,
    pub name: String,
    pub waves: u64,
    /// Bytes of the longest one, and of all.
    pub longest: u64,
    pub bytes: u64,
}

#[derive(Default)]
pub(super) struct Sounds {
    pub files: Vec<WaveFile>,
    pub banks: Vec<Bank>,
    /// Converted `.aw` files by name.
    sizes: BTreeMap<String, u64>,
    pub unreadable: u64,
    /// Banks that the converter gave another size.
    pub corrected: usize,
}

impl Sounds {
    pub fn add(&mut self, path: &str, data: &[u8]) {
        let name = path.rsplit('/').next().unwrap_or(path).to_ascii_lowercase();
        if data.starts_with(ARCHIVE) {
            match archive(data) {
                Some((files, banks)) => {
                    self.files.extend(files);
                    self.banks.extend(banks);
                }
                None => self.unreadable += 1,
            }
        } else if name.ends_with(".aw") {
            self.sizes.insert(name, data.len() as u64);
        }
    }

    /// Bytes of a file as it is in the pack. None: it isn't there, or failed.
    pub fn size(&self, file: &WaveFile) -> Option<u64> {
        self.sizes.get(&file.name).copied()
    }

    /// Files that aren't as long as the table says. Two banks can name different waves of one file.
    pub fn disagree(&self) -> usize {
        let mut most: BTreeMap<&str, u64> = BTreeMap::new();
        for f in &self.files {
            *most.entry(&f.name).or_default() += f.bytes;
        }
        let wrong = |f: &&WaveFile| {
            self.size(f)
                .is_some_and(|size| size < f.bytes || size > most[f.name.as_str()])
        };
        self.files.iter().filter(wrong).count()
    }

    /// Bytes of these banks, and how many of them the disc doesn't have. `file` picks one file of the bank.
    fn banks(&self, banks: &BTreeSet<u32>, file: Option<u32>) -> (u64, usize) {
        let mut sum = (0, 0);
        for bank in banks {
            let files = self.files.iter().filter(|f| f.bank == *bank);
            let files: Vec<_> = files
                .filter(|f| file.is_none_or(|n| n == f.number))
                .map(|f| self.size(f))
                .collect();
            sum.0 += files.iter().flatten().sum::<u64>();
            sum.1 += usize::from(files.is_empty() || files.contains(&None));
        }
        sum
    }
}

/// The wave tables and banks of a converted archive. Tags are numbers there, so their letters are reversed.
fn archive(data: &[u8]) -> Option<(Vec<WaveFile>, Vec<Bank>)> {
    let mut out = Vec::new();
    let (mut starts, mut banks) = (Vec::new(), Vec::new());
    let mut at = 4;
    loop {
        let mut tag: [u8; 4] = data.get(at..at + 4)?.try_into().ok()?;
        tag.reverse();
        let words = match &tag {
            b">_AA" => break,
            b"ws  " | b"bms " => 3,
            b"bnk " | b"bl_<" | b"bsc " | b"bst " | b"bstn" | b"vbnk" => 2,
            b"bmsa" | b"dsqb" | b"bsft" | b"sect" => 1,
            b">_bl" => 0,
            _ => return None,
        };
        if &tag == b"ws  " {
            table(data, le32(data, at + 4)?, le32(data, at + 8)?, &mut out)?;
        }
        // Every word that could be a place: banks have numbers too, but those are smaller than any.
        for i in 0..if &tag == b"dsqb" { 0 } else { words } {
            starts.push(le32(data, at + 4 + i * 4)? as usize);
        }
        if &tag == b"bnk " {
            banks.push(le32(data, at + 8)? as usize);
        }
        at += 4 + words * 4;
    }
    let look = |start: &usize| {
        let after = starts.iter().filter(|s| *s > start).min();
        let bank = data.get(*start..)?;
        bank::look(bank, after.map_or(bank.len(), |a| a - start))
    };
    let banks = banks.iter().map(look).collect::<Option<_>>()?;
    Some((out, banks))
}

fn table(data: &[u8], bank: u32, base: u32, out: &mut Vec<WaveFile>) -> Option<()> {
    let base = base as usize;
    let word = |at: usize| le32(data, at).map(|n| n as usize);
    let files = base + word(base + 0x10)?;
    let groups = word(base + word(base + 0x14)? + 8)?;
    for number in 0..groups {
        let file = base + word(files + 8 + number * 4)?;
        let name = data.get(file..file + NAME)?.split(|b| *b == 0).next()?;
        // Two numbers can stand for one wave.
        let mut waves = BTreeMap::new();
        for i in 0..word(file + NAME)? {
            let wave = base + word(file + NAME + 4 + i * 4)?;
            waves.insert(word(wave + 8)?, word(wave + 0xC)? as u64);
        }
        out.push(WaveFile {
            bank,
            number: number as u32,
            name: std::str::from_utf8(name).ok()?.to_ascii_lowercase(),
            waves: waves.len() as u64,
            longest: waves.values().copied().max().unwrap_or(0),
            bytes: waves.values().sum(),
        });
    }
    Some(())
}

/// What the game loads, from `stages.txt`.
pub(super) struct Stages {
    pub room: u64,
    pub always: BTreeSet<u32>,
    player: u32,
    /// The number of Mario's file, and of Luigi's.
    files: [u32; 2],
    /// Name, scenarios and banks, in the order of the list.
    list: Vec<(&'static str, &'static str, BTreeSet<u32>)>,
}

/// What a stage needs.
#[derive(Debug, PartialEq, Eq)]
pub(super) struct Need {
    pub stage: &'static str,
    /// The scenarios, or `*` for all that have no line of their own.
    pub scenarios: &'static str,
    /// Without those that are always there.
    pub banks: BTreeSet<u32>,
    /// With Mario, and with Luigi.
    pub bytes: [u64; 2],
    /// Banks that aren't on the disc, or lack a file.
    pub missing: usize,
}

impl Stages {
    pub fn read() -> Stages {
        Self::parse(include_str!("stages.txt")).expect("tested")
    }

    fn parse(text: &'static str) -> Option<Stages> {
        let mut s = Stages {
            room: 0,
            always: BTreeSet::new(),
            player: 0,
            files: [0; 2],
            list: Vec::new(),
        };
        for line in text.lines().filter(|l| !l.starts_with('#')) {
            let (first, rest) = line.split_once(' ')?;
            let numbers = |text: &str| {
                let words = text.split_whitespace();
                words.map(|w| w.parse().ok()).collect::<Option<Vec<u32>>>()
            };
            match first {
                "room" => s.room = rest.parse().ok()?,
                "always" => s.always = numbers(rest)?.into_iter().collect(),
                "player" => {
                    let [bank, mario, luigi] = numbers(rest)?.try_into().ok()?;
                    (s.player, s.files) = (bank, [mario, luigi]);
                }
                stage => {
                    let (scenarios, banks) = rest.split_once(' ').unwrap_or((rest, ""));
                    let banks = numbers(banks)?.into_iter().collect();
                    s.list.push((stage, scenarios, banks));
                }
            }
        }
        (s.room > 0 && !s.list.is_empty()).then_some(s)
    }

    /// The console reads everything ahead up to here: a little is lost between the waves (`waves.cpp`).
    pub fn fits(&self, bytes: u64) -> bool {
        bytes <= self.room - self.room / 32
    }

    pub fn needs(&self, sounds: &Sounds) -> Vec<Need> {
        let own = |stage: &str| {
            let mut lines = self.list.iter().filter(|l| l.0 == stage && l.1 == "*");
            lines.next().map(|l| l.2.clone()).unwrap_or_default()
        };
        let need = |(stage, scenarios, banks): &(&'static str, &'static str, BTreeSet<u32>)| {
            let banks: BTreeSet<u32> = banks | &own(stage);
            let (all, mut missing) = sounds.banks(&(&banks | &self.always), None);
            let players = self
                .files
                .map(|n| sounds.banks(&[self.player].into(), Some(n)));
            missing += usize::from(players.iter().any(|p| p.1 > 0));
            Need {
                stage,
                scenarios,
                banks,
                bytes: players.map(|p| all + p.0),
                missing,
            }
        };
        self.list.iter().map(need).collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_list_is_whole() {
        let s = Stages::read();
        assert_eq!((s.room, s.always.len(), s.player), (2_779_392, 10, 34));
        let stages: BTreeSet<_> = s.list.iter().map(|l| l.0).collect();
        let own: Vec<_> = s.list.iter().filter(|l| l.1 == "*").collect();
        assert_eq!((stages.len(), own.len()), (51, 51));
        assert!(s.list.iter().flat_map(|l| &l.2).all(|b| *b < 48));
        assert!(Stages::parse("room x\n").is_none() && Stages::parse("a * b\n").is_none());
    }

    #[test]
    fn a_stage_is_the_sum_of_its_banks() {
        let mut sounds = Sounds::default();
        // Bank n has a file of n + 1 KB; the player's has three.
        for bank in 0..48 {
            for number in 0..if bank == 34 { 3 } else { 1 } {
                let name = format!("{bank}_{number}.aw");
                sounds.add(
                    &format!("x/{name}"),
                    &vec![0; (bank + 1 + number) as usize * 1024],
                );
                sounds.files.push(WaveFile {
                    bank,
                    number,
                    name,
                    ..Default::default()
                });
            }
        }
        let stages = Stages::read();
        let needs = stages.needs(&sounds);
        let find = |sounds: &[Need], stage: &str, scenarios: &str| {
            let at = sounds
                .iter()
                .position(|n| n.stage == stage && n.scenarios == scenarios);
            (sounds[at.unwrap()].bytes, sounds[at.unwrap()].missing)
        };
        // 0 to 8 and 11, then Mario's second file or Luigi's third.
        let always = 45 + 12;
        let with = |banks: u64| [36, 37].map(|player| (always + player + banks) * 1024);
        assert_eq!(find(&needs, "CocoonExGalaxy", "*"), (with(0), 0));
        assert_eq!(
            find(&needs, "OceanRingGalaxy", "*"),
            (with(15 + 10 + 11), 0)
        );
        assert_eq!(
            find(&needs, "OceanRingGalaxy", "4"),
            (with(15 + 10 + 11 + 41), 0)
        );
        sounds.sizes.remove("14_0.aw");
        let needs = stages.needs(&sounds);
        assert_eq!(find(&needs, "OceanRingGalaxy", "*"), (with(10 + 11), 1));
        assert!(stages.fits(2_692_536) && !stages.fits(2_692_537));
    }
}
