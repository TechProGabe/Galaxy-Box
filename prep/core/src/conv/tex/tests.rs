//! Made-up images only: random bytes, gradients and shapes.

use super::exceptions::{find, rule_for, Rule};
use super::file::{convert_bti, convert_tpl, Bti, Tpl};
use super::gx::{decode_level, decode_palette, level_side, GxFormat, PaletteFormat, Rgba};
use super::nv::{self, NvFormat};
use super::record::{self, Record, Sampler, RECORD_SIZE};
use super::reference::{gx_texel, nv_texel, swizzle};
use super::resize::{halve, pad, power_of_two, resize, Image};
use super::score::{psnr, Meter, EXACT};
use super::*;
use crate::conv::{convert as convert_file, ConvertError, Input};
use crate::pack::format::{Kind, FLAG_GPU};
use crate::pack::sha1::hex;

struct Rng(u32);
impl Rng {
    fn next(&mut self) -> u32 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 17;
        self.0 ^= self.0 << 5;
        self.0
    }
    fn bytes(&mut self, n: usize) -> Vec<u8> {
        (0..n).map(|_| (self.next() >> 11) as u8).collect()
    }
}

/// Writes one level in a GX format, texel by texel. No palettes and no CMPR.
fn gx_write(f: GxFormat, w: u32, h: u32, texel: impl Fn(u32, u32) -> Rgba) -> Vec<u8> {
    let (tw, th, bytes) = f.tile();
    let mut out = vec![0u8; f.level_size(w, h)];
    for y in 0..h {
        for x in 0..w {
            let p = texel(x, y);
            let tile = ((y / th * w.div_ceil(tw) + x / tw) * bytes) as usize;
            let i = (y % th * tw + x % tw) as usize;
            let r = |c: usize, top: u32| (u32::from(p[c]) * top + 127) / 255;
            let mut two = |v: u32| {
                out[tile + i * 2..tile + i * 2 + 2].copy_from_slice(&(v as u16).to_be_bytes());
            };
            match f {
                GxFormat::I4 => out[tile + i / 2] |= (r(0, 15) as u8) << (4 - i % 2 * 4),
                GxFormat::I8 => out[tile + i] = p[0],
                GxFormat::Ia4 => out[tile + i] = (r(3, 15) << 4 | r(0, 15)) as u8,
                GxFormat::Ia8 => two(u32::from(p[3]) << 8 | u32::from(p[0])),
                GxFormat::Rgb565 => two(r(0, 31) << 11 | r(1, 63) << 5 | r(2, 31)),
                GxFormat::Rgb5a3 if p[3] == 255 => {
                    two(0x8000 | r(0, 31) << 10 | r(1, 31) << 5 | r(2, 31));
                }
                GxFormat::Rgb5a3 => two(r(3, 7) << 12 | r(0, 15) << 8 | r(1, 15) << 4 | r(2, 15)),
                GxFormat::Rgba8 => {
                    two(u32::from(p[3]) << 8 | u32::from(p[0]));
                    out[tile + 32 + i * 2] = p[1];
                    out[tile + 33 + i * 2] = p[2];
                }
                _ => unreachable!(),
            }
        }
    }
    out
}

fn source(format: GxFormat, w: u32, h: u32, data: &[u8]) -> Source<'_> {
    Source {
        format,
        width: w,
        height: h,
        levels: 1,
        data,
        palette: None,
        sampler: Sampler::default(),
        opaque: false,
    }
}

fn with_mips(src: Source, levels: u32) -> Source {
    Source {
        levels,
        sampler: Sampler {
            min_filter: 5,
            max_lod: 80,
            ..src.sampler
        },
        ..src
    }
}

fn exact() -> Options {
    Options {
        rule: Some(Rule::Exact),
        ..Options::default()
    }
}

fn force(f: NvFormat) -> Options {
    Options {
        rule: Some(Rule::Format(f)),
        ..Options::default()
    }
}

/// A smooth picture: color ramps with a soft disc.
fn smooth(x: u32, y: u32, w: u32, h: u32) -> Rgba {
    let (r, g) = (x * 200 / w + 20, y * 180 / h + 40);
    let d = (x as i32 - w as i32 / 2).pow(2) + (y as i32 - h as i32 / 2).pow(2);
    let b = 230 - (d * 800 / (w * w + h * h) as i32).min(200) as u32;
    [r as u8, g as u8, b as u8, 255]
}

fn sampled(t: &Texture, l: u32) -> Vec<Rgba> {
    t.record.decode(&t.pixels, l).unwrap()
}

// Decoding

#[test]
fn gx_decoders_match_the_reference() {
    let mut rng = Rng(0x1234_5678);
    let sizes = [
        (1, 1),
        (2, 1),
        (3, 5),
        (4, 4),
        (8, 8),
        (9, 4),
        (13, 11),
        (16, 2),
        (31, 33),
        (64, 32),
    ];
    for f in GxFormat::ALL {
        for (w, h) in sizes {
            for kind in 0..3 {
                let kind = PaletteFormat::from_code(kind).unwrap();
                let data = rng.bytes(f.level_size(w, h));
                let colors = rng.bytes(2 << 14);
                let pal = decode_palette(kind, &colors);
                let (got, bad) = decode_level(f, &data, &pal, w, h).unwrap();
                assert_eq!(bad, 0);
                for (i, p) in got.iter().enumerate() {
                    let (x, y) = (i % w as usize, i / w as usize);
                    let want = gx_texel(f, &data, Some((kind, &colors)), w as usize, x, y);
                    assert_eq!(*p, want, "{} {w}x{h} at {x},{y}", f.name());
                }
            }
        }
    }
}

#[test]
fn gx_values_worked_out_by_hand() {
    let one = |f: GxFormat, b: &[u8]| {
        let mut data = b.to_vec();
        data.resize(64, 0);
        decode_level(f, &data, &[], 1, 1).unwrap().0[0]
    };
    assert_eq!(one(GxFormat::I4, &[0x90]), [0x99; 4]);
    assert_eq!(one(GxFormat::Ia4, &[0x3C]), [0xCC, 0xCC, 0xCC, 0x33]);
    assert_eq!(one(GxFormat::Ia8, &[0x40, 0x80]), [0x80, 0x80, 0x80, 0x40]);
    assert_eq!(one(GxFormat::Rgb565, &[0x08, 0x21]), [8, 4, 8, 255]);
    assert_eq!(one(GxFormat::Rgb5a3, &[0x31, 0x2F]), [17, 34, 255, 109]);
    assert_eq!(one(GxFormat::Rgb5a3, &[0xC2, 0x1F]), [132, 132, 255, 255]);
    // Red and blue ends, texels 0 to 3 in the four colors.
    let block = |c: [u8; 4]| {
        let mut b = c.to_vec();
        b.push(0b00_01_10_11);
        b.resize(32, 0);
        decode_level(GxFormat::Cmpr, &b, &[], 4, 1).unwrap().0
    };
    assert_eq!(
        block([0xF8, 0, 0, 0x1F]),
        [
            [255, 0, 0, 255],
            [0, 0, 255, 255],
            [159, 0, 95, 255],
            [95, 0, 159, 255]
        ]
    );
    assert_eq!(
        block([0, 0x1F, 0xF8, 0]),
        [
            [0, 0, 255, 255],
            [255, 0, 0, 255],
            [127, 0, 127, 255],
            [127, 0, 127, 0]
        ]
    );
}

#[test]
fn palette_overruns_are_counted() {
    let src = Source {
        palette: Some((PaletteFormat::Rgb565, &[0xFF; 32])),
        ..source(GxFormat::C8, 8, 4, &[15; 32])
    };
    assert_eq!(convert(&src, &exact()).unwrap().bad_indices, 0);
    let src = Source {
        data: &[16; 32],
        ..src
    };
    let t = convert(&src, &exact()).unwrap();
    assert_eq!(t.bad_indices, 32);
    assert_eq!(sampled(&t, 0), [[0; 4]; 32]);
    assert!(convert(
        &Source {
            palette: None,
            ..src
        },
        &exact()
    )
    .is_err());
}

// NV2A layout

#[test]
fn swizzle_matches_the_reference() {
    for (w, h) in (0..8).flat_map(|a| (0..8).map(move |b| (1u32 << a, 1u32 << b))) {
        let (xs, ys) = nv::swizzle_tables(w, h);
        let mut seen = vec![false; (w * h) as usize];
        for y in 0..h {
            for x in 0..w {
                let at = xs[x as usize] + ys[y as usize];
                assert_eq!(at, swizzle(x, y, w, h), "{w}x{h} at {x},{y}");
                assert!(!std::mem::replace(&mut seen[at as usize], true));
            }
        }
    }
    let (xs, ys) = nv::swizzle_tables(1024, 4);
    assert_eq!((xs[1023] + ys[3], xs[4], ys[1]), (4095, 16, 2));
}

#[test]
fn nv_formats_match_the_reference() {
    let mut rng = Rng(99);
    for f in NvFormat::ALL {
        for (w, h, linear) in [
            (1, 1, false),
            (2, 8, false),
            (16, 4, false),
            (32, 32, false),
            (13, 7, true),
            (40, 3, true),
        ] {
            if linear && f.is_dxt() {
                continue;
            }
            let pitch = if linear { f.pitch(w) } else { 0 };
            let size = if linear {
                (pitch * h) as usize
            } else {
                f.level_size(w, h)
            };
            let data = rng.bytes(size);
            let got = nv::decode_level(f, &data, w, h, linear);
            for (i, p) in got.iter().enumerate() {
                let (x, y) = (i as u32 % w, i as u32 / w);
                let want = nv_texel(f, &data, w, h, pitch, x, y);
                assert_eq!(*p, want, "{} {w}x{h} at {x},{y}", f.name());
            }
            if !f.is_dxt() {
                // These texels all exist in the format, so writing them back is exact.
                let mut again = Vec::new();
                nv::encode_level(f, &got, w, h, linear, &mut again);
                assert_eq!(nv::decode_level(f, &again, w, h, linear), got);
                assert_eq!(again.len(), data.len());
                assert!(got.iter().all(|p| nv::holds(f, *p)));
            }
        }
    }
}

#[test]
fn flat_and_two_color_blocks_are_as_good_as_the_format_allows() {
    for v in 0..=255u8 {
        for p in [[v, v, v, 255], [v, 0, 255 - v, 255], [7, v, 200, 255]] {
            let mut out = Vec::new();
            nv::encode_level(NvFormat::Dxt1, &[p; 16], 4, 4, false, &mut out);
            for q in nv::decode_level(NvFormat::Dxt1, &out, 4, 4, false) {
                assert!((0..3).all(|c| p[c].abs_diff(q[c]) <= 2), "{p:?} {q:?}");
                assert_eq!(q[3], 255);
            }
        }
    }
    // Two colors that 565 holds come back exactly, in either order.
    let (a, b) = ([255, 130, 0, 255], [8, 4, 74, 255]);
    for (a, b) in [(a, b), (b, a)] {
        let block: Vec<Rgba> = (0..16).map(|i| if i % 3 == 0 { a } else { b }).collect();
        for f in [NvFormat::Dxt1, NvFormat::Dxt5] {
            let mut out = Vec::new();
            nv::encode_level(f, &block, 4, 4, false, &mut out);
            assert_eq!(nv::decode_level(f, &out, 4, 4, false), block);
        }
    }
}

#[test]
fn dxt5_alpha() {
    let run = |a: [u8; 16]| {
        let block = a.map(|a| [90, 90, 90, a]);
        let mut out = Vec::new();
        nv::encode_level(NvFormat::Dxt5, &block, 4, 4, false, &mut out);
        let got = nv::decode_level(NvFormat::Dxt5, &out, 4, 4, false);
        (0..16).map(|i| got[i][3].abs_diff(a[i])).max().unwrap()
    };
    // All eight steps of RGB5A3 at once.
    let steps = [0, 36, 73, 109, 146, 182, 219, 255u8];
    assert!(run(std::array::from_fn(|i| steps[i % 8])) <= 1);
    assert_eq!(run(std::array::from_fn(|i| (i % 2) as u8 * 255)), 0);
    // Clear and solid texels with a narrow range between: the six-step mode keeps the ends exact.
    let e = run(std::array::from_fn(|i| [0, 255, 100, 104, 108, 112][i % 6]));
    assert!(e <= 2, "{e}");
    assert!(run(std::array::from_fn(|i| i as u8 * 17)) <= 19);
}

// CMPR

/// Reads a DXT1 block with GX's rules: same ends, same indices, GX's mixing.
fn dxt1_as_gx(d: &[u8], w: u32, x: u32, y: u32) -> Rgba {
    let b = &d[((y / 4 * w.div_ceil(4) + x / 4) * 8) as usize..][..8];
    let k = b[4 + (y % 4) as usize] >> (x % 4 * 2) & 3;
    // The same block for the reference decoder: big-endian, texel 0 on top.
    let gx = [b[1], b[0], b[3], b[2], k << 6, 0, 0, 0];
    gx_texel(GxFormat::Cmpr, &gx, None, 4, 0, 0)
}

#[test]
fn cmpr_blocks_are_copied_without_loss() {
    let mut rng = Rng(7);
    for (w, h, levels) in [(64, 32, 7), (8, 8, 4), (4, 4, 3), (16, 128, 8), (1, 2, 2)] {
        let data = rng.bytes(GxFormat::Cmpr.chain_size(w, h, levels));
        let src = with_mips(source(GxFormat::Cmpr, w, h, &data), levels);
        let t = convert(&src, &force(NvFormat::Dxt1)).unwrap();
        assert_eq!(u32::from(t.record.levels), levels);
        for l in 0..levels {
            let (lw, lh) = (level_side(w, l), level_side(h, l));
            let level = &data[GxFormat::Cmpr.chain_size(w, h, l)..];
            let stored = &t.pixels[NvFormat::Dxt1.chain_size(w, h, l)..];
            for y in 0..lh {
                for x in 0..lw {
                    let want = gx_texel(
                        GxFormat::Cmpr,
                        level,
                        None,
                        lw as usize,
                        x as usize,
                        y as usize,
                    );
                    assert_eq!(dxt1_as_gx(stored, lw, x, y), want, "{w}x{h} level {l}");
                }
            }
        }
    }
}

/// 8x8 of one tile: every block has these ends and this index row.
fn cmpr_tile(c0: u16, c1: u16, row: u8) -> Vec<u8> {
    let (a, b) = (c0.to_be_bytes(), c1.to_be_bytes());
    [a[0], a[1], b[0], b[1], row, row, row, row].repeat(4)
}

#[test]
fn cmpr_with_holes() {
    let run = |data: &[u8], opaque: bool, opt: &Options| {
        let src = Source {
            opaque,
            ..source(GxFormat::Cmpr, 8, 8, data)
        };
        convert(&src, opt).unwrap()
    };
    let opt = Options::default();
    // Four colors, or three without the transparent one.
    let four = cmpr_tile(0xF800, 0x001F, 0b00_01_10_11);
    assert_eq!(run(&four, false, &opt).record.format, NvFormat::Dxt1);
    let three = cmpr_tile(0x001F, 0xF800, 0b00_01_10_00);
    assert_eq!(run(&three, false, &opt).record.format, NvFormat::Dxt1);
    // Holes in black, and holes everywhere, look the same in DXT1.
    let black = cmpr_tile(0, 0, 0b00_01_11_11);
    let t = run(&black, false, &opt);
    assert_eq!((t.record.format, t.score.worst()), (NvFormat::Dxt1, EXACT));
    let empty = cmpr_tile(0xF800, 0xF800, 0xFF);
    let t = run(&empty, false, &opt);
    assert_eq!(t.record.format, NvFormat::Dxt1);
    assert_ne!(t.record.flags & record::BLACK_HOLES, 0);
    // ...unless the texture says it is drawn without alpha.
    let t = run(&empty, true, &opt);
    assert_eq!(t.record.format, NvFormat::Dxt5);
    assert_eq!(t.record.flags & record::BLACK_HOLES, 0);
    // Colored holes next to solid texels need DXT5. Ends are exact, alpha too.
    let holes = cmpr_tile(0x001F, 0xF800, 0b00_01_00_11);
    let t = run(&holes, false, &opt);
    assert_eq!(t.record.format, NvFormat::Dxt5);
    assert_eq!(t.score.alpha, EXACT);
    let (want, _) = decode_level(GxFormat::Cmpr, &holes, &[], 8, 8).unwrap();
    for (p, q) in want.iter().zip(sampled(&t, 0)) {
        if p[3] != 0 {
            assert_eq!(*p, q);
        } else {
            // The purple hole gets the nearest of the four, not black.
            assert!(q[0] > 60 && q[2] > 60, "{q:?}");
        }
    }
    let t = run(&holes, false, &exact());
    assert_eq!(sampled(&t, 0), want);
    // The exception list can still ask for the small one.
    let t = run(&holes, false, &force(NvFormat::Dxt1));
    assert_eq!(t.record.format, NvFormat::Dxt1);
}

#[test]
fn cmpr_to_dxt5_error_is_bounded() {
    let mut rng = Rng(4242);
    let data = rng.bytes(GxFormat::Cmpr.level_size(64, 64));
    let src = source(GxFormat::Cmpr, 64, 64, &data);
    let t = convert(&src, &force(NvFormat::Dxt5)).unwrap();
    assert_eq!(t.score.alpha, EXACT);
    // Random ends are the worst case: a three-color block misses its middle by up to a sixth of the range, and even a
    // copied one mixes 1:2 instead of 3:5.
    assert!(t.score.color > 2600, "{:?}", t.score);
    assert!(t.score.block > 1700, "{:?}", t.score);
}

// Choosing

#[test]
fn intensity_formats_keep_their_meaning() {
    let mut rng = Rng(5);
    for (f, stored) in [
        (GxFormat::I4, NvFormat::Ay8),
        (GxFormat::I8, NvFormat::Ay8),
        (GxFormat::Ia4, NvFormat::A8y8),
        (GxFormat::Ia8, NvFormat::A8y8),
    ] {
        let data = rng.bytes(f.level_size(32, 32));
        let (want, _) = decode_level(f, &data, &[], 32, 32).unwrap();
        // Noise doesn't compress, so both ways end at the exact format.
        for opt in [Options::default(), exact()] {
            let t = convert(&source(f, 32, 32, &data), &opt).unwrap();
            assert_eq!(t.record.format, stored, "{}", f.name());
            assert_eq!(sampled(&t, 0), want);
        }
    }
    // A smooth one goes to DXT1, with alpha read from blue.
    let ramp = |x: u32, y: u32| [(x * 3 + y) as u8; 4];
    let data = gx_write(GxFormat::I8, 64, 64, ramp);
    let t = convert(&source(GxFormat::I8, 64, 64, &data), &Options::default()).unwrap();
    assert_eq!(t.record.format, NvFormat::Dxt1);
    assert_ne!(t.record.flags & record::ALPHA_FROM_BLUE, 0);
    assert!(t.score.alpha >= 3300);
    for (i, p) in sampled(&t, 0).iter().enumerate() {
        let v = (i as u32 % 64 * 3 + i as u32 / 64) as u8;
        assert!(p.iter().all(|c| c.abs_diff(v) <= 12), "{v} {p:?}");
    }
}

#[test]
fn formats_are_chosen_by_content() {
    let opt = Options::default();
    let run = |f: GxFormat, texel: &dyn Fn(u32, u32) -> Rgba| {
        let data = gx_write(f, 64, 64, texel);
        convert(&source(f, 64, 64, &data), &opt).unwrap()
    };
    let noise = |x: u32, y: u32| Rng((x * 7919 + y * 104_729 + 1).wrapping_mul(2_654_435)).next();
    let rgb = |v: u32, a: u8| [v as u8, (v >> 8) as u8, (v >> 16) as u8, a];
    let pic = |x, y| smooth(x, y, 64, 64);
    type Case<'a> = (GxFormat, &'a dyn Fn(u32, u32) -> Rgba, NvFormat);
    let cases: [Case; 10] = [
        (GxFormat::Rgb565, &pic, NvFormat::Dxt1),
        (GxFormat::Rgba8, &pic, NvFormat::Dxt1),
        (
            GxFormat::Rgb5a3,
            &|x, y| {
                let p = pic(x, y);
                [p[0], p[1], p[2], if x < 20 { 0 } else { 255 }]
            },
            NvFormat::Dxt5,
        ),
        (
            GxFormat::Rgba8,
            &|x, y| [pic(x, y)[0], 90, 40, (x * 4) as u8],
            NvFormat::Dxt5,
        ),
        (
            GxFormat::Rgb565,
            &|x, y| rgb(noise(x, y), 255),
            NvFormat::R5g6b5,
        ),
        (
            GxFormat::Rgb5a3,
            &|x, y| rgb(noise(x, y), 255),
            NvFormat::A1r5g5b5,
        ),
        (
            GxFormat::Rgba8,
            &|x, y| rgb(noise(x, y), (noise(y, x) >> 9) as u8),
            NvFormat::A4r4g4b4,
        ),
        // White with alpha, whatever it was stored as.
        (
            GxFormat::Ia8,
            &|x, y| [255, 255, 255, noise(x, y) as u8],
            NvFormat::A8,
        ),
        (
            GxFormat::Ia8,
            &|x, y| {
                let v = noise(x, y) as u8;
                [v, v, v, 255]
            },
            NvFormat::Y8,
        ),
        (GxFormat::I8, &|_, _| [255; 4], NvFormat::Dxt1),
    ];
    for (i, (f, texel, want)) in cases.iter().enumerate() {
        let t = run(*f, texel);
        assert_eq!(t.record.format, *want, "case {i}: {:?}", t.score);
        let lossy = t.score.worst() < EXACT;
        assert!(!lossy || t.score.worst() >= opt.min_psnr && t.score.block >= opt.min_block_psnr);
    }
    // At this size everything takes 128 bytes, so nothing may be lost.
    let data = gx_write(GxFormat::Rgba8, 4, 4, |x, y| rgb(noise(x, y), 255));
    let t = convert(&source(GxFormat::Rgba8, 4, 4, &data), &opt).unwrap();
    assert_eq!((t.record.format, t.pixels.len()), (NvFormat::A8r8g8b8, 128));
}

#[test]
fn giving_up_early_never_changes_the_choice() {
    let (mut gave_up, mut went_on) = (0, 0);
    for noise in 0..40u32 {
        let texels: Vec<Rgba> = (0..128 * 64u32)
            .map(|i| {
                let j = Rng((i + 1).wrapping_mul(2_654_435_761)).next();
                let rough = if i % 128 < 40 { noise * 4 } else { 1 };
                smooth(i % 128, i / 128, 128, 64).map(|v| v.saturating_add((j % (rough + 1)) as u8))
            })
            .collect();
        let levels = [Level {
            image: image(texels, 128, 64),
            cmpr: None,
        }];
        let content = Content::of(&levels);
        let opt = Options {
            min_block_psnr: 3000,
            ..Options::default()
        };
        for f in [NvFormat::Dxt1, NvFormat::Dxt5, NvFormat::A4r4g4b4] {
            let full = encode(shape(f, false, &levels), &levels, &content);
            if hopeless(f, &levels[0].image, &content, &opt) {
                assert!(full.score.block < opt.min_block_psnr);
                gave_up += 1;
            } else {
                went_on += 1;
            }
        }
    }
    assert!(gave_up > 10 && went_on > 10, "{gave_up} {went_on}");
}

#[test]
fn content_matches_texel_by_texel_checks() {
    let mut rng = Rng(21);
    for i in 0..3000u32 {
        // Mostly values that some format holds.
        let v = rng.next().to_le_bytes();
        let mut p = v.map(|v| match i % 4 {
            0 => v & 15,
            1 => v & 0xF8 | v >> 5,
            2 => v & 0xFC | v >> 6,
            _ => v,
        });
        if i % 4 == 0 {
            p = p.map(|v| v * 17);
        }
        if i % 3 == 0 {
            p = [p[0], p[0], p[0], p[i as usize / 3 % 2 * 3]];
        }
        if i % 5 < 3 {
            p[3] = [255, 0, p[3]][i as usize % 5];
        }
        if i % 11 == 0 {
            p = [255, 255, 255, p[3]];
        }
        let content = Content::of(&[Level {
            image: image(vec![p], 1, 1),
            cmpr: None,
        }]);
        let want: Vec<_> = NvFormat::ALL
            .into_iter()
            .filter(|f| !f.is_dxt() && *f != NvFormat::G8b8 && nv::holds(*f, p))
            .collect();
        assert_eq!(content.exact, want, "{p:?}");
        assert_eq!(content.opaque, p[3] == 255);
    }
}

/// What the console bends with: every texel as it was, and never in blocks, which it can't rewrite.
#[test]
fn offsets_are_exact_and_never_compressed() {
    let mut rng = Rng(78);
    let colors = rng.bytes(2 << 14);
    for f in GxFormat::ALL {
        for (w, h) in [(64, 64), (20, 12)] {
            let data = rng.bytes(f.level_size(w, h));
            let src = Source {
                palette: Some((PaletteFormat::Rgb5a3, &colors)),
                ..source(f, w, h, &data)
            };
            let opt = Options {
                rule: Some(Rule::Offsets),
                odd_size: OddSize::Keep,
                ..Options::default()
            };
            let t = convert(&src, &opt).unwrap();
            let stored = t.record.format;
            assert!(stored.holds_offsets() && !stored.is_dxt(), "{stored:?}");
            let same = convert(
                &src,
                &Options {
                    rule: Some(Rule::Exact),
                    ..opt
                },
            )
            .unwrap();
            let rows = |t: &Texture| -> Vec<Rgba> {
                let wide = u32::from(t.record.width);
                let texels = sampled(t, 0);
                (0..w * h)
                    .map(|i| texels[(i / w * wide + i % w) as usize])
                    .collect()
            };
            assert_eq!(rows(&t), rows(&same), "{f:?}");
        }
    }
    // The case from the first real level: a flat rule keeps the blocks, this one doesn't.
    let data = rng.bytes(GxFormat::Cmpr.level_size(64, 64));
    let src = source(GxFormat::Cmpr, 64, 64, &data);
    let of = |rule| {
        let opt = Options {
            rule: Some(rule),
            ..Options::default()
        };
        convert(&src, &opt).unwrap().record.format
    };
    let opaque = GxFormat::Cmpr.level_size(64, 64);
    assert_eq!(opaque, 2048);
    assert_eq!(of(Rule::Offsets), NvFormat::A8r8g8b8);
}

#[test]
fn exact_is_exact_for_every_format() {
    let mut rng = Rng(77);
    let colors = rng.bytes(2 << 14);
    for f in GxFormat::ALL {
        for (w, h) in [(32, 16), (20, 12)] {
            for kind in [
                PaletteFormat::Ia8,
                PaletteFormat::Rgb565,
                PaletteFormat::Rgb5a3,
            ] {
                let data = rng.bytes(f.level_size(w, h));
                let src = Source {
                    palette: Some((kind, &colors)),
                    ..source(f, w, h, &data)
                };
                let opt = Options {
                    odd_size: OddSize::Keep,
                    ..exact()
                };
                let t = convert(&src, &opt).unwrap();
                let got = sampled(&t, 0);
                let stride = u32::from(t.record.width);
                for y in 0..h {
                    for x in 0..w {
                        let want = gx_texel(
                            f,
                            &data,
                            Some((kind, &colors)),
                            w as usize,
                            x as usize,
                            y as usize,
                        );
                        assert_eq!(got[(y * stride + x) as usize], want, "{}", f.name());
                    }
                }
                assert_eq!(t.score.worst(), EXACT);
                assert_eq!(t.score.max_error, 0);
            }
        }
    }
}

#[test]
fn forced_formats_are_bounded() {
    let data = gx_write(GxFormat::Rgba8, 64, 64, |x, y| {
        let p = smooth(x, y, 64, 64);
        [p[0], p[1], p[2], (y * 4) as u8]
    });
    let src = source(GxFormat::Rgba8, 64, 64, &data);
    for (f, color, alpha) in [
        (NvFormat::Dxt5, 3700, 4500),
        (NvFormat::A4r4g4b4, 3300, 3300),
        (NvFormat::A1r5g5b5, 3900, 0),
        (NvFormat::R5g6b5, 4000, 0),
        (NvFormat::A8r8g8b8, EXACT, EXACT),
    ] {
        let t = convert(&src, &force(f)).unwrap();
        assert_eq!(t.record.format, f);
        assert!(
            t.score.color >= color && t.score.alpha >= alpha,
            "{} {:?}",
            f.name(),
            t.score
        );
    }
}

// Mips, sizes, options

#[test]
fn source_mips_are_kept_and_unused_ones_dropped() {
    let mut data = Vec::new();
    for l in 0..7 {
        data.extend(gx_write(GxFormat::Rgb565, 64 >> l, 64 >> l, |_, _| {
            [l as u8 * 33, 0, 255, 255]
        }));
    }
    let src = with_mips(source(GxFormat::Rgb565, 64, 64, &data), 7);
    let t = convert(&src, &exact()).unwrap();
    assert_eq!(t.record.levels, 7);
    for l in 0..7 {
        assert_eq!(sampled(&t, l)[0][0], l as u8 * 33, "level {l}");
    }
    let levels = |min_filter, max_lod| {
        let sampler = Sampler {
            min_filter,
            max_lod,
            ..Sampler::default()
        };
        convert(&Source { sampler, ..src }, &exact())
            .unwrap()
            .record
            .levels
    };
    assert_eq!([levels(1, 48), levels(5, 0), levels(5, 17)], [1, 1, 4]);

    let drop = |n, src: &Source| {
        convert(
            src,
            &Options {
                drop_top: n,
                ..exact()
            },
        )
        .unwrap()
    };
    let t = drop(2, &src);
    assert_eq!(
        (t.record.dropped, t.record.levels, t.record.width),
        (2, 5, 16)
    );
    assert_eq!(t.record.src_width, 64);
    assert_eq!(sampled(&t, 0)[0][0], 66);
    // Limits count from the new top level.
    let r = t.record.to_bytes();
    let control0 = u32::from_le_bytes(r[24..28].try_into().unwrap());
    assert_eq!(control0, 1 << 30 | ((80 - 16) * 32) << 6);
    // Never under 8, and made from the last level when there is none.
    assert_eq!(drop(9, &src).record.width, 8);
    let t = drop(1, &source(GxFormat::Rgb565, 64, 64, &data));
    assert_eq!((t.record.levels, t.record.width), (1, 32));
}

#[test]
fn made_mips() {
    let data = gx_write(GxFormat::Rgba8, 32, 8, |x, y| smooth(x, y, 32, 8));
    let opt = Options {
        make_mips: true,
        ..exact()
    };
    let t = convert(&source(GxFormat::Rgba8, 32, 8, &data), &opt).unwrap();
    assert_eq!(t.record.levels, 6);
    assert_ne!(t.record.flags & record::MIPS_MADE, 0);
    let top = image(sampled(&t, 0), 32, 8);
    assert_eq!(sampled(&t, 1), halve(&top).texels);
    assert_eq!(Record::parse(&t.record.to_bytes()), Ok(t.record));
}

fn image(texels: Vec<Rgba>, w: u32, h: u32) -> Image {
    Image { w, h, texels }
}

#[test]
fn resizing() {
    let sides = [1, 2, 3, 5, 80, 81, 96, 160, 161, 600, 640, 641, 1000, 1024];
    assert_eq!(
        sides.map(power_of_two),
        [1, 2, 4, 4, 64, 128, 128, 128, 256, 512, 512, 1024, 1024, 1024]
    );
    let flat = image(vec![[9, 200, 255, 1]; 15 * 7], 15, 7);
    for (w, h) in [(16, 8), (8, 4), (1, 1), (64, 2)] {
        let r = resize(&flat, w, h);
        assert_eq!(r.texels, vec![[9, 200, 255, 1]; (w * h) as usize]);
    }
    // 2x2 average, rounded to nearest.
    let four = image(
        vec![
            [0, 10, 255, 0],
            [1, 20, 255, 0],
            [1, 30, 255, 0],
            [0, 41, 254, 1],
        ],
        2,
        2,
    );
    assert_eq!(halve(&four).texels, [[1, 25, 255, 0]]);
    // A ramp stays a ramp.
    let ramp = image((0..100).map(|x| [x as u8 * 2; 4]).collect(), 100, 1);
    let r = resize(&ramp, 128, 1);
    for (x, p) in r.texels.iter().enumerate() {
        let want = ((x as f64 + 0.5) * 100.0 / 128.0 - 0.5) * 2.0;
        assert!((f64::from(p[0]) - want.clamp(0.0, 198.0)).abs() <= 1.0);
    }
    let p = pad(&image(vec![[1; 4], [2; 4]], 1, 2), 2, 4);
    assert_eq!(
        p.texels.iter().map(|p| p[0]).collect::<Vec<_>>(),
        [1, 1, 2, 2, 2, 2, 2, 2]
    );
}

#[test]
fn odd_sizes() {
    let (w, h) = (100, 60);
    let data = gx_write(GxFormat::Rgb565, w, h, |x, y| smooth(x, y, w, h));
    let src = source(GxFormat::Rgb565, w, h, &data);
    let t = convert(&src, &Options::default()).unwrap();
    assert_eq!((t.record.width, t.record.height), (128, 64));
    assert_eq!(t.record.flags, record::RESIZED | record::BINARY_ALPHA);
    assert!(
        t.score.resize > 4000 && t.score.resize < EXACT,
        "{:?}",
        t.score
    );

    // Kept: DXT1 in a padded 128x64 is smaller than 16 bits a texel in a row.
    let t = convert(&src, &Options::flat()).unwrap();
    assert_eq!(t.record.format, NvFormat::Dxt1);
    assert_eq!(t.record.flags, record::PADDED | record::BINARY_ALPHA);
    assert_eq!((t.record.width, t.record.src_width), (128, 100));
    let got = sampled(&t, 0);
    assert!((100..128).all(|x| got[x][0].abs_diff(got[99][0]) <= 8));

    // Exact: linear, rows of 200 bytes on 64.
    let opt = Options {
        rule: Some(Rule::Exact),
        ..Options::flat()
    };
    let t = convert(&src, &opt).unwrap();
    assert_eq!(t.record.flags, record::LINEAR | record::BINARY_ALPHA);
    assert_eq!((t.record.width, t.pixels.len()), (100, 256 * 60));
    let (want, _) = decode_level(GxFormat::Rgb565, &data, &[], w, h).unwrap();
    assert_eq!(sampled(&t, 0), want);
    let r = t.record.to_bytes();
    let word = |at: usize| u32::from_le_bytes(r[at..at + 4].try_into().unwrap());
    // Format, address, control 1, size.
    assert_eq!(word(12), 0x0001_1129);
    assert_eq!(word(16), 0x0003_0303);
    assert_eq!((word(28), word(32)), (256 << 16, 100 << 16 | 60));

    // CMPR pads too: whole blocks are copied.
    let mut rng = Rng(8);
    let data = rng.bytes(GxFormat::Cmpr.level_size(20, 12));
    let src = source(GxFormat::Cmpr, 20, 12, &data);
    let opt = Options {
        rule: Some(Rule::Format(NvFormat::Dxt1)),
        ..Options::flat()
    };
    let t = convert(&src, &opt).unwrap();
    assert_eq!((t.record.width, t.record.height), (32, 16));
    for (x, y) in (0..12).flat_map(|y| (0..20).map(move |x| (x, y))) {
        let want = gx_texel(GxFormat::Cmpr, &data, None, 20, x as usize, y as usize);
        assert_eq!(dxt1_as_gx(&t.pixels, 32, x, y), want);
    }
}

// Scores and exceptions

#[test]
fn psnr_matches_floating_point() {
    let mut rng = Rng(3);
    for i in 0..2000 {
        let count = u64::from(rng.next() % 4_000_000) + 1;
        let error = (u64::from(rng.next()) >> (i % 30))
            .min(count * 65025)
            .max(1);
        let want = 1000.0 * (65025.0 * count as f64 / error as f64).log10();
        let got = f64::from(psnr(error, count));
        assert!((got - want.min(9998.0)).abs() <= 1.01, "{got} {want}");
    }
    assert_eq!((psnr(0, 5), psnr(65025 * 9, 1)), (EXACT, 0));
    // A clear texel's color doesn't count, its alpha does.
    let mut m = Meter::default();
    m.add(&[[9, 9, 9, 0]], 1, &[[0, 0, 0, 0]], 1, 1, 1);
    assert_eq!(m.score().worst(), EXACT);
    m.add(&[[9, 9, 9, 0]], 1, &[[9, 9, 9, 3]], 1, 1, 1);
    assert_eq!((m.score().color, m.score().max_error), (EXACT, 3));
}

#[test]
fn exceptions() {
    assert_eq!(rule_for("a/b/SomeFurLength.bti"), Some(Rule::KeepGx));
    for name in ["FurIndirect", "WaterCameraFilter", "WaterPipeInside"] {
        assert_eq!(rule_for(&format!("x/{name}.bti")), Some(Rule::Offsets));
    }
    for name in ["Water", "OceanSphere"] {
        assert_eq!(rule_for(&format!("x/{name}.bti")), Some(Rule::Exact));
    }
    assert_eq!(rule_for("x/UnderWater.bti"), None);
    // Reaching the end proves that every line parses.
    assert_eq!(
        find(include_str!("exceptions.txt"), "x/other.bti"),
        Ok(None)
    );
    let list = "# note\n\n a?c/*:Sky* = dxt5\n*.tpl=a8r8g8b8\n";
    let f = |n: &str| find(list, n).unwrap();
    assert_eq!(f("ABC/m.bdl:sky_01"), Some(Rule::Format(NvFormat::Dxt5)));
    assert_eq!(f("abc/m.bdl:ground"), None);
    assert_eq!(f("q.tpl.tpl"), Some(Rule::Format(NvFormat::A8r8g8b8)));
    assert_eq!(f("q.tplx"), None);
    assert!(find("a = dxt9", "a").is_err() && find("a dxt1", "a").is_err());
}

// Records and files

fn bti(f: GxFormat, w: u16, h: u16, data: &[u8], colors: &[u8]) -> Vec<u8> {
    let mut b = vec![f as u8, 2];
    b.extend(w.to_be_bytes());
    b.extend(h.to_be_bytes());
    b.extend([1, 2]);
    b.extend([1, 2]);
    b.extend((colors.len() as u16 / 2).to_be_bytes());
    b.extend((32 + data.len() as u32).to_be_bytes());
    b.extend([0, 0, 0, 0, 1, 1, 0, 0, 1, 0]);
    b.extend((-50i16).to_be_bytes());
    b.extend(32u32.to_be_bytes());
    b.extend(data);
    b.extend(colors);
    b
}

#[test]
fn bti_files() {
    let mut rng = Rng(11);
    let (data, colors) = (rng.bytes(64), rng.bytes(32));
    let file = bti(GxFormat::C4, 16, 8, &data, &colors);
    let (out, pixels) = convert_bti(&file, &exact()).unwrap();
    let pixels = pixels.unwrap();
    assert_eq!(out[..8], [8, 2, 16, 0, 8, 0, 1, 2]);
    assert_eq!(out[8..16], [0; 8]);
    assert_eq!(i16::from_le_bytes([out[0x1A], out[0x1B]]), -50);
    assert_eq!(out[0x1C..0x20], [32, 0, 0, 0]);
    let r = Record::parse(&out[32..]).unwrap();
    assert_eq!((r.pixel_offset, r.sampler.lod_bias), (0, -16));
    assert_eq!(r.palette_format, Some(PaletteFormat::Rgb5a3));
    assert_eq!((out.len(), pixels.len()), (96, r.pixel_size as usize));
    let got = r.decode(&pixels, 0).unwrap();
    for (i, p) in got.iter().enumerate() {
        let pal = Some((PaletteFormat::Rgb5a3, &colors[..]));
        assert_eq!(*p, gx_texel(GxFormat::C4, &data, pal, 16, i % 16, i / 16));
    }
    // Any cut is an error.
    for n in 0..file.len() {
        assert!(convert_bti(&file[..n], &exact()).is_err(), "{n}");
    }
    // Kept for the CPU: only the struct changes.
    let file = bti(GxFormat::I8, 16, 8, &data.repeat(2), &[]);
    let gx = Options {
        rule: Some(Rule::KeepGx),
        ..Options::default()
    };
    let (out, pixels) = convert_bti(&file, &gx).unwrap();
    assert_eq!(pixels, None);
    assert_eq!(out[32..], data.repeat(2));
    assert!(convert(&Bti::parse(&file, 0).unwrap().source, &gx).is_err());
}

/// Format, width, height, pixels, palette.
type TplEntry<'a> = Option<(GxFormat, u16, u16, &'a [u8], &'a [u8])>;

fn tpl(images: &[TplEntry]) -> Vec<u8> {
    let mut b = Vec::new();
    let table = 12 + images.len() * 8;
    let mut at = table;
    b.extend(2_142_000u32.to_be_bytes());
    b.extend((images.len() as u32).to_be_bytes());
    b.extend(12u32.to_be_bytes());
    let mut rest = Vec::new();
    for i in images {
        let Some((f, w, h, data, colors)) = i else {
            b.extend([0; 8]);
            continue;
        };
        b.extend((at as u32).to_be_bytes());
        b.extend((if colors.is_empty() { 0 } else { at as u32 + 36 }).to_be_bytes());
        rest.extend(h.to_be_bytes());
        rest.extend(w.to_be_bytes());
        for v in [
            *f as u32,
            at as u32 + 48,
            0,
            0,
            1,
            1,
            (-1.5f32).to_bits(),
            0,
        ] {
            rest.extend(v.to_be_bytes());
        }
        rest.extend((colors.len() as u16 / 2).to_be_bytes());
        rest.extend([0, 0, 0, 0, 0, 2]);
        rest.extend(((at + 48 + data.len()) as u32).to_be_bytes());
        rest.extend(*data);
        rest.extend(*colors);
        at = table + rest.len();
    }
    b.extend(rest);
    b
}

#[test]
fn tpl_files() {
    let mut rng = Rng(12);
    let (a, b, colors) = (rng.bytes(64), rng.bytes(32 * 6), rng.bytes(512));
    let file = tpl(&[
        Some((GxFormat::I4, 16, 8, &a, &[])),
        None,
        Some((GxFormat::C8, 17, 6, &b, &colors)),
        Some((GxFormat::I4, 16, 8, &a, &[])),
    ]);
    let opt = Options {
        rule: Some(Rule::Exact),
        ..Options::flat()
    };
    let (out, pixels) = convert_tpl(&file, &opt).unwrap();
    let pixels = pixels.unwrap();
    let word = |at: usize| u32::from_le_bytes(out[at..at + 4].try_into().unwrap()) as usize;
    assert_eq!((word(0), word(4), word(8)), (2_142_000, 4, 12));
    assert_eq!((word(12 + 8), word(12 + 16 + 4)), (0, 0));
    let head = word(12 + 16);
    assert_eq!(out[head..head + 4], [6, 0, 17, 0]);
    assert_eq!(word(head + 4), 9);
    assert_eq!(f32::from_bits(word(head + 28) as u32), -1.5);
    let r = Record::parse(&out[word(head + 8)..]).unwrap();
    assert_eq!((r.src_width, r.src_height), (17, 6));
    assert_eq!(r.sampler.lod_bias, -48);
    let got = r.decode(&pixels[r.pixel_offset as usize..], 0).unwrap();
    for (x, y) in (0..6).flat_map(|y| (0..17).map(move |x| (x, y))) {
        let pal = Some((PaletteFormat::Rgb5a3, &colors[..]));
        let want = gx_texel(GxFormat::C8, &b, pal, 17, x, y);
        assert_eq!(got[y * usize::from(r.width) + x], want);
    }
    // Entries 0 and 3 have the same picture: two records, one set of pixels.
    let at = |i: usize| Record::parse(&out[word(word(12 + i * 8) + 8)..]).unwrap();
    assert_eq!(at(0).pixel_offset, at(3).pixel_offset);
    for n in 0..file.len() {
        assert!(convert_tpl(&file[..n], &opt).is_err(), "{n}");
    }
}

#[test]
fn damaged_input_never_panics() {
    let mut rng = Rng(13);
    let data = rng.bytes(GxFormat::Rgb5a3.level_size(16, 16));
    let one = bti(GxFormat::C8, 16, 8, &data[..128], &data);
    let two = tpl(&[
        Some((GxFormat::Rgb5a3, 16, 16, &data, &[])),
        Some((GxFormat::C4, 16, 16, &data[..128], &data[..32])),
    ]);
    for (file, head) in [(&one, 32), (&two, 28 + 48)] {
        for at in 0..head {
            for v in [0, 1, 2, 0x7F, 0x80, 0xFF, rng.next() as u8] {
                let mut f = file.clone();
                f[at] = v;
                let _ = convert_bti(&f, &Options::default());
                let _ = convert_tpl(&f, &Options::flat());
            }
        }
    }
    for _ in 0..300 {
        let junk = rng.bytes(96);
        let _ = Bti::parse(&junk, 7);
        let _ = Tpl::parse(&junk);
    }
    assert!(Bti::parse(&one, usize::MAX).is_err());

    let t = convert(&Bti::parse(&one, 0).unwrap().source, &Options::default()).unwrap();
    let good = t.record.to_bytes();
    assert_eq!(Record::parse(&good), Ok(t.record));
    for n in 0..RECORD_SIZE {
        assert!(Record::parse(&good[..n]).is_err());
    }
    for bit in 0..RECORD_SIZE * 8 {
        let mut b = good;
        b[bit / 8] ^= 1 << (bit % 8);
        // Whatever still parses has a size its pixels can be checked against.
        if let Ok(r) = Record::parse(&b) {
            for l in 0..u32::from(r.levels) {
                let _ = r.decode(&t.pixels, l);
            }
        }
    }
    assert!(t.record.decode(&t.pixels[1..], 0).is_err());
    assert!(t.record.decode(&t.pixels, 1).is_err());
}

#[test]
fn bad_sources_are_errors() {
    let data = [0u8; 64];
    let good = source(GxFormat::I8, 8, 8, &data);
    let opt = Options::default();
    assert!(convert(&good, &opt).is_ok());
    let wrap = Sampler {
        wrap_s: 3,
        ..Sampler::default()
    };
    for bad in [
        Source { width: 0, ..good },
        Source {
            height: 1025,
            ..good
        },
        Source { levels: 0, ..good },
        Source {
            data: &data[..63],
            ..good
        },
        Source {
            sampler: wrap,
            ..good
        },
    ] {
        assert!(convert(&bad, &opt).is_err());
    }
    // More levels than the size has, as some tools write, are ignored.
    let t = convert(&with_mips(source(GxFormat::I8, 2, 2, &data), 200), &opt).unwrap();
    assert_eq!(t.record.levels, 2);
}

#[test]
fn sampler_registers() {
    let data = [0u8; 256];
    let src = Source {
        sampler: Sampler {
            wrap_s: 1,
            wrap_t: 2,
            min_filter: 5,
            mag_filter: 1,
            min_lod: 8,
            max_lod: 16,
            lod_bias: -16,
        },
        levels: 4,
        ..source(GxFormat::I8, 16, 8, &data)
    };
    let t = convert(&src, &force(NvFormat::Ay8)).unwrap();
    let r = t.record.to_bytes();
    let word = |at: usize| u32::from_le_bytes(r[at..at + 4].try_into().unwrap());
    assert_eq!(&r[..8], b"GXBT\x01\x03\0\0");
    assert_eq!(word(12), 0x0343_0129);
    assert_eq!(word(16), 0x0003_0201);
    // Bias -0.5, linear between levels, linear.
    assert_eq!(word(20), 0x0206_0000 | 0x2000 | 0x1F80);
    assert_eq!(word(24), 1 << 30 | 0x100 << 18 | 0x200 << 6);
    assert_eq!((word(28), word(32), word(44)), (0, 0, 0));
}

#[test]
fn converter_is_registered() {
    let mut rng = Rng(14);
    let data = rng.bytes(128);
    let run = |path: &str, file: &[u8]| {
        let mut got = Vec::new();
        convert_file(&Input::new(path, file), &mut |o| {
            got.push(o);
            Ok(())
        })
        .map(|()| got)
    };
    let file = bti(GxFormat::I8, 16, 8, &data, &[]);
    let out = run("a/Thing.BTI", &file).unwrap();
    assert_eq!(out.len(), 2);
    assert_eq!((out[0].path.as_str(), out[0].flags), ("a/Thing.BTI", 0));
    assert_eq!(out[1].path, "a/Thing.BTI/pixels");
    assert_eq!((out[1].kind, out[1].flags), (Kind::TEXTURE, FLAG_GPU));
    let out = run("a/ThingLength.bti", &file).unwrap();
    assert_eq!((out.len(), out[0].flags, out[0].data.len()), (1, 0, 160));
    let file = tpl(&[Some((GxFormat::I8, 16, 8, &data, &[]))]);
    assert_eq!(run("b.tpl", &file).unwrap()[1].flags, FLAG_GPU);
    // Nothing in it, so nothing for the GPU.
    assert_eq!(run("b.tpl", &tpl(&[None])).unwrap().len(), 1);
    assert!(matches!(
        run("b.tpl", b"nope"),
        Err(ConvertError::Bad { .. })
    ));
}

#[test]
fn sets_share_pixels() {
    let mut rng = Rng(15);
    let (a, b) = (rng.bytes(64), rng.bytes(64));
    let copy = a.clone();
    let opt = Options::default();
    let mut set = TextureSet::new();
    let src = source(GxFormat::I8, 8, 8, &a);
    assert_eq!(set.convert(&src, &opt), Ok(0));
    assert_eq!(set.convert(&src, &opt), Ok(0));
    assert_eq!(set.convert(&source(GxFormat::I8, 8, 8, &b), &opt), Ok(1));
    assert_eq!(set.convert(&source(GxFormat::I8, 8, 8, &copy), &opt), Ok(2));
    assert_eq!(set.records_size(), 192);
    let (records, pixels) = set.finish();
    assert_eq!(pixels.len(), 256);
    let at: Vec<u32> = records
        .chunks(RECORD_SIZE)
        .map(|r| Record::parse(r).unwrap().pixel_offset)
        .collect();
    assert_eq!(at, [0, 128, 0]);
}

/// A picture that also moves another: like any other, and right behind it the offsets, in pixels of their own even if they are the same.
#[test]
fn a_texture_for_both_is_stored_twice() {
    let mut rng = Rng(16);
    let grey = rng.bytes(64);
    // Two colors to a block, the first one larger: no holes
    let mut blocks = rng.bytes(GxFormat::Cmpr.level_size(16, 16));
    for b in blocks.chunks_exact_mut(8) {
        b[0] |= 0x80;
        b[2] &= 0x7F;
    }
    let both = Options {
        rule: Some(Rule::Both),
        ..Options::default()
    };
    let mut set = TextureSet::new();
    let greys = source(GxFormat::I8, 8, 8, &grey);
    let colors = source(GxFormat::Cmpr, 16, 16, &blocks);
    assert_eq!(set.convert(&greys, &both), Ok(0));
    assert_eq!(set.convert(&colors, &both), Ok(2));
    assert_eq!(set.convert(&greys, &both), Ok(0));
    assert_eq!(set.convert(&greys, &Options::default()), Ok(4));
    let (records, pixels) = set.finish();
    let r: Vec<_> = records
        .chunks(RECORD_SIZE)
        .map(|r| Record::parse(r).unwrap())
        .collect();
    let uses = |r: &Record| r.flags & (record::OFFSETS | record::BOTH);
    let (picture, offsets) = (record::BOTH, record::OFFSETS);
    assert_eq!(
        r.iter().map(uses).collect::<Vec<_>>(),
        [picture, offsets, picture, offsets, 0]
    );
    assert_eq!(
        [r[1], r[2], r[3]].map(|r| r.format),
        [NvFormat::Ay8, NvFormat::Dxt1, NvFormat::G8b8]
    );
    assert_ne!(r[0].pixel_offset, r[1].pixel_offset);
    assert_eq!(r[0].pixel_offset, r[4].pixel_offset);
    let plain = convert(
        &colors,
        &Options {
            rule: Some(Rule::Offsets),
            ..both
        },
    )
    .unwrap();
    let texels = |r: &Record| {
        let from = r.pixel_offset as usize;
        nv::decode_level(r.format, &pixels[from..from + 512], 16, 16, false)
    };
    let green_blue = |t: Vec<Rgba>| t.iter().map(|p| [p[1], p[2]]).collect::<Vec<_>>();
    let whole = nv::decode_level(NvFormat::A8r8g8b8, &plain.pixels, 16, 16, false);
    assert!(whole.iter().all(|p| p[3] == 255));
    assert_eq!(green_blue(texels(&r[3])), green_blue(whole));
    // Every material changes 16 bits in one way. In 32 bits, which a picture with holes needs, one of three has to go
    let one_way = |r: &Record| r.flags & record::ONE_WAY != 0;
    assert_eq!(
        r.iter().map(one_way).collect::<Vec<_>>(),
        [false, true, false, true, false]
    );
    for b in blocks.chunks_exact_mut(8) {
        (b[0], b[2], b[7]) = (b[0] & 0x7F, b[2] | 0x80, 0xFF);
    }
    let holes = source(GxFormat::Cmpr, 16, 16, &blocks);
    let rule = Some(Rule::OnlyOffsets);
    let holes = convert(&holes, &Options { rule, ..both }).unwrap().record;
    assert_eq!((holes.format, one_way(&holes)), (NvFormat::A8r8g8b8, false));
    let mut wrong = holes.to_bytes();
    wrong[9] |= 4;
    assert!(Record::parse(&wrong).is_err());
}

#[test]
fn tally_has_counts_only() {
    let data = [7u8; 64];
    let mut tally = Tally::default();
    let t = convert(&source(GxFormat::I8, 8, 8, &data), &exact()).unwrap();
    tally.add(&t);
    tally.add(&t);
    let line = tally.0[&(GxFormat::I8, NvFormat::Ay8)];
    assert_eq!(
        (line.count, line.bytes_before, line.bytes_after),
        (2, 128, 256)
    );
    assert!(tally.to_string().contains("99.99"));
}

#[test]
fn lod_bias_matches_floating_point() {
    for v in [
        0.0f32,
        -0.0,
        0.03,
        0.04,
        -0.04,
        1.5,
        -1.5,
        3.99,
        4.0,
        -4.0,
        100.0,
        -1e30,
        1e-30,
        f32::INFINITY,
        f32::NAN,
    ] {
        let mut file = tpl(&[Some((GxFormat::I8, 8, 4, &[0; 32], &[]))]);
        file[20 + 28..20 + 32].copy_from_slice(&v.to_bits().to_be_bytes());
        let got = Tpl::parse(&file).unwrap().0[0]
            .unwrap()
            .source
            .sampler
            .lod_bias;
        let want = ((v * 32.0) as i32).clamp(-128, 127);
        assert_eq!(i32::from(got), want, "{v}");
    }
}

/// The same bytes on every system. If a change here is meant, everyone's packs change: say so in the commit.
#[test]
fn golden() {
    let mut rng = Rng(2024);
    let colors = rng.bytes(512);
    let mut all = Vec::new();
    for (w, h) in [(64u32, 64u32), (32, 8), (50, 30)] {
        for f in GxFormat::ALL {
            let data = if f.has_palette() || f == GxFormat::Cmpr {
                rng.bytes(f.level_size(w, h) * 2)
            } else {
                gx_write(f, w, h, |x, y| {
                    let p = smooth(x, y, w, h);
                    [p[0], p[1], p[2], if x > y { 255 } else { (x * 9) as u8 }]
                })
            };
            let src = Source {
                palette: Some((PaletteFormat::Rgb5a3, &colors)),
                ..source(f, w, h, &data)
            };
            for opt in [
                Options::default(),
                Options::flat(),
                Options {
                    make_mips: true,
                    drop_top: 1,
                    ..Options::default()
                },
                force(NvFormat::Dxt1),
                force(NvFormat::Dxt5),
                force(NvFormat::A4r4g4b4),
            ] {
                let t = convert(&src, &opt).unwrap();
                all.extend(t.record.to_bytes());
                all.extend(&t.pixels);
                all.extend(format!("{:?}", t.score).bytes());
            }
        }
    }
    assert_eq!(hex(&sha1(&all)), "36e9270c13f94cd142e28eb440b6194b3a40501d");
}

/// `cargo test --release -- --ignored --nocapture tex_speed`
#[test]
#[ignore = "prints speeds"]
fn tex_speed() {
    let (w, h) = (512, 512);
    let mut rng = Rng(1);
    let colors = rng.bytes(512);
    println!("from     picture  to         source MB/s  texels M/s");
    for f in GxFormat::ALL {
        for noisy in [false, true] {
            let data = if f == GxFormat::Cmpr || f.has_palette() {
                if !noisy {
                    continue;
                }
                rng.bytes(f.level_size(w, h))
            } else {
                gx_write(f, w, h, |x, y| {
                    let mut p = smooth(x, y, w, h);
                    let n = if noisy { 255 } else { 15 };
                    let j = Rng((x + y * w + 1).wrapping_mul(2_654_435_761)).next();
                    for (c, v) in p.iter_mut().enumerate() {
                        *v = v.wrapping_add((j >> (c * 8)) as u8 & n);
                    }
                    p
                })
            };
            let src = Source {
                palette: Some((PaletteFormat::Rgb5a3, &colors)),
                ..source(f, w, h, &data)
            };
            let start = std::time::Instant::now();
            let mut to = NvFormat::Dxt1;
            let runs = 10;
            for _ in 0..runs {
                to = convert(&src, &Options::default()).unwrap().record.format;
            }
            let s = start.elapsed().as_secs_f64() / f64::from(runs);
            println!(
                "{:<8} {:<8} {:<10} {:>11.0} {:>11.0}",
                f.name(),
                if noisy { "noise" } else { "smooth" },
                to.name(),
                data.len() as f64 / s / 1e6,
                f64::from(w * h) / s / 1e6
            );
        }
    }
}
