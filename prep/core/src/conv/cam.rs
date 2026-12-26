//! Cameras: `.canm`, a recorded camera path that `CameraAnim` reads in place, and `.bcam`, which is a table.

use super::lyt::Swap;
use super::{bcsv, ConvertError, Converter, Emit, Input, Output};
use crate::pack::format::Kind;

pub struct Path;

impl Converter for Path {
    fn name(&self) -> &'static str {
        "canm"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["canm"])
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let data = path_to_little_endian(input.data).map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::CAMERA,
            flags: 0,
            data,
        })
    }
}

/// Camera parameters of a stage, read with `JMapInfo`.
pub struct Parameters;

impl Converter for Parameters {
    fn name(&self) -> &'static str {
        "bcam"
    }

    fn matches(&self, input: &Input) -> bool {
        input.has_extension(&["bcam"])
    }

    fn convert(&self, input: &Input, emit: &mut Emit) -> Result<(), ConvertError> {
        let data = bcsv::to_little_endian(input.data).map_err(|e| input.bad(self.name(), e))?;
        emit(Output {
            path: input.path.into(),
            kind: Kind::CAMERA,
            flags: 0,
            data,
        })
    }
}

const HEADER: usize = 0x20;
/// Bytes behind the values. A tool's mark and padding fit; more would be something that isn't understood.
const MOST_BEHIND: usize = 64;
const CURVES: [&str; 8] = [
    "position x",
    "position y",
    "position z",
    "target x",
    "target y",
    "target z",
    "twist",
    "field of view",
];

/// Same layout. The two signatures are compared byte by byte, so they stay.
///
/// Three zero floats are added at the end: at a curve's last key, the game also reads the key after it and multiplies
/// it by zero. For the last curve that is outside the values, where on the Xbox a NaN could be.
///
/// The files of the disc have a few bytes behind the values. The game can't get there: it only follows the curves, all of
/// which have to lie inside the values here, and it uses the size of the values for nothing. So those bytes are dropped.
fn path_to_little_endian(data: &[u8]) -> Result<Vec<u8>, String> {
    let mut s = Swap::new(data);
    let magic = s.bytes(0, 8)?;
    let keys = match magic {
        b"ANDOCANM" => false,
        b"ANDOCKAN" => true,
        _ => return s.fail("not a camera animation"),
    };
    let version = s.u32(8)?;
    s.u32s(12, 5)?;
    let frames = s.u32(0x18)?;
    if version == 0 {
        return s.fail("version 0, which the game refuses");
    }
    // The game takes the last frame, `frames - 1`.
    if frames == 0 {
        return s.fail("no frames");
    }
    let sizes = HEADER.saturating_add(s.u32(0x1C)? as usize);
    let values = sizes.saturating_add(4);
    let size = s.u32(sizes)? as usize;
    let count = size / 4;
    s.enter("values", values, data.len());
    if size % 4 != 0 {
        return s.fail(format!("{size} bytes"));
    }
    s.need(values, count, 4)?;

    let entry = if keys { 12 } else { 8 };
    for (i, name) in CURVES.iter().enumerate() {
        s.enter(*name, HEADER, sizes);
        let at = HEADER + i * entry;
        let length = s.u32(at)? as usize;
        let first = s.u32(at + 4)? as usize;
        let floats = match (keys, length) {
            (_, 0) => return s.fail("is empty"),
            (false, n) => n,
            (true, n) => {
                let size = match s.u32(at + 8)? {
                    0 => 3,
                    1 => 4,
                    t => return s.fail(format!("unknown key type {t}")),
                };
                // A single key is just a value.
                if n == 1 {
                    1
                } else {
                    n.saturating_mul(size)
                }
            }
        };
        if first.saturating_add(floats) > count {
            return s.fail(format!(
                "{length} keys from {first} don't fit in {count} values"
            ));
        }
    }
    s.enter("values", values, data.len());
    s.u32s(values, count)?;
    s.unread_is_zero(HEADER, values + size)?;
    let behind = data.len() - (values + size);
    if behind > MOST_BEHIND {
        return s.fail(format!("{behind} bytes behind them"));
    }
    let mut new = s.finish();
    new.truncate(values + size);
    new.extend([0; 12]);
    Ok(new)
}

#[cfg(test)]
mod tests {
    use super::super::bcsv::tests::sample as table;
    use super::super::convert;
    use super::super::lyt::tests::{check, error, Big, Reader};
    use super::*;

    /// Values of each curve, and for curves with keys whether a key has 4 numbers.
    fn sample(magic: &str, curves: [(bool, &[f32]); 8]) -> Vec<u8> {
        let keys = magic == "ANDOCKAN";
        let mut b = Big::default();
        b.name(magic, 8).u32s(&[1, 0, 1, 4, 5]);
        b.u32(if keys { 96 } else { 64 });
        let mut first = 0;
        for (four, values) in curves {
            let count = match (keys, values.len()) {
                (true, n) if n > 1 => n / if four { 4 } else { 3 },
                (_, n) => n,
            };
            b.u32s(&[count as u32, first]);
            if keys {
                b.u32(four.into());
            }
            first += values.len() as u32;
        }
        b.u32(first * 4);
        curves.iter().for_each(|c| {
            b.f32s(c.1);
        });
        b.0
    }

    fn frames() -> Vec<u8> {
        let many: &[f32] = &[1.0, 2.0, 4.0, 8.0, 16.0];
        let curves = [many, &[7.0], many, &[1.5, 2.5], many, many, &[0.0], &[45.0]];
        sample("ANDOCANM", curves.map(|c| (false, c)))
    }

    fn keys() -> Vec<u8> {
        let three: &[f32] = &[0.0, 1.0, 0.5, 2.0, 5.0, -1.0, 4.0, 9.0, 3.0];
        let four: &[f32] = &[0.0, 1.0, 0.5, 0.25, 4.0, 5.0, -1.0, 2.0];
        let mut curves = [(false, three); 8];
        curves[1] = (true, four);
        curves[4] = (false, &[12.0]);
        curves[7] = (true, four);
        sample("ANDOCKAN", curves)
    }

    fn hermite(t: f32, k: [f32; 6]) -> f32 {
        let [t0, p0, m0, t1, p1, m1] = k;
        let length = t1 - t0;
        let x = (t - t0) / length;
        let (a, b) = (m0 / 30.0 * length, m1 / 30.0 * length);
        let bend = (2.0 * p0 - 2.0 * p1 + a + b) * x - 3.0 * p0 + 3.0 * p1 - 2.0 * a - b;
        (bend * x + a) * x + p0
    }

    /// `CameraAnim::loadBin` and the two accessors, at every half frame.
    fn see(data: &[u8], little: bool) -> Vec<u32> {
        let mut r = Reader::new(data, little);
        assert_eq!(&data[..5], b"ANDOC");
        let keyed = &data[4..8] == b"CKAN";
        r.see_u32s(8, 6);
        let values = 0x20 + r.u32(0x1C) + 4;
        r.see(r.u32(values - 4) / 4);
        // Past the end, the disc's file is followed by the archive's zeros.
        let value = |i: usize| match values + i * 4 {
            at if at + 4 <= data.len() => f32::from_bits(r.u32(at) as u32),
            _ => {
                assert!(!little, "the console would read past the end");
                0.0
            }
        };
        let get = |t: f32, i: usize| {
            let at = 0x20 + i * if keyed { 12 } else { 8 };
            let (count, first) = (r.u32(at), r.u32(at + 4));
            if !keyed {
                let whole = t as usize;
                let rate = (t - whole as f32).clamp(0.0, 1.0);
                if whole < count - 1 {
                    return (1.0 - rate) * value(first + whole) + rate * value(first + whole + 1);
                }
                return value(first + count - 1);
            }
            if count == 1 {
                return value(first);
            }
            let size = if r.u32(at + 8) == 0 { 3 } else { 4 };
            let (mut low, mut high) = (0, count);
            while low < high {
                let middle = (low + high) / 2;
                if value(first + middle * size) <= t {
                    low = middle + 1;
                } else {
                    high = middle;
                }
            }
            // Before the first key the game would read what is in front of the curve.
            let k = first + low.saturating_sub(1) * size;
            let k = [0, 1, size - 1, size, size + 1, size + 2].map(|i| value(k + i));
            hermite(t, k)
        };
        let frames = r.u32(0x18).min(6);
        let mut seen = Vec::new();
        for half in 0..frames * 2 - 1 {
            for i in 0..8 {
                let v = get(half as f32 / 2.0, i);
                // Which NaN a sum gives isn't fixed.
                seen.push(if v.is_nan() { u32::MAX } else { v.to_bits() });
            }
        }
        r.seen.extend(seen);
        r.seen
    }

    #[test]
    fn paths_read_the_same() {
        for old in [frames(), keys()] {
            let new = check(&old, path_to_little_endian, see);
            assert_eq!(new.len(), old.len() + 12);
            assert_eq!(new[..8], old[..8]);
            assert_eq!(new[8..12], [1, 0, 0, 0]);
            assert_eq!(new[0x18..0x1C], [5, 0, 0, 0]);
        }
        // At the last key: its own value.
        let new = path_to_little_endian(&keys()).unwrap();
        let last = see(&new, true);
        assert_eq!(f32::from_bits(last[last.len() - 1]), 5.0);
    }

    #[test]
    fn mistakes_are_named() {
        let with = |old: &[u8], at: usize, value: u32| {
            let mut bad = Big(old.to_vec());
            bad.set(at, value);
            path_to_little_endian(&bad.0)
        };
        error(with(&frames(), 4, 0), "not a camera animation");
        error(with(&frames(), 8, 0), "version 0");
        error(with(&frames(), 0x18, 0), "no frames");
        error(with(&frames(), 0x20, 0), "position x: is empty");
        error(with(&frames(), 0x5C, 999), "field of view: 1 keys from 999");
        error(with(&keys(), 0x28, 2), "position x: unknown key type 2");
        // Something between the curves and the values.
        let mut gap = frames();
        gap.splice(0x60..0x60, [0, 0, 0, 7]);
        gap[0x1C..0x20].copy_from_slice(&68u32.to_be_bytes());
        error(path_to_little_endian(&gap), "unknown data at 0x63");
    }

    #[test]
    fn what_is_behind_the_values_is_dropped() {
        for old in [frames(), keys()] {
            let new = path_to_little_endian(&old).unwrap();
            let mut long = old;
            long.extend([0x7F; 12]);
            assert_eq!(path_to_little_endian(&long).as_ref(), Ok(&new));
            long.extend([0; MOST_BEHIND - 11]);
            error(path_to_little_endian(&long), "values: 65 bytes behind them");
        }
    }

    #[test]
    fn known_by_name() {
        let kinds = |path: &str, data: &[u8]| {
            let mut out = Vec::new();
            let r = convert(&Input::new(path, data), &mut |o| {
                out.push((o.kind, o.data));
                Ok(())
            });
            r.map(|()| out)
        };
        let old = table();
        let new = bcsv::to_little_endian(&old).unwrap();
        let out = kinds("s/a.arc/camera/CameraParam.bcam", &old);
        assert_eq!(out, Ok(vec![(Kind::CAMERA, new)]));
        assert_eq!(kinds("a/b.canm", &frames()).unwrap()[0].0, Kind::CAMERA);
        let bad = kinds("a/b.bcam", b"1");
        assert!(matches!(bad, Err(ConvertError::Bad { .. })));
    }
}
