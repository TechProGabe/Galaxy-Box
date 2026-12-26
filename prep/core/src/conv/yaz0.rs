//! Yaz0 and Yay0, the two compressions `JKRDecomp` knows. The pack holds the file inside, so the console has nothing to
//! unpack. The one exception, sequences, is [`Converter::stays_packed`].

use super::{be, claim, convert, ConvertError, Converter, Emit, Input, Output};

/// The Wii has 88 MB, so nothing it loads whole is bigger than this. Sizes in the file are never trusted beyond it.
pub const MAX_SIZE: usize = 64 << 20;

const HEADER: usize = 16;
/// Eight copies of 273 bytes take 25 bytes, so 88 output bytes for each input byte is out of reach.
const MAX_RATIO: usize = 88;

pub struct Compressed;

impl Converter for Compressed {
    fn name(&self) -> &'static str {
        "yaz0"
    }

    fn matches(&self, input: &Input) -> bool {
        is_compressed(input.data)
    }

    fn by_signature(&self) -> bool {
        true
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let data = decompress(input.data).map_err(|e| input.bad(self.name(), e))?;
        let inside = input.nested(input.path, &data)?;
        // Unpacked first in any case, so a damaged file is noticed here and not while the game runs.
        if input.depth == 0
            || !stays_packed(input.data)
            || !claim(input.list, &inside)?.stays_packed()
        {
            return convert(&inside, emit);
        }
        convert(&inside, &mut |o| {
            if o.data != data {
                return Err(input.bad(
                    self.name(),
                    "conversion changes it, so it can't stay packed",
                ));
            }
            emit(Output {
                data: input.data.to_vec(),
                ..o
            })
        })
    }
}

/// The console has an unpacker for Yaz0 only.
pub fn stays_packed(data: &[u8]) -> bool {
    data.starts_with(b"Yaz0")
}

pub fn is_compressed(data: &[u8]) -> bool {
    data.starts_with(b"Yaz0") || data.starts_with(b"Yay0")
}

/// Bytes after the end of the compressed data are ignored, as in the game: files are padded.
pub fn decompress(data: &[u8]) -> Result<Vec<u8>, &'static str> {
    let yay0 = match data.get(..4) {
        Some(b"Yaz0") => false,
        Some(b"Yay0") => true,
        _ => return Err("not Yaz0 or Yay0 data"),
    };
    let size = be::u32(data, 4).ok_or(CUT)? as usize;
    if size > MAX_SIZE {
        return Err("says it holds over 64 MiB");
    }
    // Before the allocation, so a few bytes can't ask for 64 MiB.
    if size > data.len().saturating_sub(HEADER) * MAX_RATIO {
        return Err(CUT);
    }
    let mut out = Vec::with_capacity(size);
    if yay0 {
        yay0_body(data, size, &mut out)?;
    } else {
        yaz0_body(data, size, &mut out)?;
    }
    Ok(out)
}

const CUT: &str = "the compressed data is cut short";

/// One stream: a byte of flags, then its eight items.
fn yaz0_body(data: &[u8], size: usize, out: &mut Vec<u8>) -> Result<(), &'static str> {
    let mut input = Stream(data, HEADER);
    while out.len() < size {
        let flags = input.byte()?;
        for bit in (0..8).rev() {
            if out.len() == size {
                break;
            }
            if flags >> bit & 1 != 0 {
                out.push(input.byte()?);
                continue;
            }
            let link = u16::from_be_bytes([input.byte()?, input.byte()?]);
            let count = match link >> 12 {
                0 => input.byte()? as usize + 0x12,
                n => n as usize + 2,
            };
            copy(out, link, count, size)?;
        }
    }
    Ok(())
}

/// Three streams: 32-bit words of flags, links, and single bytes.
fn yay0_body(data: &[u8], size: usize, out: &mut Vec<u8>) -> Result<(), &'static str> {
    let mut flags = Stream(data, HEADER);
    let mut links = Stream(data, be::u32(data, 8).ok_or(CUT)? as usize);
    let mut bytes = Stream(data, be::u32(data, 12).ok_or(CUT)? as usize);
    while out.len() < size {
        let word = flags.byte()?;
        // A word at a time in the game, but nothing depends on how many flags are read at once.
        for bit in (0..8).rev() {
            if out.len() == size {
                break;
            }
            if word >> bit & 1 != 0 {
                out.push(bytes.byte()?);
                continue;
            }
            let link = u16::from_be_bytes([links.byte()?, links.byte()?]);
            let count = match link >> 12 {
                0 => bytes.byte()? as usize + 0x12,
                n => n as usize + 2,
            };
            copy(out, link, count, size)?;
        }
    }
    Ok(())
}

/// Repeats earlier output. The two ranges may overlap, so it goes byte by byte. The last copy may run past the end;
/// the game drops the rest.
fn copy(out: &mut Vec<u8>, link: u16, count: usize, size: usize) -> Result<(), &'static str> {
    let distance = (link & 0xFFF) as usize + 1;
    let from = out
        .len()
        .checked_sub(distance)
        .ok_or("a copy starts before the beginning")?;
    let count = count.min(size - out.len());
    for i in from..from + count {
        out.push(out[i]);
    }
    Ok(())
}

struct Stream<'a>(&'a [u8], usize);

impl Stream<'_> {
    fn byte(&mut self) -> Result<u8, &'static str> {
        let b = *self.0.get(self.1).ok_or(CUT)?;
        self.1 += 1;
        Ok(b)
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::super::{convert_with, CopyAsIs, Output};
    use super::*;
    use crate::pack::format::Kind;

    enum Item {
        Byte(u8),
        /// Distance less one, length.
        Copy(usize, usize),
    }

    /// Longest match, found the slow way over a short window.
    fn items(data: &[u8]) -> Vec<Item> {
        let mut out = Vec::new();
        let mut at = 0;
        while at < data.len() {
            let max = (data.len() - at).min(0x111);
            let best = (1..=at.min(0x1000))
                .filter(|d| *d < 300 || *d == 0x1000)
                .map(|d| {
                    let n = (0..max).take_while(|i| data[at + i] == data[at + i - d]);
                    (n.count(), d)
                })
                .max_by_key(|(n, d)| (*n, usize::MAX - d))
                .filter(|(n, _)| *n >= 3);
            match best {
                Some((n, d)) => {
                    out.push(Item::Copy(d - 1, n));
                    at += n;
                }
                None => {
                    out.push(Item::Byte(data[at]));
                    at += 1;
                }
            }
        }
        out
    }

    /// The link, and the count byte that follows long ones.
    fn link(distance: usize, count: usize) -> ([u8; 2], Option<u8>) {
        let (n, extra) = if count >= 0x12 {
            (0, Some((count - 0x12) as u8))
        } else {
            (count - 2, None)
        };
        (((n << 12 | distance) as u16).to_be_bytes(), extra)
    }

    fn header(magic: &[u8], size: usize) -> Vec<u8> {
        [magic, &(size as u32).to_be_bytes(), &[0; 8]].concat()
    }

    pub fn compress_yaz0(data: &[u8]) -> Vec<u8> {
        let mut out = header(b"Yaz0", data.len());
        for group in items(data).chunks(8) {
            let at = out.len();
            out.push(0);
            for (i, item) in group.iter().enumerate() {
                match item {
                    Item::Byte(b) => {
                        out[at] |= 0x80 >> i;
                        out.push(*b);
                    }
                    Item::Copy(d, n) => {
                        let (l, extra) = link(*d, *n);
                        out.extend(l);
                        out.extend(extra);
                    }
                }
            }
        }
        out
    }

    pub fn compress_yay0(data: &[u8]) -> Vec<u8> {
        let (mut flags, mut links, mut bytes) = (Vec::new(), Vec::new(), Vec::new());
        for group in items(data).chunks(32) {
            let mut word = 0u32;
            for (i, item) in group.iter().enumerate() {
                match item {
                    Item::Byte(b) => {
                        word |= 1 << (31 - i);
                        bytes.push(*b);
                    }
                    Item::Copy(d, n) => {
                        let (l, extra) = link(*d, *n);
                        links.extend(l);
                        bytes.extend(extra);
                    }
                }
            }
            flags.extend(word.to_be_bytes());
        }
        let mut out = header(b"Yay0", data.len());
        let at = (HEADER + flags.len()) as u32;
        out[8..12].copy_from_slice(&at.to_be_bytes());
        out[12..16].copy_from_slice(&(at + links.len() as u32).to_be_bytes());
        [out, flags, links, bytes].concat()
    }

    fn samples() -> Vec<Vec<u8>> {
        let mut x = 1u32;
        let mut random = |n: usize, mask: u32| -> Vec<u8> {
            (0..n)
                .map(|_| {
                    x = x.wrapping_mul(1664525).wrapping_add(1013904223);
                    (x >> 24 & mask) as u8
                })
                .collect()
        };
        let far = [random(0x1000, 255), random(40, 255)].concat();
        let far = [&far[..], &far[40..80]].concat();
        vec![
            vec![],
            vec![7],
            vec![0; 5000],
            b"abcabcabcabcabcabcabcabcabcabcabcabcx".to_vec(),
            random(3000, 255),
            random(3000, 1),
            random(3000, 3),
            far,
        ]
    }

    #[test]
    fn round_trips() {
        for data in samples() {
            for packed in [compress_yaz0(&data), compress_yay0(&data)] {
                assert_eq!(decompress(&packed).as_ref(), Ok(&data));
                // Files on the disc are padded.
                let padded = [&packed[..], &[0; 31]].concat();
                assert_eq!(decompress(&padded).as_ref(), Ok(&data));
            }
        }
    }

    #[test]
    fn known_bytes() {
        // Written out by hand: "ab", then seven bytes from two back, the last of them past the end.
        let yaz0 = b"Yaz0\0\0\0\x08\0\0\0\0\0\0\0\0\xC0ab\x50\x01";
        assert_eq!(decompress(yaz0).unwrap(), b"abababab");
        let yay0 = b"Yay0\0\0\0\x08\0\0\0\x14\0\0\0\x16\xC0\0\0\0\x50\x01ab";
        assert_eq!(decompress(yay0).unwrap(), b"abababab");
    }

    #[test]
    fn sizes_are_not_trusted() {
        assert_eq!(decompress(&header(b"Yaz0", MAX_SIZE)), Err(CUT));
        assert!(decompress(&header(b"Yaz0", MAX_SIZE + 1)).is_err());
        assert!(decompress(b"Yaz0").is_err());
        // The best possible ratio stays under the limit the check assumes.
        let mut best = header(b"Yaz0", 1 + 2184 * 100);
        best.extend([0x80, 1]);
        best.extend([0, 0, 0xFF].repeat(7));
        for _ in 0..100 {
            best.push(0);
            best.extend([0, 0, 0xFF].repeat(8));
        }
        assert_eq!(decompress(&best).unwrap().len(), 1 + 2184 * 100);
        // A copy from before the start.
        assert!(decompress(b"Yaz0\0\0\0\x04\0\0\0\0\0\0\0\0\x80a\x20\x01").is_err());
    }

    #[test]
    fn damage_never_panics() {
        let data = &samples()[6][..200];
        for packed in [compress_yaz0(data), compress_yay0(data)] {
            for at in 0..packed.len() {
                assert!(decompress(&packed[..at]).is_err(), "cut at {at}");
                for value in [0, 1, 0x7F, 0x80, 0xFF] {
                    let mut bad = packed.clone();
                    bad[at] = value;
                    if let Ok(out) = decompress(&bad) {
                        assert_eq!(out.len() as u32, be::u32(&bad, 4).unwrap());
                    }
                }
            }
        }
    }

    #[test]
    fn the_file_inside_is_converted_under_the_same_path() {
        let raw = CopyAsIs {
            name: "raw",
            extensions: &["bin"],
            kind: Kind::RAW,
            flags: 0,
        };
        let run = |path: &str, data: &[u8]| -> Result<Vec<Output>, ConvertError> {
            let mut out = Vec::new();
            let input = Input::new(path, data);
            convert_with(&[&raw, &Compressed], &input, &mut |o| {
                out.push(o);
                Ok(())
            })?;
            Ok(out)
        };
        let packed = compress_yaz0(b"hello hello hello");
        let out = run("a/x.bin", &packed).unwrap();
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].path, "a/x.bin");
        assert_eq!(out[0].data, b"hello hello hello");
        let e = run("a/x.what", &packed).unwrap_err();
        assert_eq!(
            e.to_string(),
            "a/x.what: unknown file type, no converter for it"
        );

        // Compression inside compression stops.
        let mut deep = b"x".to_vec();
        for _ in 0..8 {
            deep = compress_yaz0(&deep);
        }
        assert!(matches!(
            run("x.bin", &deep),
            Err(ConvertError::TooDeep { .. })
        ));
    }
}
