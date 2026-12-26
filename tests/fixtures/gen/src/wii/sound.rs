//! Sound: an archive with wave tables, a bank and sound tables, the wave files that go with it, sequences, streams and
//! the small tables. All samples are calculated here.
//!
//! Uses nothing of the modules around it, because the tests of the converters and of the web page include this file too.

/// A big-endian file.
#[derive(Clone, Default)]
struct File(Vec<u8>);

impl File {
    fn words(&mut self, v: &[u32]) -> &mut Self {
        v.iter().for_each(|v| self.0.extend(v.to_be_bytes()));
        self
    }
    fn halves(&mut self, v: &[u16]) -> &mut Self {
        v.iter().for_each(|v| self.0.extend(v.to_be_bytes()));
        self
    }
    fn floats(&mut self, v: &[f32]) -> &mut Self {
        v.iter().for_each(|v| self.0.extend(v.to_be_bytes()));
        self
    }
    fn bytes(&mut self, v: &[u8]) -> &mut Self {
        self.0.extend(v);
        self
    }
    fn align(&mut self, to: usize) -> &mut Self {
        self.0.resize(self.0.len().next_multiple_of(to), 0);
        self
    }
    fn set(&mut self, at: usize, v: u32) {
        self.0[at..at + 4].copy_from_slice(&v.to_be_bytes());
    }
    fn at(&self) -> u32 {
        self.0.len() as u32
    }
    /// Texts, and the place of each in the words that start at `table`.
    fn texts(&mut self, table: usize, texts: &[&str]) {
        for (i, t) in texts.iter().enumerate() {
            self.set(table + i * 4, self.at());
            self.bytes(t.as_bytes()).bytes(&[0]);
        }
        self.align(4);
    }
}

/// A wave between -32767 and 32767 that looks much like a sine: `turn` counts 65536ths of a period. Integers only.
pub fn wave(turn: u32) -> i32 {
    let x = (turn & 0xFFFF) as i32 - 0x8000;
    // 4x(1 - |x|) for x from -1 to 1, then corrected towards a sine.
    let y = -(((x >> 1) * (0x8000 - x.abs())) >> 12).clamp(-0x7FFF, 0x7FFF);
    let square = (y * y.abs()) >> 15;
    y + (((square - y) * 7373) >> 15)
}

/// A few harmonics of a tone with a whole number of periods in `period` samples.
pub fn tone(count: usize, periods: u32, period: u32, loud: i32) -> Vec<i16> {
    let one = |n: u32, times: u32, share: i32| {
        let turn = u64::from(n % period) * u64::from(periods * times) * 65536 / u64::from(period);
        wave(turn as u32) * share / 100
    };
    let sum = |n| one(n, 1, 60) + one(n, 2, 25) + one(n, 3, 15);
    (0..count as u32)
        .map(|n| (sum(n) * loud / 32768) as i16)
        .collect()
}

/// Noise that fades out.
pub fn hit(count: usize, loud: i32) -> Vec<i16> {
    let mut state = 0x1234_5678u32;
    let one = |n: usize| {
        state = state.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
        let left = (count - n) as i64 * 1024 / count as i64;
        let noise = (state >> 16) as i64 - 0x8000;
        (noise * left * left / 1_048_576 * i64::from(loud) / 32768) as i16
    };
    (0..count).map(one).collect()
}

const FILTER: [[i32; 2]; 16] = [
    [0, 0],
    [2048, 0],
    [0, 2048],
    [1024, 1024],
    [4096, -2048],
    [3584, -1536],
    [3072, -1024],
    [4608, -2560],
    [4200, -2248],
    [4800, -2300],
    [5120, -3072],
    [2048, -2048],
    [1024, -1024],
    [-1024, 1024],
    [-1024, 0],
    [-2048, 0],
];

/// The Wii's own compression, 16 samples in 9 bytes, or in 5 with `two_bits`. Tries every filter and scale. Also gives
/// the last two samples before `mark`, which a loop that starts there needs.
pub fn afc(samples: &[i16], two_bits: bool, mark: usize) -> (Vec<u8>, [i16; 2]) {
    let (low, high, up, per_byte) = if two_bits {
        (-2, 1, 2, 4)
    } else {
        (-8, 7, 0, 2)
    };
    let (mut out, mut before) = (Vec::new(), [0i32; 2]);
    let mut decoded = Vec::new();
    for block in samples.chunks(16) {
        let mut best: Option<(i64, Vec<u8>, Vec<i32>)> = None;
        for head in 0..=255u8 {
            let ([a, b], shift) = (FILTER[usize::from(head & 15)], u32::from(head >> 4) + up);
            if shift > 14 {
                continue;
            }
            let ([mut one, mut two], mut cost) = (before, 0i64);
            let (mut bytes, mut line) = (vec![0u8; 1 + 16 / per_byte], Vec::new());
            bytes[0] = head;
            for i in 0..16 {
                let target = i32::from(*block.get(i).unwrap_or(&0));
                let guess = a * one + b * two;
                let code = ((target - (guess >> 11) + (1 << shift >> 1)) >> shift).clamp(low, high);
                let sample = (((code << shift << 11) + guess) >> 11).clamp(-0x8000, 0x7FFF);
                cost += i64::from(target - sample) * i64::from(target - sample);
                let place = 8 - (i % per_byte + 1) * (8 / per_byte);
                let mask = if two_bits { 3 } else { 15 };
                bytes[1 + i / per_byte] |= ((code & mask) as u8) << place;
                (two, one) = (one, sample);
                line.push(sample);
            }
            if best.as_ref().is_none_or(|b| cost < b.0) {
                best = Some((cost, bytes, line));
            }
        }
        let (_, bytes, line) = best.expect("some filter");
        before = [line[15], line[14]];
        out.extend(bytes);
        decoded.extend(line);
    }
    let back = |n: usize| mark.checked_sub(n).map_or(0, |i| decoded[i] as i16);
    (out, [back(1), back(2)])
}

/// One wave of a wave table.
#[derive(Clone)]
pub struct Wave {
    /// 0 and 1 are the Wii's compression with 4 and 2 bits, 2 is 8-bit and 3 is 16-bit.
    pub format: u8,
    pub key: u8,
    pub rate: f32,
    pub samples: Vec<i16>,
    pub looped: Option<(usize, usize)>,
}

impl Wave {
    /// The data, and the decoder's history at the start of the loop.
    fn encode(&self) -> (Vec<u8>, [i16; 2]) {
        let mark = self.looped.map_or(0, |l| l.0);
        match self.format {
            0 | 1 => afc(&self.samples, self.format == 1, mark),
            2 => (
                self.samples.iter().map(|s| (s >> 8) as u8).collect(),
                [0; 2],
            ),
            _ => {
                let bytes = self.samples.iter().flat_map(|s| s.to_be_bytes());
                (bytes.collect(), [0; 2])
            }
        }
    }
}

/// A wave table and its files: each group is a file with the numbers of its waves. The second part has the files' data.
pub fn wave_table(id: u32, groups: &[(&str, Vec<(u16, Wave)>)]) -> (Vec<u8>, Vec<Vec<u8>>) {
    let count = groups.len() as u32;
    let mut b = File::default();
    b.bytes(b"WSYS").words(&[0, id, 0, 0, 0]).align(32);
    let mut files = Vec::new();
    let (mut archives, mut scenes) = (Vec::new(), Vec::new());
    for (n, (name, waves)) in groups.iter().enumerate() {
        let (mut file, mut records, mut numbers) = (File::default(), Vec::new(), Vec::new());
        for (number, w) in waves {
            let (data, last) = w.encode();
            records.push(b.at());
            let (looped, (start, end)) = (w.looped.is_some(), w.looped.unwrap_or((0, 0)));
            b.bytes(&[0xCC, w.format, w.key, 0])
                .floats(&[w.rate])
                .words(&[
                    file.at(),
                    data.len() as u32,
                    if looped { u32::MAX } else { 0 },
                    start as u32,
                    end as u32,
                    w.samples.len() as u32,
                ]);
            b.halves(&last.map(|s| s as u16));
            file.bytes(&data).align(32);
            numbers.push(b.at());
            b.halves(&[n as u16, *number]);
        }
        archives.push(b.at());
        let mut text = name.as_bytes().to_vec();
        text.resize(0x70, 0);
        b.bytes(&text).words(&[waves.len() as u32]).words(&records);
        let list = b.at();
        b.bytes(b"C-DF")
            .words(&[waves.len() as u32])
            .words(&numbers);
        scenes.push(b.at());
        b.bytes(b"SCNE").words(&[0, 0, list, 0, 0]);
        files.push(file.0);
    }
    b.set(0x10, b.at());
    b.bytes(b"WINF").words(&[count]).words(&archives);
    b.set(0x14, b.at());
    b.bytes(b"WBCT").words(&[u32::MAX, count]).words(&scenes);
    b.align(32);
    b.set(4, b.at());
    (b.0, files)
}

/// A bank with one instrument and one drum set. The instrument plays `low` up to key 71 and `high` above; the drums have
/// one of `drums` on each key from 36.
pub fn bank(number: u32, low: u16, high: u16, drums: &[u16]) -> Vec<u8> {
    let mut b = File::default();
    b.bytes(b"IBNK").words(&[0, number, 1]).align(32);
    // Up in 5 steps, then hold; down in 100, then stop.
    b.bytes(b"ENVT").words(&[24]);
    b.halves(&[0, 5, 0x7FFF, 14, 0, 0, 0, 100, 0, 15, 0, 0]);
    b.bytes(b"OSCT").words(&[4 + 0x1C, 1, 0]);
    b.bytes(&[0; 4])
        .floats(&[1.0])
        .words(&[0, 12])
        .floats(&[1.0, 0.0]);
    let velocity = |b: &mut File, wave: u16| {
        b.words(&[1])
            .bytes(&[127, 0, 0, 0])
            .words(&[wave.into()])
            .floats(&[1.0, 1.0]);
    };
    b.bytes(b"INST").words(&[0]);
    let start = b.0.len();
    // Louder with the velocity.
    let effect = b.at();
    b.bytes(b"Sens").bytes(&[0, 1, 64, 0]).floats(&[0.5, 1.0]);
    let random = b.at();
    b.bytes(b"Rand").bytes(&[1, 0, 0, 0]).floats(&[1.0, 0.01]);
    let instrument = b.at();
    b.bytes(b"Inst").words(&[1, 0, 1, effect, 2]);
    for (key, wave) in [(71, low), (127, high)] {
        b.bytes(&[key, 0, 0, 0]);
        velocity(&mut b, wave);
    }
    b.floats(&[1.0, 1.0]);
    let mut keys = vec![0; 36];
    for wave in drums {
        keys.push(b.at());
        b.bytes(b"Pmap")
            .floats(&[0.8, 1.0])
            .bytes(&[64, 0])
            .halves(&[1000]);
        b.words(&[1, random]);
        velocity(&mut b, *wave);
    }
    let set = b.at();
    b.bytes(b"Perc").words(&[keys.len() as u32]).words(&keys);
    b.set(start - 4, b.at() - start as u32);
    b.bytes(b"LIST").words(&[4 + 12, 3, instrument, 0, set]);
    let end = b.at();
    b.align(32);
    // Some of the disc's banks are a little longer than they say.
    b.set(4, if number == 1 { end - 4 } else { b.at() });
    b.0
}

/// A sequence. Notes of program 0, and drums on a track of its own, over and over if `looped`.
pub fn sequence(looped: bool) -> Vec<u8> {
    let mut b = vec![0xE0, 0, 120]; // tempo
    b.extend([0xE2, 0]); // bank
    b.extend([0xC1, 0, 0, 0, 0]); // open track 0: its place comes later
    let drums = b.len() - 3;
    b.extend([0xE3, 0]); // program
    let start = b.len() as u8;
    for key in [60, 64, 67, 72] {
        b.extend([key, 0, 100, 24]); // a note of 24 ticks
    }
    if looped {
        b.extend([0xC7, 0, 0, start]); // jump
    } else {
        b.push(0xFF);
    }
    b[drums + 2] = b.len() as u8;
    b.extend([0xE3, 2]);
    let start = b.len() as u8;
    b.extend([0xCB, 0, 2, 36, 0, 127, 24, 37, 0, 90, 24, 0xCC]); // twice
    if looped {
        b.extend([0xC7, 0, 0, start]);
    }
    b.push(0xFF);
    b
}

/// Two effects as `JAUSeqCollection` holds them: one group, both sequences in one file. Places count from its start.
fn effects() -> Vec<u8> {
    let mut b = File::default();
    b.bytes(b"SC").halves(&[1]).words(&[0, 12, 2, 0, 0]);
    for (n, note) in [[36u8, 0, 127, 24], [72, 0, 100, 12]].iter().enumerate() {
        b.set(16 + n * 4, b.at());
        b.bytes(&[0xE2, 0, 0xE3, if n == 0 { 2 } else { 0 }])
            .bytes(note)
            .bytes(&[0xFF]);
    }
    b.align(32);
    b.set(4, b.at());
    b.0
}

/// Names that the title screen asks for, so that the start with sound has something to play.
pub const EFFECTS: [&str; 2] = ["SE_SY_GAME_START", "SE_SY_GALAXY_SELECTED"];
pub const MUSIC: [&str; 1] = ["BGM_MADE_MELODY"];
pub const STREAMS: [&str; 1] = ["STM_TITLE"];

/// Sections 0 to 2 have a group each: effects, sequences, streams.
fn sounds(stream: &str) -> Vec<u8> {
    let mut b = File::default();
    b.bytes(b"BST ").words(&[0, 0, 16, 3, 0, 0, 0]);
    let mut section = |n: usize, kind: u32, items: &[Vec<u8>]| {
        let mut places = Vec::new();
        for i in items {
            places.push(kind << 24 | b.at());
            b.bytes(i).align(4);
        }
        let group = b.at();
        b.words(&[items.len() as u32, 0]).words(&places);
        b.set(20 + n * 4, b.at());
        b.words(&[1, group]);
    };
    section(
        0,
        0x51,
        &[vec![64, 255, 0, 0, 0, 8], vec![64, 200, 0, 0, 0, 0]],
    );
    section(1, 0x60, &[vec![127, 255, 0, 0, 0xFF, 0xFF, 0, 0]]);
    // Two channels: left and right. The path is behind everything.
    section(2, 0x70, &[vec![127, 255, 0, 0b1110, 0, 0, 0, 0]]);
    let path = b.at();
    // The last word of the stream's item. After it come 12 bytes of its group and 8 of its section.
    b.set(path as usize - 24, path);
    b.bytes(stream.as_bytes()).bytes(&[0]).align(4);
    b.0
}

fn names() -> Vec<u8> {
    let mut b = File::default();
    b.bytes(b"BSTN").words(&[0, 0, 16, 3, 0, 0, 0]);
    for (n, (group, list)) in [
        ("SE_MADE", &EFFECTS[..]),
        ("BGM_MADE", &MUSIC),
        ("STM_MADE", &STREAMS),
    ]
    .iter()
    .enumerate()
    {
        let at = b.at();
        b.words(&vec![0; 2 + list.len()]);
        b.set(at as usize, list.len() as u32);
        b.texts(at as usize + 4, &[*group]);
        b.texts(at as usize + 8, list);
        b.set(20 + n * 4, b.at());
        b.words(&[1, 0, at]);
    }
    b.0
}

/// The waves of the made-up archive: every format, loops that lie on blocks and loops that don't, long and short ones.
pub fn waves() -> [(&'static str, Vec<(u16, Wave)>); 2] {
    let wave = |format, key, rate, samples, looped| Wave {
        format,
        key,
        rate,
        samples,
        looped,
    };
    // 40 periods in 4000 samples: 320 Hz. The loop starts and ends inside blocks.
    let long = wave(
        0,
        63,
        32000.0,
        tone(5232, 40, 4000, 20000),
        Some((1200, 5200)),
    );
    let hit = wave(1, 60, 22050.0, hit(3000, 24000), None);
    // One period, the way old synthesizers did it.
    let short = wave(3, 84, 32000.0, tone(130, 1, 73, 16000), Some((40, 113)));
    let click = wave(2, 60, 16000.0, tone(700, 20, 700, 30000), None);
    let even = wave(0, 48, 32000.0, tone(2112, 8, 2048, 12000), Some((64, 2112)));
    [
        ("Made1_0.aw", vec![(0, long), (1, hit), (2, short)]),
        ("Made2_0.aw", vec![(3, click), (4, even)]),
    ]
}

/// The sound archive, not compressed, and the wave files with their names. `stream` is the path of the one stream.
pub fn archive(stream: &str) -> (Vec<u8>, Vec<(&'static str, Vec<u8>)>) {
    let groups = waves();
    let (table, files) = wave_table(0, &groups);
    let parts = [
        table,
        bank(0, 0, 2, &[1, 3]),
        bank(1, 4, 4, &[1]),
        effects(),
        sounds(stream),
        names(),
        sequence(false),
    ];
    let mut b = File::default();
    b.bytes(b"AA_<").align(256);
    let mut places = Vec::new();
    for p in parts {
        b.align(32);
        let at = b.at();
        b.bytes(&p);
        places.push((at, b.at()));
    }
    b.align(32);
    let table = b.at();
    b.bytes(b"bsft").words(&[1, 0]);
    // Unlike the others, this place counts from its table.
    b.bytes(stream.as_bytes()).bytes(&[0]).align(4);
    b.set(table as usize + 8, 12);
    let mut head = File::default();
    head.bytes(b"AA_<");
    head.bytes(b"bst ").words(&[places[4].0, places[4].1]);
    head.bytes(b"bstn").words(&[places[5].0, places[5].1]);
    // The first group's file is loaded at the start.
    head.bytes(b"ws  ").words(&[0, places[0].0, 1]);
    head.bytes(b"bnk ").words(&[0, places[1].0]);
    head.bytes(b"bnk ").words(&[0, places[2].0]);
    head.bytes(b"bsc ").words(&[places[3].0, places[3].1]);
    head.bytes(b"bms ")
        .words(&[0x0100_0000, places[6].0, places[6].1]);
    head.bytes(b"bsft").words(&[table]);
    head.bytes(b"sect").bytes(&[0, 0, 8, 4]);
    head.bytes(b"dsqb").words(&[0x4000]);
    head.bytes(b">_AA");
    assert!(head.0.len() <= 256);
    b.0[..head.0.len()].copy_from_slice(&head.0);
    let named = groups.iter().map(|g| g.0).zip(files);
    (b.0, named.collect())
}

/// A stream with the game's block size. `channels` of the same length, in format 0 or 1.
pub fn stream(
    channels: &[Vec<i16>],
    format: u16,
    rate: u32,
    looped: Option<(u32, u32)>,
) -> Vec<u8> {
    const BLOCK: usize = 0x2760;
    let count = channels[0].len() as u32;
    let data = channels.iter().map(|c| match format {
        0 => afc(c, false, 0).0,
        _ => c.iter().flat_map(|s| s.to_be_bytes()).collect(),
    });
    let data: Vec<Vec<u8>> = data.collect();
    let mut b = File::default();
    let (start, end) = looped.unwrap_or((0, count));
    b.bytes(b"STRM").words(&[0]);
    b.halves(&[
        format,
        if format == 0 { 4 } else { 16 },
        channels.len() as u16,
    ]);
    b.halves(&[if looped.is_some() { 0xFFFF } else { 0 }]);
    b.words(&[rate, count, start, end, BLOCK as u32, 0]);
    b.bytes(&[127]).align(64);
    for at in (0..data[0].len()).step_by(BLOCK) {
        let size = (data[0].len() - at).min(BLOCK);
        let padded = size.next_multiple_of(32);
        b.bytes(b"BLCK").words(&[padded as u32]).align(32);
        for d in &data {
            b.bytes(&d[at..at + size]);
            b.0.resize(b.0.len() + padded - size, 0);
        }
    }
    b.set(4, b.at() - 64);
    b.0
}

/// Two channels that aren't the same, with a loop whose ends lie inside blocks.
pub fn made_stream() -> Vec<u8> {
    let left = tone(45_000, 300, 30_000, 18000);
    let right = tone(45_000, 450, 30_000, 12000);
    stream(&[left, right], 0, 32000, Some((10_000, 40_000)))
}

/// Two melody phrases.
pub fn phrases() -> Vec<u8> {
    let mut b = File::default();
    b.words(&[2, 12, 17])
        .bytes(&[60, 0, 100, 24, 0xFF, 64, 0, 100, 24, 0xFF]);
    b.align(4).0.clone()
}

pub fn phrase_names() -> Vec<u8> {
    let mut b = File::default();
    b.words(&[2, 12, 28]);
    for n in 0..2 {
        b.bytes(&[0, 100, 64, n]).halves(&[300]).bytes(&[1, 0]);
    }
    b.words(&[0, 0]).texts(28, &["ME_MADE_A", "ME_MADE_B"]);
    b.0
}

/// Two chords and a scale.
pub fn chords() -> Vec<u8> {
    let mut b = File::default();
    b.words(&[0])
        .bytes(b"CITS")
        .words(&[0])
        .halves(&[2, 1])
        .words(&[28, 36, 44]);
    b.bytes(&[36, 48, 52, 55, 60, 127, 127, 127]);
    b.bytes(&[43, 55, 59, 62, 67, 127, 127, 127]);
    b.words(&[52, 52])
        .bytes(&[0, 0, 2, 2, 4, 5, 5, 7, 7, 9, 9, 11]);
    b.set(8, b.at());
    b.0
}

/// One melody of three notes on one track.
pub fn remixes() -> Vec<u8> {
    let mut b = File::default();
    b.words(&[1, 8, 1, 3, 0, 24, 48, 0]);
    for key in [60, 64, 67] {
        b.words(&[key, 100, 24, 0]);
    }
    b.0
}

pub fn speaker_table() -> Vec<u8> {
    let mut b = File::default();
    b.words(&[2, 16, 32, 0]);
    for n in 0..2 {
        b.halves(&[n]).bytes(&[0, 100]).halves(&[10, 0]);
    }
    b.words(&[0, 0]).texts(32, &["SPK_MADE_A", "SPK_MADE_B"]);
    b.0
}

/// At 6000 Hz, as the Remote plays them.
pub fn speaker_waves() -> Vec<u8> {
    let mut b = File::default();
    b.words(&[0, 2, 0, 0]);
    for (n, samples) in [tone(600, 60, 600, 25000), hit(400, 25000)]
        .iter()
        .enumerate()
    {
        b.set(8 + n * 4, b.at());
        b.words(&[samples.len() as u32 * 2, 0, 0]);
        samples.iter().for_each(|s| b.0.extend(s.to_be_bytes()));
        b.align(4);
    }
    b.set(0, b.at());
    b.0
}
