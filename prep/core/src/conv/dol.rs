//! Data that the game keeps in its program and not in files: `main.dol`.
//!
//! Three blocks, at the addresses Petari's `config/RMGE01/symbols.txt` gives. They hold for one build only, so the
//! file's hash is checked first. The built-in font is inside the third: `ErrorMessageArchive.arc` has
//! `/LayoutData/EmbeddedFont.arc`, which `GameSystemFontHolder` opens before any file is loaded.
//!
//! The results have fixed paths under [`FOLDER`], whatever the path of `main.dol` was. Card D06 loads them where the
//! game's code has arrays (`StoryProgressTable_bcsv_start` and so on). `main.dol` itself never reaches the pack, so,
//! unlike with other converters, there is no output with its path.

use super::{be, convert, ConvertError, Converter, Emit, Input, Output};
use crate::pack::format::Kind;
use crate::pack::sha1::{sha1, Digest};

/// Of the pack path. The disc has no such folder.
pub const FOLDER: &str = "programdata";

/// From `config/RMGE01/config.yml`.
pub const SHA1: Digest = [
    0x9A, 0x71, 0x00, 0x8A, 0xE1, 0xEE, 0x90, 0x10, 0xE2, 0x67, 0xFA, 0x67, 0xD1, 0xF0, 0xB0, 0xD4,
    0xF0, 0xE8, 0x95, 0xDD,
];

/// One block of data in the program.
pub struct Item {
    /// Its file in [`FOLDER`].
    pub file: &'static str,
    pub address: u32,
    pub size: u32,
}

pub const ITEMS: [Item; 3] = [
    Item {
        file: "storyprogresstable.bcsv",
        address: 0x8053_C620,
        size: 0x1E0,
    },
    Item {
        file: "powerstarnumtable.bcsv",
        address: 0x8053_C800,
        size: 0xD20,
    },
    Item {
        file: "errormessagearchive.arc",
        address: 0x8053_DFE0,
        size: 0x9AC0,
    },
];

/// 7 of code, 11 of data.
const SECTIONS: usize = 18;

/// The bytes at `address` once the program is loaded.
pub fn at(dol: &[u8], address: u32, size: u32) -> Result<&[u8], String> {
    for i in 0..SECTIONS {
        let field = |table: usize| be::u32(dol, table + i * 4).ok_or("cut short in its header");
        let (offset, start, length) = (field(0)?, field(0x48)?, field(0x90)?);
        let Some(skip) = address.checked_sub(start) else {
            continue;
        };
        if u64::from(skip) + u64::from(size) > u64::from(length) {
            continue;
        }
        let from = u64::from(offset) + u64::from(skip);
        let from = usize::try_from(from).map_err(|_| "a section is outside the file")?;
        return from
            .checked_add(size as usize)
            .and_then(|end| dol.get(from..end))
            .ok_or("a section is outside the file".into());
    }
    Err(format!("nothing is loaded at {address:#x}"))
}

/// Takes `items` out and sends each through the converter for its type. Public for made-up programs, which can't have
/// the right hash.
pub fn extract(input: &Input, items: &[Item], emit: &mut Emit) -> Result<(), ConvertError> {
    for item in items {
        let data = at(input.data, item.address, item.size)
            .map_err(|e| input.bad(Program.name(), format!("{}: {e}", item.file)))?;
        let path = format!("{FOLDER}/{}", item.file);
        convert(&input.nested(&path, data)?, &mut |o| {
            // Archives keep their type, which tells loaders how to read them.
            let kind = match o.kind {
                Kind::TABLE if o.path == path => Kind::PROGRAM_DATA,
                k => k,
            };
            emit(Output { kind, ..o })
        })?;
    }
    Ok(())
}

pub struct Program;

impl Converter for Program {
    fn name(&self) -> &'static str {
        "program"
    }

    fn matches(&self, input: &Input) -> bool {
        let name = input.path.rsplit('/').next().unwrap_or_default();
        name.eq_ignore_ascii_case("main.dol")
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        if sha1(input.data) != SHA1 {
            return Err(input.bad(
                self.name(),
                "not the program of the USA disc this port is made for (RMGE01), or it is damaged",
            ));
        }
        extract(input, &ITEMS, emit)
    }
}

#[cfg(test)]
mod tests {
    use super::super::{bcsv, convert_with, rarc, yaz0, CopyAsIs};
    use super::*;

    const START: u32 = 0x8000_4000;

    /// A program with one code and one data section, the second holding `data` 0x40 bytes in.
    fn dol(data: &[u8]) -> Vec<u8> {
        let mut out = vec![0; 0x100];
        let mut put = |at: usize, v: u32| out[at..at + 4].copy_from_slice(&v.to_be_bytes());
        put(0x00, 0x100);
        put(0x48, START);
        put(0x90, 0x20);
        put(0x1C, 0x120);
        put(0x48 + 0x1C, START + 0x1000);
        put(0x90 + 0x1C, 0x40 + data.len() as u32);
        out.extend([0x60; 0x20]);
        out.extend([0x11; 0x40]);
        out.extend(data);
        out
    }

    const FONT: CopyAsIs = CopyAsIs {
        name: "font",
        extensions: &["brfnt"],
        kind: Kind::FONT,
        flags: 0,
    };

    /// `extract` as a converter, with this module's rules but made-up addresses and no hash.
    struct Made(Vec<Item>);
    impl Converter for Made {
        fn name(&self) -> &'static str {
            "made"
        }
        fn matches(&self, input: &Input) -> bool {
            Program.matches(input)
        }
        fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
            extract(input, &self.0, emit)
        }
    }

    fn run(items: Vec<Item>, data: &[u8]) -> Result<Vec<Output>, ConvertError> {
        let mut out = Vec::new();
        let made = Made(items);
        let list: &[&dyn Converter] = &[
            &made,
            &bcsv::Table,
            &rarc::Archive,
            &yaz0::Compressed,
            &FONT,
        ];
        convert_with(list, &Input::new("sys/main.dol", data), &mut |o| {
            out.push(o);
            Ok(())
        })?;
        Ok(out)
    }

    fn table(address: u32, size: usize) -> Item {
        Item {
            file: "powerstarnumtable.bcsv",
            address,
            size: size as u32,
        }
    }

    #[test]
    fn a_table_is_taken_out_and_converted() {
        let sample = bcsv::tests::sample();
        let mut padded = sample.clone();
        padded.resize(sample.len().next_multiple_of(32), 0);
        let dol = dol(&padded);
        let out = run(vec![table(START + 0x1040, padded.len())], &dol).unwrap();
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].path, "programdata/powerstarnumtable.bcsv");
        assert_eq!(out[0].kind, Kind::PROGRAM_DATA);
        assert_eq!(out[0].data, bcsv::to_little_endian(&sample).unwrap());
    }

    #[test]
    fn addresses_outside_the_sections_are_errors() {
        let dol = dol(&[7; 64]);
        assert_eq!(at(&dol, START + 0x1040, 64).unwrap(), [7; 64]);
        assert_eq!(at(&dol, START, 0x20).unwrap(), [0x60; 0x20]);
        for (address, size) in [
            (START - 1, 1),
            (START + 0x20, 1),
            (START + 0x1000, 0x81),
            (START + 0x1080, 1),
            (0xFFFF_FFFF, 0xFFFF_FFFF),
            (0, 0xFFFF_FFFF),
        ] {
            assert!(at(&dol, address, size).is_err(), "{address:#x}");
        }
        for cut in 0..dol.len() {
            assert!(at(&dol[..cut], START + 0x1040, 64).is_err());
        }
        for at_byte in 0..0x100 {
            for value in [0, 1, 0x7F, 0x80, 0xFF] {
                let mut bad = dol.clone();
                bad[at_byte] = value;
                let _ = at(&bad, START + 0x1040, 64);
            }
        }
    }

    #[test]
    fn only_the_right_program_is_accepted() {
        let e = convert(&Input::new("sys/main.dol", &dol(&[0; 64])), &mut |_| Ok(()));
        let e = e.unwrap_err().to_string();
        assert!(e.contains("RMGE01"), "{e}");
        assert!(!Program.matches(&Input::new("sys/main.dol/x", b"")));
    }

    #[test]
    fn the_items_are_where_the_config_says() {
        let hex: String = SHA1.iter().map(|b| format!("{b:02x}")).collect();
        assert_eq!(hex, "9a71008ae1ee9010e267fa67d1f0b0d4f0e895dd");
        let ends = ITEMS.iter().map(|i| i.address + i.size);
        assert_eq!(
            ends.collect::<Vec<_>>(),
            [0x8053_C800, 0x8053_D520, 0x8054_7AA0]
        );
    }
}
