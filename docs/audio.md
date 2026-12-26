# Audio

The game uses JAudio2: up to 64 DSP voices, 14 MB of samples, sequenced music, streamed music, and note-by-note
effects that follow the background music. The sequencer and sound logic stay as they are. Only the bottom changes.

| Wii | Xbox |
|---|---|
| `JASDSPChannel` voices mixed on the DSP | one DirectSound hardware voice each, playing Xbox ADPCM |
| Samples in ARAM | one contiguous block, 3,200 KB, filled per scene |
| `JASAramStream` (AST, 32 kHz) | DirectSound stream, two reads ahead |
| AUX reverb and delay | leave out first; then try the audio DSP's effects image |
| Remote speaker | mixed into the main output (A05) |
| Audio thread | one thread, woken by timer, sequencer only |

Notes:

- Xbox ADPCM is 64 samples per block. Loop points must land on a block, so the prep tool resamples loops slightly. Long
  held notes will show any mistake; test by ear and with a host-side loop test.
- Pitch, volume and envelopes update every JAudio frame. Skip the hardware write when nothing changed.
- Music timing drives gameplay (the rhythm code syncs to beats), so sequencer time comes from `gxb_time_ns()`, not from counting
  buffers.
- When voices run out, use the game's own priority rules. Don't invent new ones.
- After a crash the sound chip can stay stuck until power-off (seen on Melee-X and Prime-X). Detect it, say so for
  10 seconds, and play on without sound.

## The voices (A01)

`include/gxb/audio.h` is the whole interface: open, start, set, stop, finish, work. `src/hw/audio.cpp` puts it on DirectSound, `include/gxb/audio_core.h`
decides everything that can be tested without a console. **None of it has run on a console yet.**

Read in RXDK's DirectSound, and what follows from it:

| fact | so |
|---|---|
| `SetBufferData` waits until the voice has gone off, up to 500 ms if it is stuck | Every buffer is mapped once, on **all** the sample memory. A note only sets a play region and a loop region |
| Buffers with the same address and size share the chip's page entries | 80 buffers on 3,200 KB take 800 of the 2,047 entries, not 64,000 |
| `Play` waits while a voice is still turning off, up to 0.7 ms and more | 80 voices for the game's 64. One that was stopped rests until `GetStatus` says it's off |
| `Play` from the middle waits 0.7 ms | The play region starts there instead. Only a start in the middle of a loop has to wait |
| Pitch is 1/4096 octave, from 188 to 191,983 Hz | Within 0.2 cents of the game's own number. Higher is played at the limit |
| Volume is 1/64 dB, only downwards, and changes at the chip's next step of 0.67 ms | The Wii's mixer moved from one volume to the next over 2.5 ms. Here it is a jump, every 2.5 ms |
| One lock for all calls | Only the audio thread calls, so it never waits there |
| `DirectSoundDoWork` only does housekeeping that may wait: sounds that ended, stuck voices | Once in each round of the audio thread |

**Loudness.** As on the Wii, with no headroom anywhere. The chip can only turn a voice down, and never has to do more: the game's loudest voice has a volume of 12,000 of 65,536 at a
master volume of 3.6, which is 0.66 of full scale (3.6 dB below it). Many voices together can go over full scale, and are cut off there, on the Wii as here.

**Which cache does the chip see?** DirectSound never writes back the CPU's cache, though the chip reads tables that the CPU wrote normally. That suggests that it sees the
cache, but nobody says so. So samples are written past the cache, which is right either way. Page 6 below answers it.

**No sound** (`gxb_audio_open` returns 0: no DirectSound, or a chip that doesn't move for 250 ms) is logged, and the game goes on without. The message on the screen is A05.

### The sound test

For Gabe. It uses no game data; every sound is made by the program.

1. Build it: `GXB_SOUND_TEST=1 python3 tools/build.py`. On Windows, in PowerShell: `$env:GXB_SOUND_TEST=1; py tools/build.py`, and afterwards
   `Remove-Item Env:GXB_SOUND_TEST`.
2. Copy it to the console and start it as in [first-boot.md](first-boot.md). Turn the TV down first. After the boot steps, page 1 plays. A or right: next page. Left: back.
3. On each page, write down whether it is as the screen says:

| page | right | wrong would mean |
|---|---|---|
| 1 | one steady tone (440 Hz, the A of a tuning fork), equally loud left and right | clicks: loops. Wrong height: the pitch formula |
| 2 | rises smoothly over six octaves every 4 seconds; the highest part may be hard to hear | steps |
| 3 | wanders from left to right, about equally loud | sides swapped, a hole in the middle |
| 4 | a bright knock that turns into the steady tone, every 2 seconds | a click where the tone begins, or every 0.13 seconds |
| 5 | a running chord. MISSING and STUCK stay 0 | voices don't turn off in time |
| 6 | a beep every second. **High or low?** High: the chip sees the CPU's cache. Low: it doesn't. Low, then high: the cache was written back halfway | |
| 7 | after about 15 seconds, the cost for 0, 16, 32 and 64 voices, 3 seconds each | |

4. L + R + BACK + BLACK ends it. Send `boot.log`. The lines that count:

```
audio: free memory ? KB before, ? KB after: DirectSound took ? KB, says ? KB, the ledger has 384 KB
[sound] voices=64 set_all_us=? set_all_most_us=? set_same_us=? work_us=? work_most_us=? start_us=? stop_us=? others_slower=?%
```

`set_all_us` is a step in which every voice gets a new pitch and volume, the most there can be; `set_same_us` one where nothing changed. A step comes every 2,498 us.
`others_slower` is what the chip's interrupts and memory traffic take from all other code while voices play.

## The game's sound (A02)

JAudio2's sequencer, banks, tracks and sound logic run as they are, and fill in the DSP's 64 `TChannel` records at each step. `src/sdk/ax/voices.cpp` reads those records where
the DSP's mixer did, sets voices, and writes back what the game reads: where a channel is, and that it is over. **It has run on a Mac with a model of the chip, not on a console.**

| part | how |
|---|---|
| Time | A step is 80 samples at 32,028.47 Hz: 2.49778 ms, counted exactly from `gxb_time_ns()` (`steps.h`). An alarm wakes the audio thread, which does every step that is due. Late by up to 100 ms: caught up. Later: given up, and logged as `lost_ms` |
| Pitch | The channel's number, 1/4096 of the wave's rate, as the Wii had it. The Wii rounded it down, which is up to a few cents on low notes, so the port does too |
| Volume and pan | The four mix buses go to left and right, the two at the back 3 dB down. So does the mixer's own pan |
| Envelopes, vibrato | The game's own code, at the same steps |
| End of a wave | Counted from the pitch, to the step. The chip isn't asked |
| A note that's cut off | Half as loud in each step, as on the Wii, then off |
| Oscillator notes | Eight short loops, written at the start into the reserved 16 KB of the sample memory |
| Too many notes | The game's own rule: `JASDSPChannel` has 64 and takes the least important. The chip's 80 leave room for voices that are still turning off |
| Damage in a file | Banks, wave tables, sequences and streams are checked. Bad ones are silent, with a line in the log |
| No chip, or no sound files | The game goes on without sound. With no chip every note still takes its time |

### What sounds different

| on the Wii | here |
|---|---|
| Volume glides over the 80 samples of a step | The chip gets the new volume at once and does its own short ramp |
| A note starts exactly at its step | Up to a step later, plus what the alarm is late. Steps that are caught up start their notes together |
| Two filters of eight numbers for each voice, loaded by sequences; the game's table has 128 low-passes | One low-pass with the same -3 dB point. It falls more steeply. For number 8 of the table (936 Hz): +0.4 dB at 239 Hz (Wii -0.8), -15.5 dB at 1,914 Hz (-7.6), -21.1 dB at 3,828 Hz (-13.0). Above 9,717 Hz: no filter |
| Filters that take low notes away | Not made. The voice plays unfiltered |
| Reverb and other effect lines, distortion | Not made. A05 |
| The two buses at the back | Folded into left and right |
| Pitch up to 16 times the wave's rate | Up to 6 times (the chip's 191,983 Hz) |
| The sound of a movie | Taken and dropped until G15 |

### Streams

A02 only keeps them from breaking; the rest is A03's. The game's `JASAramStream` plays a ring of 36 blocks in sample memory that it fills from the disc. The place comes from our clock and not
from the chip, whose crystal is another one: over a long stream they may drift apart, and the ring has room for that, but nothing corrects it yet.

### What the game does without its sounds

If one of the six sound files is missing from the pack, the log names it, no `AudSystem` is made, and the game runs silently: the title and the staff roll don't wait for their music. A single
sound, bank or wave file that's missing or too big for the memory is silent, with one line. Loading waves for each scene is A04's: all of them need about 14 MB, and there is room for 2.5 MB.

### Tests

`python3 tests/audio/run.py`: the voices on a model of the chip, and the game's own sequencer, banks and streams on made-up data against the mixer's arithmetic, with damaged files and ten
minutes of music. `python3 tests/dvd/test_dvd.py` starts `default.xbe` with a pack that has sound, and listens to the title's music.

With the real files, on a console, for Gabe: build with `GXB_START_GAME=1`, and

1. record the title's music, and the same on a Wii. Same key, and still together after two minutes?
2. listen for clicks in long notes, and for notes that are missing or hang;
3. send `boot.log`. `[audio]` comes once a minute: `steps` must be 24,021, `lost_ms`, `refused` and `stuck` 0. `step_us` is what the sequencer costs in each step of 2,498 us.
   The line `audio: free memory ...` must not say `TOO SMALL`.
