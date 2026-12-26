//! What lies where in the banks of instruments, against the rules of the console's check (`src/sdk/ax/check.cpp`). That one refuses a
//! bank at the first thing that breaks a rule; here all of them are written down, as numbers.

use super::le32;

/// One bank of a converted sound archive.
#[derive(Debug, Default, PartialEq, Eq)]
pub(super) struct Bank {
    pub number: u32,
    /// As it says itself, and up to the next thing in the archive.
    pub size: usize,
    pub room: usize,
    /// The end of the last thing that the game reads in it.
    pub used: usize,
    /// Its parts up to the last one that the game needs: name, place and size.
    pub parts: Vec<(String, usize, usize)>,
    pub wrong: Vec<Wrong>,
}

/// Something that isn't inside of the bank, or not on a multiple of 4.
#[derive(Debug, PartialEq, Eq)]
pub(super) struct Wrong {
    pub what: String,
    pub at: usize,
    pub bytes: usize,
}

struct Walk<'a> {
    data: &'a [u8],
    bank: Bank,
}

impl Walk<'_> {
    /// A place that the game reads. None: not even in the archive.
    fn has(&mut self, what: &str, at: usize, bytes: usize) -> Option<()> {
        let end = at.checked_add(bytes)?;
        self.bank.used = self.bank.used.max(end);
        if end > self.bank.size || at % 4 != 0 {
            let what = what.to_string();
            self.bank.wrong.push(Wrong { what, at, bytes });
        }
        (end <= self.data.len()).then_some(())
    }

    fn word(&mut self, what: &str, at: usize) -> Option<usize> {
        self.has(what, at, 4)?;
        le32(self.data, at).map(|n| n as usize)
    }

    fn effects(&mut self, what: &str, at: usize) -> Option<usize> {
        let count = self.word(&format!("{what}, count of effects"), at)?;
        for i in 0..count {
            let effect = self.word(
                &format!("{what}, effect {i} of {count}, its offset"),
                at + 4 + i * 4,
            )?;
            self.has(&format!("{what}, effect {i} of {count}"), effect, 16)?;
        }
        Some(at + 4 + count * 4)
    }

    fn regions(&mut self, what: &str, at: usize) -> Option<usize> {
        let count = self.word(&format!("{what}, count of velocities"), at)?;
        let bytes = count.checked_mul(16)?;
        self.has(&format!("{what}, {count} velocities"), at + 4, bytes)?;
        Some(at + 4 + bytes)
    }

    fn walk(&mut self) -> Option<()> {
        let mut at = 0x20;
        let mut found = [0; 3];
        while found.contains(&0) && at + 8 <= self.bank.size {
            let (kind, size) = (le32(self.data, at)?, self.word("a part's head", at + 4)?);
            let name = String::from_utf8_lossy(&kind.to_be_bytes())
                .escape_default()
                .to_string();
            self.bank.parts.push((name.clone(), at, size));
            // The size itself is only a way to the next part.
            if at + 8 + size > self.bank.size {
                let what = format!("part {name}");
                self.bank.wrong.push(Wrong {
                    what,
                    at: at + 8,
                    bytes: size,
                });
            }
            for (place, tag) in found.iter_mut().zip([b"ENVT", b"OSCT", b"LIST"]) {
                if *place == 0 && kind == u32::from_be_bytes(*tag) {
                    *place = at;
                }
            }
            at = at.checked_add(size)?.checked_add(0xB)? & !3;
        }
        let [_, oscillators, list] = found;
        if found.contains(&0) {
            return None;
        }
        let count = self.word("count of oscillators", oscillators + 8)?;
        self.has(
            &format!("{count} oscillators"),
            oscillators + 12,
            count.checked_mul(28)?,
        )?;
        let count = self.word("count of instruments", list + 8)?;
        for i in 0..count {
            let at = self.word(
                &format!("offset of instrument {i} of {count}"),
                list + 12 + i * 4,
            )?;
            if at != 0 {
                // One that leads nowhere at all doesn't keep the others from being looked at.
                let _ = self.instrument(&format!("instrument {i} of {count}"), at);
            }
        }
        Some(())
    }

    fn instrument(&mut self, what: &str, at: usize) -> Option<()> {
        let kind = self.word(what, at)? as u32;
        if kind == u32::from_be_bytes(*b"Inst") {
            let used = self.word(&format!("{what}, count of oscillators"), at + 4)?;
            self.has(
                &format!("{what}, {used} oscillators"),
                at + 8,
                used.checked_mul(4)?,
            )?;
            let mut at = self.effects(what, at + 8 + used * 4)?;
            let keys = self.word(&format!("{what}, count of keys"), at)?;
            at += 4;
            for key in 0..keys {
                let what = format!("{what}, key {key} of {keys}");
                self.has(&what, at, 4)?;
                at = self.regions(&what, at + 4)?;
            }
            self.has(&format!("{what}, volume and pitch"), at, 8)?;
        } else if kind == u32::from_be_bytes(*b"Perc") {
            let drums = self.word(&format!("{what}, count of drums"), at + 4)?;
            for drum in 0..drums {
                let what = format!("{what}, drum {drum} of {drums}");
                let place = self.word(&format!("{what}, its offset"), at + 8 + drum * 4)?;
                if place != 0 {
                    self.has(&what, place + 4, 12)?;
                    let next = self.effects(&what, place + 16)?;
                    self.regions(&what, next)?;
                }
            }
        }
        Some(())
    }
}

/// `data` begins with the bank, and goes on to the archive's end.
pub(super) fn look(data: &[u8], room: usize) -> Option<Bank> {
    let word = |at: usize| le32(data, at);
    let bank = Bank {
        number: word(8)?,
        size: word(4)? as usize,
        room,
        ..Default::default()
    };
    let mut walk = Walk { data, bank };
    walk.walk();
    Some(walk.bank)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A bank as the console has it: one instrument without keys at the very end.
    fn made() -> Vec<u8> {
        let tag = |t: &[u8; 4]| u32::from_be_bytes(*t);
        let mut words = vec![tag(b"IBNK"), 0, 7, 1, 0, 0, 0, 0];
        words.extend([tag(b"ENVT"), 0, tag(b"OSCT"), 4, 0]);
        words.extend([tag(b"LIST"), 8, 1, 17 * 4]);
        words.extend([tag(b"Inst"), 0, 0, 0, 0, 0]);
        words[1] = words.len() as u32 * 4;
        words.iter().flat_map(|w| w.to_le_bytes()).collect()
    }

    #[test]
    fn what_is_behind_the_end_is_told() {
        let mut data = made();
        let bank = look(&data, data.len()).unwrap();
        assert_eq!(
            (bank.number, bank.used, bank.parts.len()),
            (7, data.len(), 3)
        );
        assert_eq!(bank.wrong, []);
        // The bank says it is 8 bytes shorter than it is.
        let size = data.len() as u32 - 8;
        data[4..8].copy_from_slice(&size.to_le_bytes());
        let bank = look(&data, data.len()).unwrap();
        let what = "instrument 0 of 1, volume and pitch".to_string();
        let at = data.len() - 8;
        assert_eq!(bank.wrong, [Wrong { what, at, bytes: 8 }]);
        // And no damage makes it read elsewhere or stop.
        for i in 0..data.len() {
            for value in [1, 0x7F, 0xFF] {
                let mut bad = made();
                bad[i] = value;
                look(&bad, 0);
            }
        }
        for n in 0..data.len() {
            look(&data[..n], n);
        }
    }
}
