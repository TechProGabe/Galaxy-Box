# Sound formats

What the prep tool makes of the disc's sound, and what the console may rely on. Written by `prep/core/src/conv/snd/` (P10), read by A01 to A05.
Everything is little-endian, except the sequences.

## The files

| on the disc | holds | in the pack | pack type |
|---|---|---|---|
| `AudioRes/SMR.szs` | the sound archive: wave tables, banks, effect sequences, sound tables | same layout, little-endian; the wave tables describe the converted waves | `sound-bank` |
| `AudioRes/Waves/*.aw` | samples; no header | the same waves as Xbox ADPCM | `sound-bank` |
| `AudioRes/Stream/*.ast` | streamed music | [below](#streams) | `stream` |
| `AudioRes/Seqs/JaiSeq.arc`: `.bms` | music sequences | unchanged, big-endian | `sequence` |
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
| 0x22 | u16 | `mpPenultSample` | not a sample any more: how many samples at the end are padding, 0 to 63. 0 with a loop |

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
2. **Length**: if it isn't a multiple of 64, two copies of the loop, or three, and so on up to 64, may be. If that costs little, it is done, and the samples stay as they are.
3. Otherwise the **whole wave** is resampled to slightly more samples, so that the loop, or a few copies of it, fits. `mSampleRate` rises by the same ratio. The pitch is exact, not
   rounded, and nothing is lost, because the rate only goes up. The filter has 32 points, and in the loop it reads around the end, so both sides of the jump are the same wave.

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
| 0x08 | u16 | `format` | 0. **It is a u16**: on this side its value is in the byte at 0x08, not 0x09 as Petari's struct has it |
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

**Loops lie on whole blocks.** The start moves forward to the next block, as for waves, and the piece between start and end is resampled to whole blocks: at most 1.6 % more samples, and the rate
rises by as much. After the last block comes block `loop_start / 17920`, and that is all there is to a loop. So of the game's ring:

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

Bank version 0 is refused. Petari can read it, but the game's banks are version 1.

## Sequences

`.bms`, `.bme`, the `bms ` parts of the archive and everything in the effect collection behind its tables: byte for byte as on the disc, big-endian. That includes what lies inside
them: envelopes (`cmdEnvSet`), filters (`cmdFIRSet`), jump tables. Envelopes in a **bank** are little-endian. So code that takes an envelope must know where it came from.
