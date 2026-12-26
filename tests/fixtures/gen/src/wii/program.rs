//! A program file (DOL) with nothing but the data that the converter takes out of it.

use super::Big;
use gxprep_core::conv::dol::ITEMS;

/// `files` in the order of [`ITEMS`].
pub fn dol(files: &[Vec<u8>; 3]) -> Vec<u8> {
    let start = ITEMS.iter().map(|i| i.address).min().unwrap_or(0);
    let end = ITEMS.iter().map(|i| i.address + i.size).max().unwrap_or(0);
    let mut data = vec![0; (end - start) as usize];
    for (item, file) in ITEMS.iter().zip(files) {
        let (size, max) = (file.len(), item.size as usize);
        assert!(size <= max, "{}: {size} bytes of {max}", item.file);
        let at = (item.address - start) as usize;
        data[at..at + size].copy_from_slice(file);
    }
    let mut b = Big::new();
    b.zeros(0x100);
    // One instruction (a jump to itself) and one section of data.
    for (section, offset, address, size) in [
        (0, 0x100, 0x8000_4000, 0x20),
        (7, 0x120, start, data.len() as u32),
    ] {
        b.set(section * 4, offset).set(0x48 + section * 4, address);
        b.set(0x90 + section * 4, size);
    }
    b.set(0xE0, 0x8000_4000);
    b.u32(0x4800_0000).zeros(0x1C).bytes(&data);
    b.0
}
