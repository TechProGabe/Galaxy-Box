//! `.gst`: a recorded race for `GhostPlayer`, the ghost of Mario or Luigi that runs against the player (card P12).
//!
//! The file is a row of packets, one for each frame. `GhostPlayer::receiveGhostPacket` reads each with
//! `GhostPacket::read`, which copies bytes into numbers, so the numbers have to be little-endian here. Bytes, names and
//! the length of everything stay.
//!
//! | bytes | what | if this bit is set |
//! |---|---|---|
//! | 1 | number of the packet, one more than the last | always |
//! | 1 | size of the packet, this head included | always |
//! | 2 | the bits | always |
//! | 3 x 2 | position | 0x0001 |
//! | 3 x 1 | velocity | 0x0800 |
//! | 3 x 1 | scale | 0x0400 |
//! | 1, 1, 1 | rotation about x, y, z | 0x0002, 0x0004, 0x0008 |
//! | text | name of an animation, ends in a zero | 0x0010 |
//! | 4 | hash of an animation's name | 0x2000 |
//! | 2 | frame of the animation | 0x0020 |
//! | 1, 1, 1, 1 | weights of the animation's tracks | 0x0040, 0x0080, 0x0100, 0x0200 |
//! | 1 | speed of the animation | 0x1000 |
//!
//! The game never asks for 0x4000 and 0x8000, which the disc's races have. It goes on by the packet's size, so bytes that belong to them
//! are never read and stay as they are.
//!
//! The game looks at the number behind each packet. If that isn't the next one, it stays where it is for good.

use super::{ConvertError, Converter, Emit, Input, Output};
use crate::pack::format::Kind;

pub struct Recording;

impl Converter for Recording {
    fn name(&self) -> &'static str {
        "gst"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["gst"])
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let data = to_little_endian(input.data).map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::ANIMATION,
            flags: 0,
            data,
        })
    }
}

const HEAD: usize = 4;

#[derive(Clone, Copy)]
enum Field {
    /// So many numbers of so many bytes.
    Numbers(usize, usize),
    Text,
}

/// In the order the game reads them.
const FIELDS: [(u16, Field); 14] = [
    (0x0001, Field::Numbers(3, 2)),
    (0x0800, Field::Numbers(3, 1)),
    (0x0400, Field::Numbers(3, 1)),
    (0x0002, Field::Numbers(1, 1)),
    (0x0004, Field::Numbers(1, 1)),
    (0x0008, Field::Numbers(1, 1)),
    (0x0010, Field::Text),
    (0x2000, Field::Numbers(1, 4)),
    (0x0020, Field::Numbers(1, 2)),
    (0x0040, Field::Numbers(1, 1)),
    (0x0080, Field::Numbers(1, 1)),
    (0x0100, Field::Numbers(1, 1)),
    (0x0200, Field::Numbers(1, 1)),
    (0x1000, Field::Numbers(1, 1)),
];

/// Four zero bytes are added: the game looks at the number behind the last packet, and that has to be the end there too.
/// On the Wii it was the archive's padding.
fn to_little_endian(data: &[u8]) -> Result<Vec<u8>, String> {
    let mut out = data.to_vec();
    let mut at = 0;
    let mut packets = 0;
    // The number that the next packet must have. After one that doesn't, nothing is read any more.
    let mut wanted = None;
    while let Some(head) = data.get(at..at + HEAD) {
        let (number, size) = (head[0], usize::from(head[1]));
        if size == 0 || wanted.is_some_and(|w| w != number) {
            break;
        }
        let packet = data
            .get(at..at + size)
            .filter(|_| size >= HEAD)
            .ok_or_else(|| format!("packet {packets} has {size} bytes, which don't fit"))?;
        let swapped = swap(packet).map_err(|e| format!("packet {packets}: {e}"))?;
        out[at..at + size].copy_from_slice(&swapped);
        packets += 1;
        wanted = Some(number.wrapping_add(1));
        at += size;
    }
    if packets == 0 {
        return Err("no packets".into());
    }
    if let Some(more) = data[at..].iter().position(|b| *b != 0) {
        let at = at + more;
        return Err(format!("unknown data at {at:#x}, after packet {packets}"));
    }
    out.truncate(at);
    out.extend([0; HEAD]);
    Ok(out)
}

fn swap(packet: &[u8]) -> Result<Vec<u8>, String> {
    let mut out = packet.to_vec();
    let bits = u16::from_be_bytes([packet[2], packet[3]]);
    out[2..4].reverse();
    let known = FIELDS.iter().fold(0, |all, (bit, _)| all | bit);
    let mut at = HEAD;
    for (bit, field) in FIELDS {
        if bits & bit == 0 {
            continue;
        }
        let rest = &packet[at..];
        let size = match field {
            Field::Numbers(count, size) => count * size,
            Field::Text => 1 + rest.iter().position(|b| *b == 0).ok_or("an endless name")?,
        };
        if size > rest.len() {
            return Err(format!("field {bit:#x} is cut short"));
        }
        if let Field::Numbers(_, width) = field {
            for number in out[at..at + size].chunks_exact_mut(width) {
                number.reverse();
            }
        }
        at += size;
    }
    match packet.len() - at {
        0 => Ok(out),
        _ if bits & !known != 0 => Ok(out),
        n => Err(format!("{n} bytes behind its last field")),
    }
}

#[cfg(test)]
mod tests {
    use super::super::convert;
    use super::*;

    fn packet(number: u8, bits: u16, rest: &[u8]) -> Vec<u8> {
        let mut out = vec![number, 4 + rest.len() as u8];
        out.extend(bits.to_be_bytes());
        out.extend(rest);
        out
    }

    /// Every field once, over the number's jump from 255 to 0.
    fn sample() -> Vec<u8> {
        let all = [
            1, 2, 0xFF, 3, 5, 6, // position
            7, 8, 9, 10, 11, 12, // velocity, scale
            0x81, 0x82, 0x83, // rotation
            b'R', b'u', b'n', 0, // name
            0xDE, 0xAD, 0xBE, 0xEF, // hash
            0x12, 0x34, // frame
            20, 21, 0x80, 23, 24, // weights, speed
        ];
        let mut out = packet(254, 0x3FFF, &all);
        out.extend(packet(255, 0, &[]));
        out.extend(packet(0, 0x2021, &[0, 1, 0, 2, 0, 3, 1, 2, 3, 4, 0, 9]));
        out.extend(packet(1, 0x1040, &[50, 60]));
        out
    }

    /// `GhostPlayer::control` with `receiveGhostPacket`, which stops at the first packet without a next one.
    fn see(data: &[u8], little: bool) -> Vec<(u16, i64)> {
        let byte = |at: usize| data.get(at).copied().unwrap_or(0);
        let number = |at: usize, size: usize| {
            let bytes = (0..size).map(|i| byte(at + if little { size - 1 - i } else { i }));
            bytes.fold(0i64, |v, b| v << 8 | i64::from(b))
        };
        let mut seen = Vec::new();
        let mut at = 0;
        loop {
            let (index, size) = (byte(at), usize::from(byte(at + 1)));
            let bits = number(at + 2, 2) as u16;
            if index.wrapping_add(1) != byte(at + size) {
                return seen;
            }
            let mut p = at + 4;
            let mut take = |bit: u16, count: usize, size: usize| {
                for _ in 0..if bits & bit != 0 { count } else { 0 } {
                    seen.push((bit, number(p, size)));
                    p += size;
                }
            };
            take(0x0001, 3, 2);
            take(0x0800, 3, 1);
            take(0x0400, 3, 1);
            take(0x0002, 1, 1);
            take(0x0004, 1, 1);
            take(0x0008, 1, 1);
            // "Run" and its zero.
            take(0x0010, 4, 1);
            take(0x2000, 1, 4);
            take(0x0020, 1, 2);
            for i in 0..4 {
                take(0x0040 << i, 1, 1);
            }
            take(0x1000, 1, 1);
            assert_eq!(p, at + size);
            at += size;
        }
    }

    #[test]
    fn races_read_the_same() {
        let old = sample();
        let new = to_little_endian(&old).unwrap();
        assert_eq!(new.len(), old.len() + HEAD);
        let seen = see(&old, false);
        assert_eq!(seen, see(&new, true));
        // All of the first, nothing of the second, 5 of the third, and never the last one.
        assert_eq!(seen.len(), 23 + 5);
        assert!(seen.contains(&(0x2000, 0xDEAD_BEEF)) && seen.contains(&(0x0001, 0xFF03)));
        // Zeros behind the last packet are padding.
        let mut padded = old;
        padded.extend([0; 30]);
        assert_eq!(to_little_endian(&padded).as_ref(), Ok(&new));
    }

    #[test]
    fn bits_the_game_ignores() {
        let data = packet(1, 0xC001, &[1, 2, 3, 4, 5, 6, 7, 8]);
        let new = to_little_endian(&data).unwrap();
        assert_eq!(new[..12], [1, 12, 0x01, 0xC0, 2, 1, 4, 3, 6, 5, 7, 8]);
        assert!(to_little_endian(&packet(1, 0x8000, &[])).is_ok());
    }

    #[test]
    fn mistakes_are_named() {
        let error = |data: &[u8], wanted: &str| {
            let e = to_little_endian(data).unwrap_err();
            assert!(e.contains(wanted), "{e}");
        };
        error(&[], "no packets");
        error(&[0; 32], "no packets");
        error(&[1, 3, 0, 0], "packet 0 has 3 bytes");
        error(&[1, 9, 0, 0], "packet 0 has 9 bytes");
        error(&packet(1, 0x0001, &[1, 2]), "field 0x1 is cut short");
        error(&packet(1, 0x0010, b"Run"), "an endless name");
        error(&packet(1, 0x0002, &[1, 2]), "1 bytes behind its last field");
        // A gap in the numbers: the game would stand still there.
        let mut gap = packet(1, 0, &[]);
        gap.extend(packet(3, 0, &[]));
        error(&gap, "unknown data at 0x4, after packet 1");
        let good = sample();
        for at in 0..good.len() {
            for value in [0, 1, 4, 0x7F, 0xFF] {
                let mut bad = good.clone();
                bad[at] = value;
                let _ = to_little_endian(&bad);
            }
            let _ = to_little_endian(&good[..at]);
        }
    }

    #[test]
    fn known_by_name() {
        let mut out = Vec::new();
        let input = Input::new("objectdata/ghostdatamade.arc/made.gst", &[1, 4, 0, 0]);
        convert(&input, &mut |o| {
            out.push((o.kind, o.data));
            Ok(())
        })
        .unwrap();
        assert_eq!(out, [(Kind::ANIMATION, vec![1, 4, 0, 0, 0, 0, 0, 0])]);
    }
}
