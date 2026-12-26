//! J3D animations: same layout, numbers swapped. The structs are in Petari's `J3DAnimation.hpp`, what is read of them
//! in `J3DAnmLoader.cpp` and `J3DAnimation.cpp`.

use super::swap::{assemble, blocks, Swapper};

/// File types and the block each one has. The loader would take any block in any file and write it into the wrong class.
const TYPES: [(&[u8; 4], &[u8; 4]); 12] = [
    (b"bck1", b"ANK1"),
    (b"bca1", b"ANF1"),
    (b"btk1", b"TTK1"),
    (b"brk1", b"TRK1"),
    (b"bpk1", b"PAK1"),
    (b"bpa1", b"PAF1"),
    (b"btp1", b"TPT1"),
    (b"bva1", b"VAF1"),
    (b"blk1", b"CLK1"),
    (b"bla1", b"CLF1"),
    (b"bxk1", b"VCK1"),
    (b"bxa1", b"VCF1"),
];

pub fn is_animation(file: &[u8]) -> bool {
    file.starts_with(b"J3D1") && file.get(4..8).is_some_and(|t| block_of(t).is_some())
}

fn block_of(kind: &[u8]) -> Option<&'static [u8; 4]> {
    let found = TYPES.iter().find(|(k, _)| *k == kind);
    found.map(|(_, block)| *block)
}

/// Sound data that some `.bck` files have after their last block is left out: the game takes it from `.bas` files.
pub fn convert(file: &[u8]) -> Result<Vec<u8>, String> {
    let kind = file.get(4..8).ok_or("no header")?;
    let expected = block_of(kind).ok_or("unknown animation type")?;
    let mut out = Vec::new();
    // Blocks the loader doesn't know are skipped by it, so they can go.
    for b in blocks(file)?.into_iter().filter(|b| b.tag == *expected) {
        let name = String::from_utf8_lossy(expected);
        if !out.is_empty() {
            return Err(format!("{name} is there twice"));
        }
        let mut s = Swapper::new(b.data);
        block(&mut s, expected).map_err(|e| format!("{name}: {e}"))?;
        out.push((b.tag, s.finish()));
    }
    if out.is_empty() {
        return Err("its data block is missing".into());
    }
    Ok(assemble(b"J3D1", kind, out))
}

/// How the tracks of a table find their values.
#[derive(Clone, Copy)]
enum Track {
    /// `J3DAnmKeyTableBase`: count, first, type. 3 or 4 values a key.
    Keys,
    /// Count, first. One value a frame.
    Frames,
}

/// Values that several tracks take theirs from: one array of one type.
struct Pool {
    /// Where the block keeps the array's offset.
    field: usize,
    size: usize,
    used: usize,
}

impl Pool {
    fn new(field: usize, size: usize) -> Self {
        Pool {
            field,
            size,
            used: 0,
        }
    }

    fn track(&mut self, s: &Swapper, at: usize, track: Track) -> Result<(), String> {
        let count = usize::from(s.u16(at)?);
        let first = usize::from(s.u16(at + 2)?);
        let values = match track {
            Track::Frames => count.max(1),
            // One key is only its value.
            Track::Keys if count < 2 => count,
            Track::Keys if s.u16(at + 4)? == 0 => count * 3,
            Track::Keys => count * 4,
        };
        if values > 0 {
            self.used = self.used.max(first + values);
        }
        Ok(())
    }

    /// Everything up to the last value some track reads, once.
    fn swap(&self, s: &mut Swapper) -> Result<(), String> {
        if self.used == 0 {
            return Ok(());
        }
        let at = present(s, self.field)?;
        s.numbers(at, self.size, self.used)
    }
}

/// An offset that has to be there.
fn present(s: &Swapper, field: usize) -> Result<usize, String> {
    match s.place(field)? {
        0 => Err(format!("the table at {field:#x} is missing")),
        at => Ok(at),
    }
}

/// `count` numbers at the offset stored in `field`.
fn array(s: &mut Swapper, field: usize, size: usize, count: usize) -> Result<(), String> {
    if count == 0 {
        return Ok(());
    }
    let at = present(s, field)?;
    s.numbers(at, size, count)
}

fn names(s: &mut Swapper, field: usize) -> Result<(), String> {
    let at = s.place(field)?;
    s.names(at).map(|_| ())
}

fn block(s: &mut Swapper, tag: &[u8; 4]) -> Result<(), String> {
    s.numbers(0, 4, 2)?;
    s.numbers(0x08, 1, 2)?;
    match tag {
        b"ANK1" => {
            s.numbers(0x0A, 2, 5)?;
            s.numbers(0x14, 4, 4)?;
            // Three axes a joint, each with scale, rotation and translation.
            let tracks = usize::from(s.u16(0x0C)?) * 3;
            transform(s, 0x14, tracks, Track::Keys, [0x18, 0x1C, 0x20], false)
        }
        b"ANF1" => {
            s.numbers(0x0A, 2, 5)?;
            s.numbers(0x14, 4, 4)?;
            let tracks = usize::from(s.u16(0x0C)?) * 3;
            transform(s, 0x14, tracks, Track::Frames, [0x18, 0x1C, 0x20], false)
        }
        b"TTK1" => {
            s.numbers(0x0A, 2, 5)?;
            s.numbers(0x14, 4, 8)?;
            s.numbers(0x34, 2, 4)?;
            s.numbers(0x3C, 4, 9)?;
            // Three tracks a matrix. The second set is for post matrices.
            for (count, table, ids, name, matrices, centers, pools) in [
                (0x0C, 0x14, 0x18, 0x1C, 0x20, 0x24, [0x28, 0x2C, 0x30]),
                (0x34, 0x3C, 0x40, 0x44, 0x48, 0x4C, [0x50, 0x54, 0x58]),
            ] {
                let tracks = usize::from(s.u16(count)?);
                if tracks % 3 != 0 {
                    return Err(format!("{tracks} tracks"));
                }
                transform(s, table, tracks, Track::Keys, pools, true)?;
                array(s, ids, 2, tracks / 3)?;
                array(s, matrices, 1, tracks / 3)?;
                array(s, centers, 4, tracks)?;
                names(s, name)?;
            }
            Ok(())
        }
        b"PAK1" | b"PAF1" => {
            s.numbers(0x0A, 1, 2)?;
            s.numbers(0x0C, 2, 6)?;
            s.numbers(0x18, 4, 7)?;
            let count = usize::from(s.u16(0x0E)?);
            colors(s, 0x18, count, tag == b"PAK1", 0x24, false)?;
            array(s, 0x1C, 2, count)?;
            names(s, 0x20)
        }
        b"TRK1" => {
            s.numbers(0x0A, 2, 11)?;
            s.numbers(0x20, 4, 14)?;
            for (count, table, ids, name, pools) in [
                (0x0C, 0x20, 0x28, 0x30, 0x38),
                (0x0E, 0x24, 0x2C, 0x34, 0x48),
            ] {
                let count = usize::from(s.u16(count)?);
                colors(s, table, count, true, pools, true)?;
                array(s, ids, 2, count)?;
                names(s, name)?;
            }
            Ok(())
        }
        b"TPT1" => {
            s.numbers(0x0A, 2, 3)?;
            s.numbers(0x10, 4, 4)?;
            let count = usize::from(s.u16(0x0C)?);
            let layout = [(2, 2), (1, 2), (2, 1)];
            single(s, count, &layout, Track::Frames, Pool::new(0x14, 2))?;
            array(s, 0x18, 2, count)?;
            names(s, 0x1C)
        }
        b"VAF1" => {
            s.numbers(0x0A, 2, 3)?;
            s.numbers(0x10, 4, 2)?;
            let count = usize::from(s.u16(0x0C)?);
            single(s, count, &[(2, 2)], Track::Frames, Pool::new(0x14, 1))
        }
        b"CLK1" | b"CLF1" => {
            s.numbers(0x0A, 2, 1)?;
            s.numbers(0x10, 4, 2)?;
            // Petari has one 32-bit field here and the game doesn't read it. Every other block has two 16-bit counts.
            let count = match s.u16(0x0C)? {
                0 => {
                    s.numbers(0x0C, 4, 1)?;
                    s.u16(0x0E)?
                }
                n => {
                    s.numbers(0x0C, 2, 2)?;
                    n
                }
            };
            let pool = Pool::new(0x14, 4);
            if tag == b"CLK1" {
                single(s, count.into(), &[(2, 3)], Track::Keys, pool)
            } else {
                single(s, count.into(), &[(2, 2)], Track::Frames, pool)
            }
        }
        b"VCK1" | b"VCF1" => {
            s.numbers(0x0A, 2, 3)?;
            s.numbers(0x18, 4, 10)?;
            let counts = [s.u16(0x0C)?, s.u16(0x0E)?].map(usize::from);
            // Both sets share the four pools.
            let keys = tag == b"VCK1";
            let mut pools = [0, 4, 8, 12].map(|p| Pool::new(0x30 + p, if keys { 2 } else { 1 }));
            for (i, count) in counts.into_iter().enumerate() {
                if count == 0 {
                    continue;
                }
                color_tracks(s, 0x18 + i * 4, count, keys, false, &mut pools)?;
                // Which vertices each track colors: a count, and the first in a list of numbers.
                let at = present(s, 0x20 + i * 4)?;
                s.records(at, &[(2, 1), (0, 2), (4, 1)], count)?;
                let mut used = 0;
                for n in 0..count {
                    let first = s.place(at + n * 8 + 4)?;
                    used = used.max(first.saturating_add(s.u16(at + n * 8)?.into()));
                }
                array(s, 0x28 + i * 4, 2, used)?;
            }
            pools.iter().try_for_each(|p| p.swap(s))
        }
        _ => Err("unknown block".into()),
    }
}

/// Scale, rotation and translation: f32, s16, f32. `flat` is for texture matrices, where the third track of three
/// only has the rotation and the first two don't have any.
fn transform(
    s: &mut Swapper,
    field: usize,
    tracks: usize,
    track: Track,
    pools: [usize; 3],
    flat: bool,
) -> Result<(), String> {
    if tracks == 0 {
        return Ok(());
    }
    let table = present(s, field)?;
    let numbers = match track {
        Track::Keys => 3,
        Track::Frames => 2,
    };
    s.numbers(table, 2, tracks * 3 * numbers)?;
    let mut pools = [(0, 4), (1, 2), (2, 4)].map(|(i, size)| Pool::new(pools[i], size));
    for t in 0..tracks {
        for (i, pool) in pools.iter_mut().enumerate() {
            if !flat || (i == 1) == (t % 3 == 2) {
                pool.track(s, table + (t * 3 + i) * numbers * 2, track)?;
            }
        }
    }
    pools.iter().try_for_each(|p| p.swap(s))
}

/// Red, green, blue and alpha, each with its own pool. The four pool offsets start at `pools`.
fn colors(
    s: &mut Swapper,
    field: usize,
    count: usize,
    keys: bool,
    pools: usize,
    with_id: bool,
) -> Result<(), String> {
    if count == 0 {
        return Ok(());
    }
    let mut pools = [0, 4, 8, 12].map(|p| Pool::new(pools + p, if keys { 2 } else { 1 }));
    color_tracks(s, field, count, keys, with_id, &mut pools)?;
    pools.iter().try_for_each(|p| p.swap(s))
}

fn color_tracks(
    s: &mut Swapper,
    field: usize,
    count: usize,
    keys: bool,
    with_id: bool,
    pools: &mut [Pool; 4],
) -> Result<(), String> {
    let table = present(s, field)?;
    let (track, size) = if keys {
        (Track::Keys, 6)
    } else {
        (Track::Frames, 4)
    };
    // `J3DAnmCRegKeyTable` ends with the register's number and three bytes of padding.
    let id = if with_id { 4 } else { 0 };
    s.records(table, &[(2, size as u16 * 2), (1, id as u16)], count)?;
    for n in 0..count {
        for (i, pool) in pools.iter_mut().enumerate() {
            pool.track(s, table + n * (size * 4 + id) + i * size, track)?;
        }
    }
    Ok(())
}

/// A table at the offset in 0x10 whose records start with one track.
fn single(
    s: &mut Swapper,
    count: usize,
    layout: &super::swap::Layout,
    track: Track,
    mut pool: Pool,
) -> Result<(), String> {
    if count == 0 {
        return Ok(());
    }
    let table = present(s, 0x10)?;
    s.records(table, layout, count)?;
    for n in 0..count {
        pool.track(s, table + n * super::swap::layout_size(layout), track)?;
    }
    pool.swap(s)
}

/// `.bas`: `JAUSoundAnimation`. No signature. The second word is a pointer that has to be 0 in the file.
pub fn convert_sounds(file: &[u8]) -> Result<Vec<u8>, String> {
    let mut s = Swapper::new(file);
    let count = usize::from(s.u16(0)?);
    if s.u32(4)? != 0 {
        return Err("the control pointer is set".into());
    }
    s.numbers(0, 2, 2)?;
    s.numbers(4, 4, 1)?;
    s.records(8, &[(4, 5), (1, 8), (4, 1)], count)?;
    let mut out = s.finish();
    out.truncate(8 + count * 32);
    Ok(out)
}
