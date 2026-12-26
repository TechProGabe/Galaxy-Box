//! Whole files through the converters, with the made-up sound of the fixture packs.

use super::*;
use crate::conv::bcsv::tests::Random;
use crate::conv::yaz0::tests::{compress_yay0, compress_yaz0};
use crate::conv::{convert, Companions};
use adpcm::SAMPLES;
use fit::{Fit, Sound};

#[allow(dead_code)]
#[path = "../../../../../tests/fixtures/gen/src/wii/sound.rs"]
pub(crate) mod made;

const STREAM: &str = "AudioRes/Stream/Made.ast";

fn run(path: &str, data: &[u8], companion: Option<&[u8]>) -> Result<Vec<u8>, String> {
    let mut out = None;
    let input = Input::new(path, data).with(companion);
    convert(&input, &mut |o| {
        assert_eq!(o.path, path);
        assert!(out.replace(o.data).is_none());
        Ok(())
    })
    .map_err(|e| e.to_string())?;
    Ok(out.expect("one output"))
}

fn short(archive: &[u8]) -> Vec<u8> {
    (Waves.needs().unwrap().shorten)(archive).unwrap()
}

fn le32(data: &[u8], at: usize) -> usize {
    u32::from_le_bytes(data[at..at + 4].try_into().unwrap()) as usize
}

fn le16(data: &[u8], at: usize) -> usize {
    usize::from(u16::from_le_bytes(data[at..at + 2].try_into().unwrap()))
}

fn float(data: &[u8], at: usize) -> f32 {
    f32::from_bits(le32(data, at) as u32)
}

/// Where a command's first offset points, after the archive is converted.
fn find(archive: &[u8], tag: &[u8; 4], word: usize) -> usize {
    let reversed: Vec<u8> = tag.iter().rev().copied().collect();
    let at = archive[..256].windows(4).position(|w| w == reversed);
    le32(archive, at.unwrap() + 4 + word * 4)
}

/// Decibels of the sound over the error.
fn quality(sound: &[i16], decoded: &[i16]) -> f64 {
    let square = |n: f64| n * n;
    let signal: f64 = sound.iter().map(|s| square(f64::from(*s))).sum();
    let error = |(a, b): (&i16, &i16)| square(f64::from(*a) - f64::from(*b));
    let error: f64 = sound.iter().zip(decoded).map(error).sum();
    10.0 * (signal / error.max(1.0)).log10()
}

/// What the converted wave tables say, read as the game's `JASWSParser` does.
struct Entry {
    file: String,
    id: usize,
    at: usize,
}

fn entries(archive: &[u8]) -> Vec<Entry> {
    let base = find(archive, b"ws  ", 1);
    let word = |at: usize| le32(archive, base + at);
    let (files, groups) = (word(0x10), word(0x14));
    let mut out = Vec::new();
    for g in 0..word(groups + 8) {
        let ids = word(word(groups + 12 + g * 4) + 12);
        let file = word(files + 8 + g * 4);
        let name = &archive[base + file..][..0x70];
        let name = name.split(|b| *b == 0).next().unwrap();
        for w in 0..word(ids + 4) {
            out.push(Entry {
                file: String::from_utf8(name.to_vec()).unwrap(),
                id: word(word(ids + 8 + w * 4)) & 0xFFFF,
                at: base + word(file + 0x74 + w * 4),
            });
        }
    }
    out
}

#[test]
fn archive_and_wave_files_agree() {
    let (archive, files) = made::archive(STREAM);
    let (out, short) = (
        run("audiores/smr.szs", &archive, None).unwrap(),
        short(&archive),
    );
    let converted: Vec<(String, Vec<u8>)> = files
        .iter()
        .map(|(name, data)| {
            let path = format!("audiores/waves/{name}").to_lowercase();
            (name.to_string(), run(&path, data, Some(&short)).unwrap())
        })
        .collect();
    let sources: Vec<(u16, made::Wave)> = made::waves().into_iter().flat_map(|g| g.1).collect();
    let entries = entries(&out);
    assert_eq!(entries.len(), sources.len());
    let (mut used, mut exact) = (0, 0);
    for e in &entries {
        let source = &sources.iter().find(|s| usize::from(s.0) == e.id).unwrap().1;
        let file = &converted.iter().find(|f| f.0 == e.file).unwrap().1;
        let (at, size) = (le32(&out, e.at + 8), le32(&out, e.at + 12));
        let (start, end) = (le32(&out, e.at + 0x14), le32(&out, e.at + 0x18));
        let count = le32(&out, e.at + 0x1C);
        assert_eq!((out[e.at + 1], out[e.at + 2]), (0, source.key));
        assert_eq!((at % 36, size % 36, count), (0, 0, size / 36 * 64));
        used += size;
        let decoded = adpcm::decode(&file[at..at + size]);
        let stretch = f64::from(float(&out, e.at + 4) / source.rate);
        assert!((le16(&out, e.at + 0x20) as f64 / 32768.0 - (stretch - 1.0)).abs() < 1e-4);
        match source.looped {
            None => {
                let padding = le16(&out, e.at + 0x22);
                assert_eq!((start, end, stretch), (0, 0, 1.0));
                assert_eq!(count - padding, source.samples.len());
                // Two bits a sample lose a lot already; that isn't the converter's doing.
                let mut original = source.samples.clone();
                if source.format == 1 {
                    let data = made::afc(&original, true, 0).0;
                    original.clear();
                    afc::Format::Afc2.decode(&data, 0, 3000, &mut [0; 2], &mut original);
                }
                let db = quality(&original, &decoded);
                assert!(db > 14.0, "wave {}: {db:.1} dB", e.id);
            }
            Some((from, to)) => {
                assert_eq!((start % 64, end, le16(&out, e.at + 0x22)), (0, count, 0));
                assert!(end - start >= 256 && le32(&out, e.at + 0x10) != 0);
                // A whole number of the old loops, played at the new rate.
                let copies = (end - start) as f64 / stretch / (to - from) as f64;
                assert!((copies - copies.round()).abs() < 1e-3, "{copies} copies");
                if stretch == 1.0 {
                    let around = |i: usize| {
                        if i < to {
                            i
                        } else {
                            from + (i - from) % (to - from)
                        }
                    };
                    let wanted: Vec<i16> = (0..count).map(|i| source.samples[around(i)]).collect();
                    let db = quality(&wanted, &decoded);
                    assert!(db > 25.0, "wave {}: {db:.1} dB", e.id);
                    exact += 1;
                }
            }
        }
    }
    let total: usize = converted.iter().map(|f| f.1.len()).sum();
    assert_eq!(exact, 1, "the loop that lies on blocks");
    assert_eq!(used, total, "gaps, or waves on top of each other");
}

/// The wave files' order in the archive, and what else is in it, must not matter: only what the tables say.
#[test]
fn a_changed_archive_changes_the_waves() {
    let (archive, files) = made::archive(STREAM);
    let path = "audiores/waves/made1_0.aw";
    let before = run(path, &files[0].1, Some(&short(&archive))).unwrap();
    // Wave 0's loop ends 100 samples earlier.
    let at = archive
        .windows(4)
        .position(|w| w == 5200u32.to_be_bytes())
        .unwrap();
    let mut changed = archive.clone();
    changed[at..at + 4].copy_from_slice(&5100u32.to_be_bytes());
    let after = run(path, &files[0].1, Some(&short(&changed))).unwrap();
    assert_ne!(before, after);
}

#[test]
fn a_missing_or_damaged_archive_names_both_files() {
    let (archive, files) = made::archive(STREAM);
    let path = "audiores/waves/made1_0.aw";
    let mut reads = 0;
    let mut ask = |path: &str, data: Result<Option<Vec<u8>>, String>| {
        let mut companions = Companions::default();
        let mut read = |_: &str| {
            reads += 1;
            data.clone()
        };
        let first = companions.of(path, &mut read);
        assert_eq!(first, companions.of(path, &mut read));
        first.map_err(|e| e.to_string())
    };
    let both = "audiores/waves/made1_0.aw: aw: needs audiores/smr.szs, which";
    let error = |r: Result<Option<std::sync::Arc<[u8]>>, String>| r.unwrap_err();
    assert_eq!(error(ask(path, Ok(None))), format!("{both} isn't there"));
    assert_eq!(
        error(ask(path, Err("no".into()))),
        format!("{both} can't be read: no")
    );
    let damaged = error(ask(path, Ok(Some(archive[..1000].to_vec()))));
    assert!(
        damaged.starts_with(&format!("{both} is damaged: ")),
        "{damaged}"
    );
    assert!(ask(path, Ok(Some(archive.clone()))).unwrap().is_some());
    // Compressed, as on the disc.
    let packed = crate::conv::yaz0::tests::compress_yaz0(&archive);
    assert_eq!(
        ask(path, Ok(Some(packed))).unwrap().as_deref(),
        Some(&short(&archive)[..])
    );
    assert_eq!(reads, 5, "each is read once, failed or not");
    let mut companions = Companions::default();
    let none = companions.of("a/b.ast", &mut |_| panic!("needs nothing"));
    assert_eq!(none, Ok(None));

    let e = run(path, &files[0].1, None).unwrap_err();
    assert!(
        e.contains(path) && e.contains("needs audiores/smr.szs"),
        "{e}"
    );
    let e = run(path, &files[0].1[..100], Some(&short(&archive))).unwrap_err();
    assert!(e.contains(path) && e.contains("past the end"), "{e}");
    // A file that no table names.
    assert_eq!(
        run("a/other.aw", b"abc", Some(&short(&archive))),
        Ok(vec![])
    );
}

#[test]
fn the_archives_tables_are_little_endian() {
    let (archive, _) = made::archive(STREAM);
    let out = run("audiores/smr.szs", &archive, None).unwrap();
    assert_eq!(out.len(), archive.len());
    assert_eq!(le32(&out, 0), u32::from_be_bytes(*b"AA_<") as usize);

    // `JASBNKParser`: the first of the chunk's sizes leads to LIST, whose third entry is the drum set.
    let bank = find(&out, b"bnk ", 1);
    let number = |tag: &[u8; 4]| u32::from_be_bytes(*tag) as usize;
    assert_eq!(
        (le32(&out, bank), le32(&out, bank + 12)),
        (number(b"IBNK"), 1)
    );
    let mut at = bank + 0x20;
    while le32(&out, at) != number(b"LIST") {
        if le32(&out, at) == number(b"ENVT") {
            assert_eq!((le16(&out, at + 10), le16(&out, at + 12)), (5, 0x7FFF));
        }
        at = (at + 11 + le32(&out, at + 4)) & !3;
    }
    let instrument = bank + le32(&out, at + 12);
    assert_eq!(le32(&out, instrument), number(b"Inst"));
    // Behind one oscillator, one effect and the count: the first region's highest key and its wave.
    assert_eq!(le32(&out, instrument + 24) >> 24, 71);
    assert_eq!(
        (out[instrument + 32], le32(&out, instrument + 36)),
        (127, 0)
    );
    let drums = bank + le32(&out, at + 20);
    let first = bank + le32(&out, drums + 8 + 36 * 4);
    assert_eq!(
        (
            float(&out, first + 4),
            out[first + 12],
            le16(&out, first + 14)
        ),
        (0.8, 64, 1000)
    );

    let table = find(&out, b"bst ", 0);
    assert_eq!(le32(&out, table), number(b"BST "));
    let section = |n: usize| table + le32(&out, table + 20 + n * 4);
    let group = table + le32(&out, section(2) + 4);
    let item = le32(&out, group + 8);
    assert_eq!(item >> 24, 0x70);
    let item = table + (item & 0xFF_FFFF);
    assert_eq!(le16(&out, item + 2), 0b1110);
    let path = table + le32(&out, item + 4);
    assert!(out[path..].starts_with(STREAM.as_bytes()));

    let names = find(&out, b"bstn", 0);
    let group = names + le32(&out, names + le32(&out, names + 20) + 8);
    let second = names + le32(&out, group + 12);
    assert!(out[second..].starts_with(made::EFFECTS[1].as_bytes()));

    // Effects: tables swapped, sequences not.
    let effects = find(&out, b"bsc ", 0);
    let same = archive
        .windows(4)
        .position(|w| w == [0x53, 0x43, 0, 1])
        .unwrap();
    assert_eq!((same, le16(&out, effects + 2)), (effects, 1));
    let sequence = le32(&out, le32(&out, effects + 8) + effects + 4);
    assert_eq!(sequence, 24);
    assert_eq!(out[effects + 24..][..16], archive[effects + 24..][..16]);
    let music = find(&out, b"bms ", 1);
    assert_eq!(
        out[music..][..made::sequence(false).len()],
        made::sequence(false)
    );
}

#[test]
fn a_bank_that_is_longer_than_it_says() {
    let (archive, _) = made::archive(STREAM);
    let be32 = |at: usize| u32::from_be_bytes(archive[at..at + 4].try_into().unwrap()) as usize;
    let out = run("audiores/smr.szs", &archive, None).unwrap();
    let first = find(&out, b"bnk ", 1);
    // The next command is of the same kind: a tag and two words.
    let bank = find(&out, b"bnk ", 4);
    let list = archive[bank..].windows(4).position(|w| w == b"LIST");
    let list = bank + list.unwrap();
    let end = list + 8 + be32(list + 4) - bank;
    assert_eq!((be32(bank + 4), le32(&out, bank + 4)), (end - 4, end));
    // The other one's size is right, with what fills it up to the next one.
    assert_eq!(le32(&out, first + 4), be32(first + 4));

    // More than there is room for, up to the next thing.
    let mut bad = archive.clone();
    let size = be32(list + 4) as u32 + 32;
    bad[list + 4..list + 8].copy_from_slice(&size.to_be_bytes());
    let error = run("audiores/smr.szs", &bad, None).unwrap_err();
    assert!(error.contains("the bank at"), "{error}");
}

#[test]
fn small_files() {
    let phrases = run("a.bme", &made::phrases(), None).unwrap();
    assert_eq!([0, 4, 8].map(|at| le32(&phrases, at)), [2, 12, 17]);
    assert_eq!(phrases[12..], made::phrases()[12..]);
    let names = run("a.bmt", &made::phrase_names(), None).unwrap();
    assert_eq!((le16(&names, 16), names[13]), (300, 100));
    assert!(names[le32(&names, 32)..].starts_with(b"ME_MADE_B\0"));
    let chords = run("a.cit", &made::chords(), None).unwrap();
    assert_eq!(
        (&chords[4..8], le16(&chords, 12), le16(&chords, 14)),
        (&b"CITS"[..], 2, 1)
    );
    assert_eq!(chords[le32(&chords, le32(&chords, 24) + 4) + 11], 11);
    let notes = run("a.brs", &made::remixes(), None).unwrap();
    let swapped = made::remixes()
        .chunks(4)
        .flat_map(|w| [w[3], w[2], w[1], w[0]])
        .collect::<Vec<_>>();
    assert_eq!(notes, swapped);
    let table = run("a.bct", &made::speaker_table(), None).unwrap();
    assert_eq!(
        (le16(&table, 24), table[27], le16(&table, 28)),
        (1, 100, 10)
    );
    let waves = run("a.csw", &made::speaker_waves(), None).unwrap();
    let first = le32(&waves, 8);
    let source = made::tone(600, 60, 600, 25000);
    assert_eq!(le32(&waves, first), 1200);
    assert_eq!(le16(&waves, first + 12 + 7 * 2) as u16 as i16, source[7]);
    let sequence = made::sequence(true);
    assert_eq!(run("a.bms", &sequence, None).unwrap(), sequence);
    let on_the_disc = "audiores/seqs/jaiseq.arc/smg_made.szs";
    assert_eq!(run(on_the_disc, &sequence, None).unwrap(), sequence);
    assert!(run("audiores/made.szs", &sequence, None).is_err());
    // Packed inside an archive it stays so, and only there.
    let packed = compress_yaz0(&sequence);
    assert_eq!(run(on_the_disc, &packed, None).unwrap(), sequence);
    let mut out = Vec::new();
    let archive = Input::new("audiores/seqs/jaiseq.arc", b"");
    let mut inside = |data: &[u8]| {
        convert(&archive.nested(on_the_disc, data)?, &mut |o| {
            out.push(o);
            Ok(())
        })
    };
    inside(&packed).unwrap();
    inside(&compress_yay0(&sequence)).unwrap(); // the console can't unpack this one
    assert!(inside(&packed[..packed.len() - 1]).is_err());
    assert_eq!((&out[0].data, &out[1].data), (&packed, &sequence));
    assert_eq!(out[0].kind, Kind::SEQUENCE);
}

/// Samples of one channel in the order the game's ring gets them: every block, then again from the loop's start.
fn play(stream: &[u8], channel: usize, count: usize) -> Vec<i16> {
    let channels = le16(stream, 0xC);
    let stride = (0x20 + 0x2760 * channels).next_multiple_of(2048);
    let blocks = le32(stream, 4) / stride;
    let (mut out, mut block) = (Vec::new(), 0);
    while out.len() < count {
        let at = 2048 + block * stride;
        assert_eq!(&stream[at..at + 4], b"BLCK");
        out.extend(adpcm::decode(
            &stream[at + 0x20 + channel * 0x2760..][..0x2760],
        ));
        block += 1;
        if block == blocks {
            if le16(stream, 0xE) == 0 {
                break;
            }
            block = le32(stream, 0x18) / 17_920;
        }
    }
    out.truncate(count);
    out
}

#[test]
fn streams() {
    let source = made::made_stream();
    let out = run("a.ast", &source, None).unwrap();
    assert_eq!(&out[..4], b"STRM");
    assert_eq!([8, 0xA, 0xC].map(|at| le16(&out, at)), [0, 4, 2]);
    let (samples, start, end) = (le32(&out, 0x14), le32(&out, 0x18), le32(&out, 0x1C));
    assert_eq!((samples % 17_920, start % 17_920, end), (0, 0, samples));
    assert_eq!(le32(&out, 0x20), 0x2760);
    assert_eq!(out.len(), 2048 + samples / 17_920 * 20_480);
    let rate = float(&out, 0x24);
    assert!(
        (rate / 32000.0 - (samples - start) as f32 / 30_000.0 / 2.0).abs() < 1e-3
            || rate >= 32000.0
    );
    assert_eq!(le32(&out, 0x10), rate.round() as usize);
    assert_ne!(play(&out, 0, 1000), play(&out, 1, 1000));

    // Without a loop, 16-bit: the same samples, then silence.
    let sound = made::tone(30_000, 200, 30_000, 20000);
    let out = run(
        "a.ast",
        &made::stream(std::slice::from_ref(&sound), 1, 44100, None),
        None,
    )
    .unwrap();
    assert_eq!((le16(&out, 0xE), le32(&out, 0x1C)), (0, 30_016));
    assert_eq!((le32(&out, 0x10), le32(&out, 0x14)), (44100, 35_840));
    let played = play(&out, 0, usize::MAX);
    let db = quality(&sound, &played);
    assert!(db > 35.0, "{db:.1} dB");
    assert!(played[30_100..].iter().all(|s| s.abs() < 8));
    // The last block may be cut short by what fills it up.
    let whole = made::stream(
        &[made::tone(5040 * 2 - 9, 100, 10_000, 9000)],
        1,
        32000,
        None,
    );
    assert!(run("a.ast", &whole[..whole.len() - 14], None).is_ok());
    let e = run("a.ast", &whole[..whole.len() - 64], None).unwrap_err();
    assert!(e.starts_with("a.ast: ast: the block at"), "{e}");
}

/// The biggest change of slope in a stretch of samples: a click is a corner that the sound itself doesn't have.
fn sharpest(samples: &[f64]) -> f64 {
    let bends = samples.windows(3).map(|w| (w[0] - 2.0 * w[1] + w[2]).abs());
    bends.fold(0.0, f64::max)
}

/// No click where a loop starts over.
///
/// Each sound is known as a formula, so what the chip should give is known at every place, over any number of loops.
/// The chip's samples minus that is the error. It is there all the time, as the noise of 4-bit samples. A jump that
/// doesn't fit would add to it right where it happens. The limits, for the 32 samples around each jump:
///
/// - The error's biggest corner is no bigger than the biggest one elsewhere in the same loop, plus 1/1024 of full scale
///   (-60 dB, below what a listener hears over a sound that is itself 10 dB below full scale or louder).
/// - Its power is at most 6 dB over that of the noisiest 32 samples elsewhere, plus the same floor.
#[test]
fn no_click_over_many_loops() {
    const FLOOR: f64 = 32.0;
    let (mut checked, mut worst) = (0, 0.0f64);
    // Start and length of the loop, periods in it, and the length of a block of the result.
    let cases = [
        (1200, 4000, 40, 64),
        (64, 2048, 8, 64),
        (17, 73, 1, 64),
        (1, 100, 3, 64),
        (999, 1001, 7, 64),
        (5000, 12_345, 100, 64),
        (3, 256, 2, 64),
        (0, 31, 1, 64),
        (10_000, 30_000, 300, 17_920),
        (100, 20_001, 90, 17_920),
        (0, 17_920, 64, 17_920),
    ];
    for (start, length, periods, unit) in cases {
        let mut source = made::tone(start + length, periods, length as u32, 20000);
        let formula = source.clone();
        // Something else before the loop, so that a trace of it after the jump shows.
        source[..start].copy_from_slice(&made::hit(start + 8000, 28_000)[..start]);
        let shortest = if unit == 64 { 256 } else { unit };
        let looped = Some((start, start + length));
        let fit = Fit::new(start + length, looped, unit, shortest, 1 << 24).unwrap();
        let sound = Sound {
            samples: &source,
            loop_start: Some(start),
            fit,
        };
        let data = sound.encode();
        let decoded = adpcm::decode(&data);
        assert_eq!(decoded.len(), fit.samples);
        let loop_start = fit.loop_start.unwrap();
        let size = fit.samples - loop_start;
        // From the loop on. Exact: the same formula at the places the new samples stand for.
        let ideal = |n: usize| {
            let place = n as f64 * fit.from as f64 / fit.to as f64;
            let whole = place.floor() as usize;
            let part = place - place.floor();
            let at = |i: isize| {
                let turn = (whole as isize + i).rem_euclid(length as isize) as usize;
                f64::from(formula[turn])
            };
            if part == 0.0 {
                return at(0);
            }
            // The formula has whole-number steps; between two of them, a cubic through four is far below the noise.
            let [a, b, c, d] = [at(-1), at(0), at(1), at(2)];
            let slope = (c - a) / 2.0;
            let next = (d - b) / 2.0;
            b + part
                * (slope
                    + part
                        * (3.0 * (c - b) - 2.0 * slope - next
                            + part * (2.0 * (b - c) + slope + next)))
        };
        // Ten times round, as the chip goes: at the end it starts over at the block of the loop's start.
        let rounds = 10;
        let total = fit.samples + size * rounds;
        let error: Vec<f64> = (0..total)
            .map(|n| {
                let at = if n < fit.samples {
                    n
                } else {
                    loop_start + (n - loop_start) % size
                };
                f64::from(decoded[at]) - ideal(n)
            })
            .collect();
        let power = |e: &[f64]| (e.iter().map(|x| x * x).sum::<f64>() / e.len() as f64).sqrt();
        let first = loop_start + size;
        // The loop between the seams, as measure.
        let inside = &error[loop_start + 16..first - 16];
        let (corner, noise) = (
            sharpest(inside),
            inside.chunks(32).map(power).fold(0.0, f64::max),
        );
        for round in 0..rounds {
            let seam = first + round * size;
            let around = &error[seam - 16..seam + 16];
            let (c, p) = (sharpest(around), power(around));
            let what = format!("loop {start}+{length}, round {round}");
            assert!(
                c <= corner + FLOOR,
                "{what}: corner {c:.0} against {corner:.0}"
            );
            assert!(
                p <= noise * 2.0 + FLOOR,
                "{what}: error {p:.0} against {noise:.0}"
            );
            checked += 1;
            worst = worst.max(p / noise);
        }
        // The pitch: periods a second before and after.
        let rate = f64::from(fit.rate(32000.0));
        let copies = fit.from / length;
        let (before, after) = (
            32000.0 * f64::from(periods) / length as f64,
            rate * f64::from(periods) * copies as f64 / size as f64,
        );
        let cents = 1200.0 * (after / before).log2();
        assert!(cents.abs() < 0.001, "{cents} cents off");
    }
    assert_eq!(checked, 110);
    println!("error at a jump: at most {worst:.2} of the most elsewhere");
}

/// The test above has to fail for what it is there to find.
#[test]
fn a_loop_cut_to_blocks_would_click() {
    let source = made::tone(5200, 40, 4000, 20000);
    let bend = |a: usize, b: usize| {
        let around: Vec<f64> = [source[b - 2], source[b - 1], source[a], source[a + 1]]
            .map(f64::from)
            .into();
        sharpest(&around)
    };
    // The end moved to the next border, as if nothing had to be done about it.
    assert!(bend(1216, 5184) > 8.0 * bend(1200, 5200));
}

#[test]
fn every_loop_fits_somehow() {
    let mut random = Random(7);
    for n in 0..20_000 {
        let length = 1 + if n < 600 {
            n
        } else {
            random.next(300_000) as usize
        };
        let start = random.next(50_000) as usize;
        for (unit, shortest) in [(64, 256), (17_920, 17_920)] {
            let fit = Fit::new(0, Some((start, start + length)), unit, shortest, 1 << 24).unwrap();
            let s = fit.loop_start.unwrap();
            assert_eq!(
                (s % unit, fit.samples % unit, fit.samples - s),
                (0, 0, fit.to)
            );
            assert!(fit.from % length == 0 && fit.to >= shortest && fit.to >= fit.from);
            assert!(fit.to * 3 <= fit.from * 4 && fit.rate(48000.0) <= 64000.0);
        }
    }
    let new = |count, looped| Fit::new(count, looped, 64, 256, 1 << 24);
    assert!(new(0, Some((5, 5))).is_err() && new(0, Some((9, 5))).is_err());
    assert!(new((1 << 24) + 1, None).is_err() && new(0, Some((0, 1 << 25))).is_err());
    assert_eq!(new(0, None).unwrap().samples, 64);
}

/// Long sounds are encoded by several threads, which must not show.
#[test]
fn threads_change_nothing() {
    let source = made::tone(700_000, 333, 1000, 20_000);
    for looped in [None, Some((777, 700_000 - 5))] {
        let fit = Fit::new(source.len(), looped, 64, 256, 1 << 24).unwrap();
        let samples = &source[..looped.map_or(source.len(), |l| l.1)];
        let sound = Sound {
            samples,
            loop_start: looped.map(|l| l.0),
            fit,
        };
        let mut block = [0; SAMPLES];
        for (i, b) in sound.encode().chunks_exact(36).enumerate() {
            sound.render(i * SAMPLES, &mut block);
            assert!(b == adpcm::encode_block(&block), "block {i}");
        }
    }
}

/// How well the encoder does for kinds of sound. `cargo test -- --nocapture quality` shows the numbers.
#[test]
fn quality_by_kind_of_sound() {
    let count = 32_000;
    let mut random = Random(3);
    let noise: Vec<i16> = (0..count)
        .map(|_| (random.next(40_000) as i32 - 20_000) as i16)
        .collect();
    // Noise through a simple filter that takes the highs away: like wind, or a cymbal far off.
    let mut held = 0i32;
    let soft: Vec<i16> = noise
        .iter()
        .map(|s| {
            held += (i32::from(*s) - held) / 8;
            (held * 2) as i16
        })
        .collect();
    let add = |parts: &[Vec<i16>]| -> Vec<i16> {
        let sum = |i: usize| parts.iter().map(|p| i32::from(p[i])).sum::<i32>();
        (0..count)
            .map(|i| (sum(i) / parts.len() as i32) as i16)
            .collect()
    };
    let tone = |hertz| made::tone(count, hertz, 32_000, 28_000);
    let kinds = [
        ("low tone, 110 Hz", tone(110), 45.0),
        ("tone, 440 Hz", tone(440), 40.0),
        ("high tone, 3520 Hz", tone(3520), 18.0),
        (
            "chord of four",
            add(&[tone(220), tone(277), tone(330), tone(880)]),
            38.0,
        ),
        (
            "chord and soft noise",
            add(&[tone(220), tone(330), soft.clone()]),
            25.0,
        ),
        ("soft noise", soft, 18.0),
        ("hard hit", made::hit(count, 28_000), 13.0),
        ("white noise", noise, 13.0),
    ];
    for (name, sound, least) in kinds {
        let blocks = sound.chunks_exact(SAMPLES);
        let data: Vec<u8> = blocks
            .flat_map(|b| adpcm::encode_block(b.try_into().unwrap()))
            .collect();
        let db = quality(&sound, &adpcm::decode(&data));
        println!("{name}: {db:.1} dB");
        assert!(db > least, "{name}: {db:.1} dB, expected {least}");
    }
}

/// Damage of any kind gives a message with the file's name, or a file that can be read, but never a panic.
#[test]
fn damaged_files_are_errors() {
    let (archive, files) = made::archive(STREAM);
    let good = short(&archive);
    let list = [
        ("audiores/smr.szs", archive.clone()),
        ("a/made1_0.aw", files[0].1.clone()),
        (
            "a/b.ast",
            made::stream(&[made::hit(3000, 9000)], 0, 32000, Some((100, 2900))),
        ),
        ("a/b.bme", made::phrases()),
        ("a/b.bmt", made::phrase_names()),
        ("a/b.cit", made::chords()),
        ("a/b.brs", made::remixes()),
        ("a/b.bct", made::speaker_table()),
        ("a/b.csw", made::speaker_waves()),
    ];
    let mut random = Random(0xBAD);
    let mut failed = 0;
    for (path, data) in &list {
        let mut check = |data: &[u8]| {
            if let Err(e) = run(path, data, Some(&good)) {
                assert!(e.starts_with(path), "{e}");
                failed += 1;
            }
        };
        for _ in 0..60 {
            check(&data[..random.next(data.len() as u32) as usize]);
        }
        for _ in 0..400 {
            let mut data = data.clone();
            for _ in 0..1 + random.next(3) {
                // Mostly near the start, where the tables are.
                let end = if random.next(2) == 0 {
                    data.len()
                } else {
                    data.len().min(256)
                };
                let at = random.next(end as u32) as usize;
                data[at] = [0, 1, 0x7F, 0xFF, random.next(256) as u8][random.next(5) as usize];
            }
            check(&data);
        }
    }
    assert!(failed > 500, "{failed}");
    // The tables themselves too: a change there gives another layout or a message.
    let mut read = 0;
    for _ in 0..1500 {
        let mut data = archive.clone();
        let at = 256 + random.next(archive.len() as u32 - 256) as usize;
        data[at] = random.next(256) as u8;
        if let Ok(short) = (Waves.needs().unwrap().shorten)(&data) {
            let _ = run("a/made1_0.aw", &files[0].1, Some(&short));
            read += 1;
        }
    }
    assert!(read > 100);
}
