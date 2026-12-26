# Sound formats

What the prep tool makes of the disc's sound, and what the console may rely on. Written by `prep/core/src/conv/snd/` (P10), read by A01 to A05.
Everything is little-endian, except the sequences.

## The files

| on the disc | holds | in the pack | pack type |
|---|---|---|---|
| `AudioRes/SMR.szs` | the sound archive: wave tables, banks, effect sequences, sound tables | same layout, little-endian; the wave tables describe the converted waves | `sound-bank` |
| `AudioRes/Waves/*.aw` | samples; no header | the same waves as Xbox ADPCM | `sound-bank` |
| `AudioRes/Stream/*.ast` | streamed music | [below](#streams) | `stream` |
| `AudioRes/Seqs/JaiSeq.arc`: 105 files, all called `.szs` | music sequences (`.bms`), each in Yaz0 | the same bytes, still in Yaz0; what is inside is big-endian | `sequence` |
| `AudioRes/Info/JaiMe.arc`: `.bme`, `.bmt` | melody phrases, and the table of their names | numbers in tables swapped, phrases unchanged | `sequence`, `sound-bank` |
| `AudioRes/Info/JaiChord.arc`: `.cit` | chords | little-endian | `sound-bank` |
| `AudioRes/Info/JaiRemixSeq.arc`: `.brs` | the notes that Mario collects | little-endian | `sequence` |
| `AudioRes/SpkRes/SpkRes.arc`: `.bct`, `.csw` | Remote speaker sounds | little-endian, still 16-bit PCM | `sound-bank` |

Paths and file names stay. The names come from Petari and from Nebula, which read a real disc; no agent here has seen one. Anything else under `AudioRes` is an
error that names the file.

## Samples: Xbox ADPCM

Mono, 36 bytes for 64 samples (`WAVE_FORMAT_XBOX_ADPCM`, 0x0069):

| at | type | |
|---|---|---|
| 0 | s16 | sample 0, exact |
| 2 | u8 | step index, 0 to 88 |
| 3 | u8 | 0 |
| 4 | u8[32] | samples 1 to 63, 4 bits each, low half of a byte first. The last half byte is not used and is 0 |

**Each block starts afresh**: the decoder takes everything it needs from the block's header. So after a jump to the start of any block it is in the same
state as if it had come there in order, and there is no history to restore. Loops only have to lie on blocks and to fit as a wave.

It is exactly as dense as the game's 4-bit format (9 bytes for 16 samples), so the game's `samples * 9 / 16` stays right for whole blocks.

## Waves

`JASWSParser::TWave` in the wave table keeps its layout (0x24 bytes):

| at | type | field | now |
|---|---|---|---|
| 0x01 | u8 | `mFormat` | **0** for every wave. No 2-bit, 8-bit or 16-bit waves are left |
| 0x02 | u8 | `mBaseKey` | unchanged |
| 0x04 | f32 | `mSampleRate` | changed together with the samples, see below, so the pitch stays right |
| 0x08 | u32 | `mAWStartOffs` | place in the converted `.aw`. A multiple of 36, so also of 4 |
| 0x0C | u32 | `mAWLength` | bytes, a multiple of 36. **What to play**, if there is no loop |
| 0x10 | u32 | `mLoopFlags` | unchanged: 0 or not |
| 0x14 | u32 | `mSampleLoopStart` | multiple of 64 |
| 0x18 | u32 | `mSampleLoopEnd` | multiple of 64, the first sample *after* the loop. With a loop it is also the end of the wave. 0 without one |
| 0x1C | u32 | `mSampleCount` | multiple of 64: `mAWLength / 36 * 64` |
| 0x20 | u16 | `mpLastSample` | not a sample any more: `(new rate / old rate - 1) * 32768`, rounded. 0 for most |
| 0x22 | u16 | `mpPenultSample` | not a sample any more: how many samples at the end are padding: 0 to 63, or 64 for a wave without samples. The padding fades the last sample out. 0 with a loop |

- As DirectSound wants it, in bytes: loop start `mSampleLoopStart / 64 * 36`, loop length `(mSampleLoopEnd - mSampleLoopStart) / 64 * 36`.
- A loop has at least 256 samples. At the highest pitch the chip takes 128 samples in one step of 32, so it never has to jump twice in a step.
- A wave has at most 2^24 samples, because the chip counts them with 24 bits.
- `mSkipSamples` of a sequence counts samples of the disc's wave. For an exact place multiply by `1 + mpLastSample / 32768`. Then round down to 64. The value 1
  means "from the loop start", as before.
- `.aw` files have no header and no gaps. Load one whole to any address that is a multiple of 4, as the game does. Samples that no wave table names are left out;
  a file that no table names becomes empty, because the game can't load it.
- The game's formula for the pitch doesn't change. `mWaveInfo` is all it needs.

### Loops

The disc's loops start and end anywhere. In this order:

1. **Start**: a loop sounds the same from any point inside it. So the start moves forward to the next multiple of 64, and as many samples are added behind the end. Nothing is
   cut and no silence is added.
2. **Length**: if it isn't a multiple of 64, two copies of the loop, or three, and so on up to 64, may be. If that takes less than 2,048 samples (1,152 bytes) more than step 3
   would, it is done, and the samples stay as they are.
3. Otherwise the **whole wave** is resampled to slightly more samples, so that the loop, or a few copies of it, fits. `mSampleRate` rises by the same ratio. The pitch is exact, not
   rounded, and nothing is lost, because the rate only goes up, by a third at most. The filter has 32 points, and in the loop it reads around the end, so both sides of the jump
   are the same wave.

What the Wii plays after its jump is the loop decoded from `mpLastSample` and `mpPenultSample`. The converter decodes the loop from those too, so the loop is
the one that is heard on the Wii from the second time round.

How long the converted waves are follows from the wave table alone, never from the samples. That is how the archive and the `.aw` files, converted apart, agree.

### Pitch range

| | samples a second |
|---|---|
| Lowest on the chip | 188 |
| Highest on the chip | 191,983 (`DSBFREQUENCY_MAX`, two octaves above 48,000) |
| Highest in the game | 256,220: `setPitch` stops at 0x7FFF, where 0x1000 is the output rate of 32,028.5 |

`Hz = mPitch / 4096 * 32028.5`. So up to 191,983 every note is right, for a 32 kHz wave that is 31 semitones above its base key. The five semitones between that and the Wii's own
limit can't be reached: clamp. A wave whose own rate is over the chip's limit is an error in the tool.

### Notes for A01 and A02

- The chip maps at most 2,047 pages of 4 KB for all buffers together (`MCPX_HW_MAX_BUFFER_PRDS` in RXDK's DirectSound). Two voices on one wave count twice. Give each voice only its wave's bytes,
  never the whole `.aw`.
- DirectSound counts ADPCM in whole blocks, both for the loop and for the place to start.
- `JASDsp::TChannel::_104` and `_106` are filled from `mpLastSample` and `mpPenultSample`. They mean nothing to the chip: ignore them.

## Streams

The game's own header and blocks, little-endian, each moved to a 2,048-byte boundary so that one block is one read of whole sectors, straight into the game's read buffer.

```
header   2,048 bytes: JASAramStream::Header, then zeros
block n  at 2,048 + n * stride:
           JASAramStream::BlockHeader, 0x20 bytes
           channel 0: 0x2760 bytes, channel 1: 0x2760 bytes, ...
           zeros up to the stride
stride = round_up(0x20 + 0x2760 * channels, 2048) = 10,240 * channels
```

0x2760 bytes are 280 blocks of Xbox ADPCM, 17,920 samples, 0.56 s at 32 kHz: the same as `getBlockSamples()` gives for format 0. **Every block is full, the last one too.**

| at | type | field | now |
|---|---|---|---|
| 0x00 | u8[4] | `tag` | `STRM`, as bytes |
| 0x04 | u32 | | size of the blocks: `stride * blocks` |
| 0x08 | u16 | `format` | 0. Petari's struct reads the byte at 0x09, which is 0 too |
| 0x0A | u16 | `bits` | 4 |
| 0x0C | u16 | `channels` | 1 to 6 |
| 0x0E | u16 | `loop` | 0 or 0xFFFF |
| 0x10 | u32 | rate | Hz, rounded |
| 0x14 | u32 | samples | of one channel, all blocks: `17,920 * blocks` |
| 0x18 | u32 | `loop_start` | multiple of 17,920. 0 without a loop |
| 0x1C | u32 | `loop_end` | with a loop: `samples`. Without: where the music ends, rounded up to 64. The rest of the last block is silence |
| 0x20 | u32 | `block_size` | 0x2760 |
| 0x24 | f32 | | the exact rate. Use this one for the pitch |
| 0x28 | u8 | volume | unchanged, 127 is 1.0 |

`BlockHeader`: `BLCK` as bytes, then u32 0x2760, then zeros: there is no decoder history.

**Loops lie on whole blocks.** The start moves forward to the next block, as for waves, and the piece between start and end is resampled to whole blocks. In a loop of 35 seconds or more that is at most 1.6 % more
samples, in a very short one up to a third, and the rate rises by as much. After the last block comes block `loop_start / 17920`, and that is all there is to a loop. So of the game's ring:

- `load()` works with the new offset and stride, and its `mBlock > loop_end_block` is the whole loop.
- The part of `updateChannel` that moves the end of the ring (`_0B8 + 400 >= mLoopEnd`, `_110`, `_114`, `_0C0`) isn't needed with a loop, and must go: it takes `mLoopEnd % block_samples`, and
  where that is 0, as it always is here, it would cut a whole block. Without a loop it is still what stops the voice.

Memory: the Wii keeps 36 blocks a stream. With two reads ahead, three or four are enough: 80 KB in stereo with four.

## Tables

Same layout as on the disc, used in place. Numbers are swapped by their own size; bytes and text stay. "Bytes" and "number" say how the game compares a four-letter name,
which decides whether it is swapped.

| what | name compared as | swapped |
|---|---|---|
| Archive (`AA_<`) | number, all commands | every argument, but for `sect`: four bytes |
| Wave table (`WSYS`) | not compared, stays | all numbers. In `TCtrlWave` the two u16 are swapped **together**, as one u32: use `mData`, not `mWaveId` |
| Bank (`IBNK`, version 1) | number, also the chunks and `Inst`, `Perc`, `Pmap`, `Rand`, `Sens` | all numbers. `ENVT` as s16, all of it. A key region's word is swapped as u32, so `data[0] >> 0x18` still gives the key |
| Sound table (`BST `) | number | offsets, and each item by its type: `0x5n` u16 at 2 and 4, `0x6n` u16 at 2, 4 and 6, `0x7n` u16 at 2, u32 at 4 |
| Name table (`BSTN`) | number | counts and offsets |
| Effect sequences (`SC`) | bytes | group count (u16), size, the table offsets, each table's count and offsets. **Not the sequences** |
| Stream file table (`bsft`) | bytes | count and offsets |
| Chords (`CITS`) | bytes | counts (u16), offsets. Notes are bytes |
| Melody names (`.bmt`) | no name | three words, the name offsets, the u16 at 4 of each entry |
| Melody phrases (`.bme`) | no name | the count and the start offsets, nothing else |
| Remix notes (`.brs`) | no name | every word. **All of it is little-endian**, note counts included |
| Speaker table (`.bct`) | no name | four words, the name offsets, the u16 at 0 and 4 of each entry |
| Speaker waves (`.csw`) | no name | all numbers and the samples, which stay 16-bit PCM: the game mixes them itself. They aren't in any wave table |

11 of the disc's 48 banks are 4 or 8 bytes longer than their header says: the end of `LIST` is outside, the last offsets of instruments or their count. The game never
looks at that. The console's check of damaged banks does (`src/sdk/ax/check.cpp`), so the converter writes the size up to the last thing that is used. More than there is
room for up to the next thing in the archive is an error. The census counts them.

Bank version 0 is refused. Petari can read it, but the game's banks are version 1.

## Sequences

`.bms`, `.bme`, the `bms ` parts of the archive and everything in the effect collection behind its tables: byte for byte as on the disc, big-endian. That includes what lies inside
them: envelopes (`cmdEnvSet`), filters (`cmdFIRSet`), jump tables. Envelopes in a **bank** are little-endian. So code that takes an envelope must know where it came from.

## Quality, size and speed

Our own encoder follows the best four ways through each block, with a free choice of the first step index. Signal over error, with made-up sounds at 32 kHz
(`cargo test -p gxprep-core quality -- --nocapture`):

| sound | dB |
|---|---|
| low tone, 110 Hz | 54 |
| tone, 440 Hz | 41 |
| high tone, 3,520 Hz | 19 |
| chord | 39 |
| chord with soft noise | 35 |
| soft noise | 27 |
| hit, white noise | 17 |

The error of loud high sounds is itself loud and high, and mostly hidden behind them. Eight ways instead of four gain 0.4 dB on the high tone, 0.2 dB or less on the rest, for twice the work.

**No click.** The test `no_click_over_many_loops` plays eleven loops ten times over as the chip does, and compares with what the sound's formula gives there. In the 32 samples around each jump
the error may have no sharper corner than anywhere else in the loop, and at most twice its size, each plus 32 (of 32,768: -60 dB, which nobody hears over the sound itself). So a jump is no
louder than the noise that 4-bit samples have all the time. Measured: at a jump at most 0.96 of the most elsewhere. The same test fails if a loop is off by two samples, or if a trace of
what was before the loop is in it.

**Size.** 4-bit waves of the disc stay as big as they are, but for the end of a block and for loops. 2-bit waves grow to 1.8 times, 8-bit ones shrink to 0.56 and 16-bit ones to 0.28.
So all samples at once would need about the Wii's 14 MB. `audio.aram` has 3,276,800 bytes; with the streams' 725,760 taken off, 2,551,040 remain for the waves of a scene. Loading
them by scene is A04's work, and `gxprep census` on a real disc tells how much each file has.

**Speed.** 31 MB of stream a second with all threads of an M-series Mac, 7.6 MB on one, 4 to 6 MB in each of the page's workers (V8, while other work ran). How big a real disc's sound folder is, nobody here
has measured. If it is 250 MB, that is 8 seconds with `gxprep`, and 10 to 16 in the page if four workers share it evenly.

## Files that need another file

A `.aw` can only be converted with the wave tables in `SMR.szs`: see [prep-tool.md](prep-tool.md#conversion).

## What only a real disc can show

- That the decoder of 2-bit waves and the sign of 8-bit ones are right: the DSP's program isn't in Petari, and Petari's names say nothing about them.
- That the history of a loop is the last sample and the one before it, in that order, and that a loop's end isn't part of the loop.
- That every archive command, bank and sound item is of a known kind. Anything else is an error that names the file and the place.
- How big the waves of each scene are.
