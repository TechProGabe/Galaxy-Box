//! What an animation of textures (`.btp`) can put where. A texture on a map that an indirect stage reads moves another picture, and the
//! console may write to its texels (`Rule::Offsets`). A model says so only of the textures that it starts with, so its archive's
//! animations have to be asked too. Files as they are on the disc.

/// One track: `J3DAnmTexPattern` finds the material by its name, and gives its map one of these textures of the model.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Pattern {
    pub material: Vec<u8>,
    pub map: u8,
    pub textures: Vec<u16>,
}

/// None if the file is damaged, which its converter says.
pub fn patterns(file: &[u8]) -> Option<Vec<Pattern>> {
    if file.get(..8)? != b"J3D1btp1" {
        return None;
    }
    let mut found = Vec::new();
    let mut at = 0x20;
    for _ in 0..be32(file, 0x0C)? {
        let size = be32(file, at + 4)?;
        let block = file.get(at..at.checked_add(size)?)?;
        if block.starts_with(b"TPT1") {
            for i in 0..be16(block, 0x0C)? {
                let track = be32(block, 0x10)?.checked_add(i * 8)?;
                let (count, first) = (be16(block, track)?, be16(block, track + 2)?);
                let from = be32(block, 0x14)?.checked_add(first * 2)?;
                let mut textures: Vec<u16> = (0..count)
                    .map(|n| be16(block, from + n * 2).map(|v| v as u16))
                    .collect::<Option<_>>()?;
                textures.sort_unstable();
                textures.dedup();
                found.push(Pattern {
                    material: name(block, be32(block, 0x1C)?, i)?.to_vec(),
                    map: *block.get(track + 4)?,
                    textures,
                });
            }
        }
        at += size.max(8);
    }
    Some(found)
}

/// The materials of a model by name, each with the maps that its indirect stages read.
pub fn materials(file: &[u8]) -> Option<Vec<(Vec<u8>, Vec<u8>)>> {
    if !matches!(
        file.get(..8)?,
        b"J3D2bmd3" | b"J3D2bdl3" | b"J3D2bdl4" | b"J3D2bmt3"
    ) {
        return Some(Vec::new());
    }
    let mut found = Vec::new();
    let mut at = 0x20;
    for _ in 0..be32(file, 0x0C)? {
        let size = be32(file, at + 4)?;
        let block = file.get(at..at.checked_add(size)?)?;
        let (names, indirect) = (be32(block, 0x14), be32(block, 0x18));
        if let (b"MAT3", Some(names), Some(indirect)) = (block.get(..4)?, names, indirect) {
            // As in the loader: an offset right at the name table means there is no indirect data.
            let some = indirect != 0 && (indirect as u32).wrapping_sub(names as u32) > 4;
            for m in 0..be16(block, 8)? {
                let mut maps = Vec::new();
                if some {
                    let data = block.get(indirect + m * 0x138..)?.get(..0x138)?;
                    let stages = if data[0] == 1 { data[1].min(3) } else { 0 };
                    maps.extend((0..usize::from(stages)).map(|stage| data[5 + stage * 4]));
                }
                found.push((name(block, names, m)?.to_vec(), maps));
            }
        }
        at += size.max(8);
    }
    Some(found)
}

fn be16(data: &[u8], at: usize) -> Option<usize> {
    let bytes = data.get(at..at.checked_add(2)?)?.try_into().ok()?;
    Some(u16::from_be_bytes(bytes).into())
}

fn be32(data: &[u8], at: usize) -> Option<usize> {
    let bytes = data.get(at..at.checked_add(4)?)?.try_into().ok()?;
    Some(u32::from_be_bytes(bytes) as usize)
}

/// One of a `ResNTAB`'s.
fn name(block: &[u8], table: usize, i: usize) -> Option<&[u8]> {
    if i >= be16(block, table)? {
        return None;
    }
    let from = table.checked_add(be16(block, table.checked_add(4 + i * 4 + 2)?)?)?;
    let text = block.get(from..)?;
    text.get(..text.iter().position(|b| *b == 0)?)
}
