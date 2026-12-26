//! Text: BMG, which the game reads with `MessageData`, and the tags inside all UTF-16 text.
//!
//! A tag is the character 0x1A, a byte with the size of the whole tag, a byte with its group, a 16-bit number, and
//! parameters whose form depends on group and number. Size and group are read as bytes, so they stay in place. The
//! `MessageId.tbl` beside each file is a table and has its own converter.

use super::lyt::{put_u32, Swap};
use super::{ConvertError, Converter, Emit, Input, Output};
use crate::pack::format::Kind;

pub struct Messages;

impl Converter for Messages {
    fn name(&self) -> &'static str {
        "bmg"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["bmg"])
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let data = to_little_endian(input.data).map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::TEXT,
            flags: 0,
            data,
        })
    }
}

const HEADER: usize = 0x20;
/// `MessageData::getMessage` reads this many bytes of an entry.
const INFO: usize = 12;
const NODE: usize = 8;
const UTF_16: u8 = 2;

/// Same layout, with two things left out: `FLI1`, which the game looks up but never reads, and text that no message
/// uses. The game finds text only by the offsets in `INF1`.
pub fn to_little_endian(data: &[u8]) -> Result<Vec<u8>, String> {
    let mut s = Swap::new(data);
    if s.bytes(0, 8)? != b"MESGbmg1" {
        return s.fail("not a message file");
    }
    s.u32(8)?;
    let count = s.u32(12)?;
    let encoding = s.u8(16)?;
    if encoding != UTF_16 {
        return s.fail(format!("unknown encoding {encoding}"));
    }

    // Name, start, end.
    let mut sections: Vec<([u8; 4], usize, usize)> = Vec::new();
    let mut at = HEADER;
    for i in 0..count {
        s.enter(format!("section {i} of {count}"), at, data.len());
        let kind = s.u32(at)?.to_be_bytes();
        let size = s.u32(at + 4)? as usize;
        let name = kind.escape_ascii();
        let rest = data.len() - at;
        if size < 8 || size % 4 != 0 || (size > rest && i + 1 != count) {
            return s.fail(format!("{name} at {at:#x} has a bad size, {size}"));
        }
        // The size of the last section can count padding that the file doesn't have (seen by Nebula).
        let size = size.min(rest);
        if !matches!(&kind, b"INF1" | b"DAT1" | b"FLW1" | b"FLI1") {
            return s.fail(format!("unknown section {name} at {at:#x}"));
        }
        if sections.iter().any(|x| x.0 == kind) {
            return s.fail(format!("a second {name} at {at:#x}"));
        }
        sections.push((kind, at, at + size));
        at += size;
    }
    let find = |name: &[u8; 4]| sections.iter().find(|x| &x.0 == name);
    let (Some(&(_, info, info_end)), Some(&(_, text, text_end))) = (find(b"INF1"), find(b"DAT1"))
    else {
        return Err("no messages: INF1 or DAT1 is missing".into());
    };

    s.enter("INF1", info, info_end);
    let messages = s.u16(info + 8)?;
    let entry = s.u16(info + 10)? as usize;
    s.u32(info + 12)?;
    if entry != INFO {
        return s.fail(format!("entries of {entry} bytes"));
    }
    let mut starts = Vec::with_capacity(messages as usize);
    for i in 0..messages as usize {
        let at = info + 16 + i * INFO;
        starts.push(s.u32(at)? as usize);
        s.u16(at + 4)?;
        s.bytes(at + 6, 6)?;
    }
    s.enter("DAT1", text, text_end);
    let mut text_used = text + 8;
    for (i, start) in starts.iter().enumerate() {
        let end = message(&mut s, (text + 8).saturating_add(*start))
            .map_err(|e| format!("message {i}: {e}"))?;
        text_used = text_used.max(end);
    }
    s.clear_unread(text, text_used);
    if let Some(&(_, at, end)) = find(b"FLW1") {
        s.enter("FLW1", at, end);
        flow(&mut s, at, messages)?;
    }

    let old = s.finish();
    let mut new = old[..HEADER].to_vec();
    let mut kept = 0;
    for (kind, at, end) in sections {
        let start = new.len();
        match &kind {
            b"FLI1" => continue,
            b"DAT1" => new.extend(&old[at..text_used]),
            _ => new.extend(&old[at..end]),
        }
        new.resize(new.len().next_multiple_of(4), 0);
        let size = new.len() - start;
        put_u32(&mut new, start + 4, size as u32);
        kept += 1;
    }
    let size = new.len() as u32;
    put_u32(&mut new, 8, size);
    put_u32(&mut new, 12, kept);
    Ok(new)
}

/// The conversation graph: nodes of 8 bytes, then the nodes that branches lead to.
fn flow(s: &mut Swap, at: usize, messages: u16) -> Result<(), String> {
    const NONE: u16 = 0xFFFF;
    let nodes = s.u16(at + 8)?;
    let branches = s.u16(at + 10)?;
    s.u32(at + 12)?;
    let first = at + 16;
    s.need(first, nodes as usize, NODE)?;
    for i in 0..nodes {
        let at = first + i as usize * NODE;
        let kind = s.u8(at)?;
        s.u8(at + 1)?;
        let index = s.u16(at + 2)?;
        let good = match kind {
            // A message, then the next node.
            1 => {
                let next = s.u16(at + 4)?;
                s.u16(at + 6)?;
                index < messages && (next < nodes || next == NONE)
            }
            // A question: its argument, then the first of two branches.
            2 => {
                s.u16(at + 4)?;
                (s.u16(at + 6)? as usize) + 1 < branches as usize
            }
            // An event: a branch, and one 32-bit argument.
            3 => {
                s.u32(at + 4)?;
                index < branches
            }
            _ => return s.fail(format!("node {i} has unknown type {kind}")),
        };
        if !good {
            return s.fail(format!("node {i} leads outside the file"));
        }
    }
    let table = first + nodes as usize * NODE;
    for i in 0..branches as usize {
        let node = s.u16(table + i * 2)?;
        if node >= nodes && node != NONE {
            return s.fail(format!("branch {i} leads to node {node} of {nodes}"));
        }
    }
    // After it come bytes that the game only takes the address of.
    Ok(())
}

/// Text that ends with a zero character. Returns where it was found to end, or where it joins text seen before.
fn message(s: &mut Swap, mut at: usize) -> Result<usize, String> {
    loop {
        let char = s.u16(at)?;
        if char == 0 || !s.mark_text(at) {
            return Ok(at + 2);
        }
        at = if char == TAG { tag(s, at)? } else { at + 2 };
    }
}

/// Text of a known length in bytes, with its zero character.
pub(super) fn text_of_length(s: &mut Swap, mut at: usize, length: usize) -> Result<(), String> {
    s.need(at, length, 1)?;
    let end = at + length;
    if length % 2 != 0 {
        return s.fail(format!("text of {length} bytes"));
    }
    while at < end {
        at = if s.u16(at)? == TAG {
            tag(s, at)?
        } else {
            at + 2
        };
    }
    if at != end {
        return s.fail("a tag runs over the end of its text");
    }
    Ok(())
}

const TAG: u16 = 0x1A;

/// Swaps the tag at `at` and returns its end. The parameters follow `CustomTagProcessor`, `ReplaceTagProcessor` and
/// `TalkNodeCtrl::getSubMessage`.
fn tag(s: &mut Swap, at: usize) -> Result<usize, String> {
    let size = s.u8(at + 2)? as usize;
    let group = s.u8(at + 3)?;
    if size < 6 || size % 2 != 0 {
        return s.fail(format!("the tag at {at:#x} has {size} bytes"));
    }
    s.need(at, size, 1)?;
    let number = s.u16(at + 4)?;
    let (from, end) = (at + 6, at + size);
    let room = size - 6;
    // Bytes that the parameters take.
    let used = match (group, number) {
        // How long to wait.
        (1, 0) => 2,
        // Next page, centered from top to bottom, centered from side to side.
        (1, 1..=3) => 0,
        // The name of a sound; characters from the number font.
        (2 | 10, _) => room,
        // A picture; the font size; a race time.
        (3 | 9, _) | (4, 0..=2) => 0,
        // The form of the player's name.
        (5, 0) => 1,
        // A number or a text: room for the value, which the game writes into the loaded file, and which one it is.
        (6 | 7, _) => 8,
        // Another message.
        (8, 0) => 4,
        // The color.
        (255, 0) => 1,
        // Small characters above the next ones: how many of those, then the text, on an odd address.
        (255, 2) if room >= 2 => room - 1,
        _ => {
            return s.fail(format!(
                "unknown tag at {at:#x}: group {group}, number {number}, {room} bytes"
            ))
        }
    };
    if used > room {
        return s.fail(format!(
            "the tag at {at:#x}, group {group}, is too short: {room} bytes"
        ));
    }
    match (group, number) {
        (1, 0) => s.u16s(from, 1)?,
        (2 | 10, _) => s.u16s(from, room / 2)?,
        (6 | 7, _) => s.u32s(from, 2)?,
        (8, 0) => s.u32s(from, 1)?,
        (5, 0) | (255, 0) => drop(s.u8(from)?),
        (255, 2) => {
            s.u8(from)?;
            s.u16s(from + 1, (room - 2) / 2)?;
        }
        _ => {}
    }
    // Anything else would be a parameter that isn't known.
    s.unread_is_zero(from, end)?;
    Ok(end)
}

#[cfg(test)]
mod tests {
    use super::super::convert;
    use super::super::lyt::tests::{block, check, error, Big, Reader};
    use super::*;

    fn text(b: &mut Big, text: &str) {
        b.u16s(&text.encode_utf16().collect::<Vec<_>>());
    }

    fn put_tag(b: &mut Big, group: u8, number: u16, params: &[u8]) {
        b.u16(TAG).bytes(&[params.len() as u8 + 6, group]);
        b.u16(number).bytes(params);
    }

    /// Every kind of tag, with text around them.
    fn all_tags() -> Big {
        let mut b = Big::default();
        text(&mut b, "Hi ");
        put_tag(&mut b, 1, 0, &[0, 30]);
        for number in 1..=3 {
            put_tag(&mut b, 1, number, &[]);
        }
        put_tag(&mut b, 2, 0, &[0, b'S', 0, b'E', 0, 0]);
        put_tag(&mut b, 3, 0x1234, &[]);
        put_tag(&mut b, 4, 2, &[]);
        put_tag(&mut b, 5, 0, &[1, 0]);
        put_tag(&mut b, 6, 1, &[0, 0, 0, 0, 0, 0, 0, 1]);
        put_tag(&mut b, 7, 0, &[1, 2, 3, 4, 0, 0, 0, 2]);
        put_tag(&mut b, 8, 0, &[0, 0, 1, 2]);
        put_tag(&mut b, 9, 5, &[]);
        put_tag(&mut b, 10, 0, &[0, b'4', 0, b'2']);
        put_tag(&mut b, 255, 0, &[3, 0]);
        // Small characters start on an odd address.
        put_tag(&mut b, 255, 2, &[1, 0x30, 0x42, 0x30, 0x44, 0]);
        text(&mut b, "\u{4E00}!\u{1F31F}");
        b.u16(0);
        b
    }

    fn with_messages(starts: &[u32], text: &Big, others: &[Vec<u8>]) -> Vec<u8> {
        let mut info = Big::default();
        info.u16s(&[starts.len() as u16, 12]).u32(0);
        for (i, start) in starts.iter().enumerate() {
            info.u32(*start).u16(0x100 + i as u16);
            info.bytes(&[1, 2, 3, 4, 0xFF, i as u8]);
        }
        let mut blocks = vec![block("INF1", &info), block("DAT1", text)];
        blocks.extend_from_slice(others);
        let size = HEADER + blocks.concat().len();
        let mut b = Big::default();
        b.name("MESGbmg1", 8)
            .u32s(&[size as u32, blocks.len() as u32]);
        b.bytes(&[UTF_16]).zeros(15).bytes(&blocks.concat());
        b.0
    }

    fn sample() -> Vec<u8> {
        let mut texts = Big::default();
        texts.u16(0);
        let first = texts.len() as u32;
        texts.bytes(&all_tags().0);
        text(&mut texts, "unused");
        texts.u16(0);
        let second = texts.len() as u32;
        text(&mut texts, "Bye");
        texts.u16(0);
        let mut flow = Big::default();
        flow.u16s(&[3, 3]).u32(0);
        flow.bytes(&[1, 0]).u16s(&[2, 1, 0]);
        flow.bytes(&[2, 0]).u16s(&[4, 9, 0]);
        flow.bytes(&[3, 6]).u16(2).u32(0x0001_0203);
        flow.u16s(&[0, NONE, 2]).bytes(&[1, 0, 1]);
        let mut index = Big::default();
        index.u32s(&[1, 2]);
        let others = [block("FLW1", &flow), block("FLI1", &index)];
        // The third starts inside the second.
        with_messages(&[0, first, second, second + 2], &texts, &others)
    }

    const NONE: u16 = 0xFFFF;

    /// `MessageData`, `TalkNodeCtrl` and `CustomTagProcessor`.
    fn see(data: &[u8], little: bool) -> Vec<u32> {
        let mut r = Reader::new(data, little);
        let (mut info, mut text, mut flow) = (0, 0, 0);
        let mut at = HEADER;
        for _ in 0..r.u32(12) {
            for (name, place) in [
                ("INF1", &mut info),
                ("DAT1", &mut text),
                ("FLW1", &mut flow),
            ] {
                if r.is(at, name) {
                    *place = at;
                }
            }
            at += r.u32(at + 4);
        }
        r.see_u16s(info + 8, 2);
        for i in 0..r.u16(info + 8) {
            let entry = info + 16 + i * 12;
            r.see_u16s(entry + 4, 1);
            r.see_u8s(entry + 6, 6);
            r.see_text(text + 8 + r.u32(entry), None);
        }
        if flow != 0 {
            let (nodes, branches) = (r.u16(flow + 8), r.u16(flow + 10));
            for i in 0..nodes {
                let node = flow + 16 + i * 8;
                r.see_u8s(node, 2);
                r.see_u16s(node + 2, 1);
                if r.u8(node) == 3 {
                    r.see_u32s(node + 4, 1);
                } else {
                    r.see_u16s(node + 4, 2);
                }
            }
            r.see_u16s(flow + 16 + nodes * 8, branches);
        }
        r.seen
    }

    #[test]
    fn messages_read_the_same() {
        let old = sample();
        let new = check(&old, to_little_endian, see);
        assert_eq!(new[..8], *b"MESGbmg1");
        assert_eq!(new[12..16], [3, 0, 0, 0]);
        assert_eq!(new[32..36], *b"1FNI");
        // By hand: "Hi ", and the first tag, whose size and group are bytes.
        let text = new.windows(4).position(|w| w == b"1TAD").unwrap() + 8;
        let want = [0, 0, b'H', 0, b'i', 0, b' ', 0, 0x1A, 0, 8, 1, 0, 0, 30, 0];
        assert_eq!(new[text..text + 16], want);
    }

    #[test]
    fn text_nothing_uses_is_cleared() {
        let mut texts = Big::default();
        texts.u16s(&[0x41, 0, 0x42, 0, 0x43, 0, 0x44, 0]);
        let new = to_little_endian(&with_messages(&[0, 8], &texts, &[])).unwrap();
        assert_eq!(
            new[new.len() - 12..],
            [0x41, 0, 0, 0, 0, 0, 0, 0, 0x43, 0, 0, 0]
        );
    }

    #[test]
    fn the_last_section_can_be_cut() {
        let mut texts = Big::default();
        texts.u16s(&[0x41, 0]);
        let mut old = Big(with_messages(&[0], &texts, &[]));
        let size = old.len() - 12;
        old.set(size + 4, 32);
        let new = check(&old.0, to_little_endian, see);
        assert_eq!(new[new.len() - 8..], [12, 0, 0, 0, 0x41, 0, 0, 0]);
        // But not one in the middle.
        old.set(36, 0x100);
        error(to_little_endian(&old.0), "INF1 at 0x20 has a bad size");
    }

    #[test]
    fn mistakes_are_named() {
        let with = |f: &dyn Fn(&mut Big)| {
            let mut b = Big::default();
            f(&mut b);
            to_little_endian(&with_messages(&[0], &b, &[])).map(drop)
        };
        let tag = |group, number, params: &'static [u8]| {
            with(&move |b: &mut Big| put_tag(b, group, number, params))
        };
        error(tag(12, 1, &[]), "message 0: DAT1: unknown tag at");
        error(tag(12, 1, &[]), "group 12, number 1");
        error(tag(255, 1, &[]), "group 255, number 1");
        error(tag(6, 0, &[0, 0]), "too short");
        error(tag(1, 1, &[0, 5]), "unknown data at");
        error(
            with(&|b| {
                b.u16s(&[TAG, 0x0401, 0]);
            }),
            "has 4 bytes",
        );
        error(
            with(&|b| {
                b.u16s(&[0x41, 0x42]);
            }),
            "outside",
        );
        let old = with_messages(&[0], &Big(vec![0; 4]), &[block("ABC1", &Big::default())]);
        error(to_little_endian(&old), "unknown section ABC1");
        let mut flow = Big::default();
        flow.u16s(&[1, 0]).u32(0).bytes(&[1, 0]).u16s(&[1, NONE, 0]);
        let old = with_messages(&[0], &Big(vec![0; 4]), &[block("FLW1", &flow)]);
        error(to_little_endian(&old), "FLW1: node 0 leads outside");
    }

    #[test]
    fn known_by_name() {
        let mut kinds = Vec::new();
        let emit = &mut |o: Output| {
            kinds.push(o.kind);
            Ok(())
        };
        convert(&Input::new("m/M.arc/message.bmg", &sample()), emit).unwrap();
        assert_eq!(kinds, [Kind::TEXT]);
    }
}
