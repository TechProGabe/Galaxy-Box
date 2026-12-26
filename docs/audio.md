# Audio

The game uses JAudio2: up to 64 DSP voices, 14 MB of samples, sequenced music, streamed music, and note-by-note
effects that follow the background music. The sequencer and sound logic stay as they are. Only the bottom changes.

| Wii | Xbox |
|---|---|
| `JASDSPChannel` voices mixed on the DSP | one DirectSound hardware voice each, playing Xbox ADPCM |
| Samples in ARAM | one contiguous block, 3,200 KB, filled per scene |
| `JASAramStream` (AST, 32 kHz) | DirectSound stream, two reads ahead |
| AUX reverb and delay | leave out first; then try the audio DSP's effects image |
| Remote speaker | mixed into the main output |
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

**Loudness.** The game's loudest voice, 0x7FFF at a master volume of 3.6, is 5 dB over full scale, and the chip can't turn anything up. So everything is
played at half (`kHalf`), 6 dB below the Wii. That keeps the balance between voices exact, and loud scenes clip less. If it is too quiet on a TV, that number is the one to change;
voices over full scale then come out too quiet.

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
