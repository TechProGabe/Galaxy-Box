//! Messages (BMG).

use super::{block, short, Big};

const UTF_16: u8 = 2;
const TAG: u16 = 0x1A;

/// Texts in order. `{group.number:hex}` in a text is a tag with those parameter bytes: `{1.2:}` is a new page.
/// With `flow` there is also a conversation: the first text, a question, and what comes after.
pub fn messages<S: AsRef<str>>(texts: &[S], flow: bool) -> Vec<u8> {
    let mut info = Big::new();
    info.u16s(&[short(texts.len()), 12]).u32(0);
    let mut data = Big::new();
    data.u16(0);
    for text in texts {
        // Where it starts, camera, sound and the rest: nothing special.
        info.u32(data.len() as u32)
            .u16(0)
            .bytes(&[0, 0, 0, 0, 0xFF, 0]);
        let mut rest = text.as_ref();
        while let Some((before, (tag, after))) = rest
            .split_once('{')
            .and_then(|(b, r)| Some((b, r.split_once('}')?)))
        {
            before.encode_utf16().for_each(|c| {
                data.u16(c);
            });
            put_tag(&mut data, tag).unwrap_or_else(|| panic!("bad tag {tag}"));
            rest = after;
        }
        data.wide(rest);
    }
    let mut blocks = vec![block("INF1", &info), block("DAT1", &data)];
    if flow {
        let mut b = Big::new();
        b.u16s(&[3, 3]).u32(0);
        // A message, a question with two ways on, an event.
        b.bytes(&[1, 0]).u16s(&[0, 1, 0]);
        b.bytes(&[2, 0]).u16s(&[2, 0, 0]);
        b.bytes(&[3, 0]).u16(2).u32(0);
        b.u16s(&[2, 0xFFFF, 0xFFFF]).bytes(&[0, 0, 0]);
        blocks.push(block("FLW1", &b));
        blocks.push(block("FLI1", Big::new().u32s(&[0, 0])));
    }
    let body = blocks.concat();
    let mut b = Big::new();
    b.name("MESGbmg1", 8);
    b.u32s(&[32 + body.len() as u32, blocks.len() as u32]);
    b.bytes(&[UTF_16]).zeros(15).bytes(&body);
    b.0
}

fn put_tag(b: &mut Big, tag: &str) -> Option<()> {
    let (group, rest) = tag.split_once('.')?;
    let (number, params) = rest.split_once(':')?;
    let hex = |i: usize| u8::from_str_radix(params.get(i..i + 2)?, 16).ok();
    let params: Vec<u8> = (0..params.len())
        .step_by(2)
        .map(hex)
        .collect::<Option<_>>()?;
    b.u16(TAG)
        .bytes(&[params.len() as u8 + 6, group.parse().ok()?]);
    b.u16(number.parse().ok()?).bytes(&params);
    Some(())
}
