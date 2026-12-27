# Audio

The game uses JAudio2: up to 64 DSP voices, 14 MB of samples, sequenced music, streamed music, and note-by-note
effects that follow the background music. The sequencer and sound logic stay as they are. Only the bottom changes.

| Wii | Xbox |
|---|---|
| `JASDSPChannel` voices mixed on the DSP | one DirectSound hardware voice each, playing Xbox ADPCM |
| Samples in ARAM | one contiguous block, 3,128 KB: 2,714 KB are a cache of single waves, 394 KB the rings of two streams, 20 KB for the oscillators, the reverb, the Remote and a movie |
| `JASAramStream` (AST, 32 kHz) | a ring in the sample memory for each stream, played by ordinary voices |
| AUX reverb and delay | made on the CPU, 120 ms ahead, and played by two voices (A05) |
| Remote speaker | one more voice, in the middle of the TV's sound (A05) |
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
decides everything that can be tested without a console. **The sound test ran on the owner's console in December 2026** (version 1.0 or 1.1, 64 MB): all seven pages, and the owner says that everything worked. Before that, the
start had failed with `8007000e`: see "Memory" below. The game's own sound has not run on a console yet.

Read in RXDK's DirectSound, and what follows from it:

| fact | so |
|---|---|
| `SetBufferData` waits until the voice has gone off, up to 500 ms if it is stuck | Every buffer is mapped once, on **all** the sample memory. A note only sets a play region and a loop region |
| Buffers with the same address and size share the chip's page entries | 80 buffers on 3,128 KB take 782 of the 2,047 entries, not 64,000 |
| `Play` waits while a voice is still turning off, up to 0.7 ms and more | 80 voices for the game's 64. One that was stopped rests until `GetStatus` says it's off |
| `Play` from the middle waits 0.7 ms | The play region starts there instead. Only a start in the middle of a loop has to wait |
| Pitch is 1/4096 octave, from 188 to 191,983 Hz | Within 0.2 cents of the game's own number. Higher is played at the limit |
| Volume is 1/64 dB, only downwards, and changes at the chip's next step of 0.67 ms | The Wii's mixer moved from one volume to the next over 2.5 ms. Here it is a jump, every 2.5 ms |
| One lock for all calls | Only the audio thread calls, so it never waits there |
| `DirectSoundDoWork` only does housekeeping that may wait: sounds that ended, stuck voices | Once in each round of the audio thread |

**Loudness.** 4 dB below the Wii's (`kRoom` in `include/gxb/audio_core.h`), so that many voices together have room. The chip can only turn a voice down, and never has to do more: the game's loudest voice has a volume of 12,000 of 65,536 at a
master volume of 3.6, which is 0.66 of full scale (3.6 dB below it). Many voices together can go over full scale, and are cut off there. Until 2026-12-27 there
was no room at all, and the owner heard high notes crushed when much was going on. Forty seconds of walking, jumping and spinning in each of four galaxies, on the made-up console with
the real files, went over by 1.0 dB at most, for up to 11 samples: too little to hear, but without any fight. With the room the owner heard it better "for sure", in the second star of the same galaxy, on the console (2026-12-27). `tools/play.py` says how loud the
loudest was, how much was over, and when.

**Which cache does the chip see?** DirectSound never writes back the CPU's cache, though the chip reads tables that the CPU wrote normally. That suggests that it sees the
cache, but nobody says so. Page 6 below asks it: the owner "thinks" the beep was high, which would mean that the chip sees the cache. Nothing here depends on it. Samples are written past the
cache, which is right either way, and stays so: a wave that is loaded doesn't push everything else out of the cache.

**Memory for DirectSound's objects.** The library makes its objects with the program's `operator new`. In this program that is `JKRHeap`'s, which gives nothing before the game's first heap
exists, and later would put them into whichever heap is current. So the build links a copy of the library in which `new`, `delete` and three kernel calls have other names (`cmake/xbe.cmake`), and
`src/hw/audio_memory.nolto.cpp` has the functions: `new` takes from the kernel's pool, and a request that fails is logged with its size. `tools/check_link.py` stops the build if one of the names isn't used.

**No sound** (`gxb_audio_open` returns 0) is logged, and the game goes on without. `src/hw/main.cpp` opens the chip before the game starts. If that fails, the loading screen says so for 10 seconds, or until A:

| the screen | means |
|---|---|
| `THE CHIP DOESN'T ANSWER, SWITCH THE CONSOLE OFF AND ON` | The codec didn't get ready, or a voice doesn't move for 250 ms. The owner's other ports have seen this after a crash or a reset in the middle of play. There, only the power switch cured it |
| `IT DIDN'T START` | A request for memory failed. Switching off can't help; `boot.log` says which one |

**How the chip is left.** Leaving through the kernel resets both units: DirectSound asks the kernel to be told. After a crash `gxb_audio_rest()` stops both outputs of the codec and the chip's work on voices.
A softmod's own reset and the power switch leave them as they are, and no code of ours can change that. At every start `boot.log` has two lines, `audio: as found`, with the registers of both units.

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

4. L + R + BACK + BLACK ends it. Send `boot.log`. This test writes each line to the disk before it goes on: every request for memory of DirectSound's start, and on pages 1 to 6 the first call of each kind
   to the chip. So if it stops, the last line is where. The lines that count:

```
audio: free memory ? KB before, ? KB after: DirectSound took ? KB, the ledger has 456 KB
[sound] voices=64 set_all_us=? set_all_most_us=? set_same_us=? work_us=? work_most_us=? start_us=? stop_us=? others_slower=?%
```

`set_all_us` is a step in which every voice gets a new pitch and volume, the most there can be; `set_same_us` one where nothing changed. A step comes every 2,498 us.
`others_slower` is what the chip's interrupts and memory traffic take from all other code while voices play.

**Measured on the owner's console, December 2026** (build `ae3b1d2`; its log has the names `set_all` and `set_same` the wrong way round, a mistake of the test, corrected here and since):

| voices | everything changes | nothing changes | work | a start | a stop | others slower |
|---|---|---|---|---|---|---|
| 16 | 50.6 us | 10.6 us | 0.21 us | 25.6 us | 4.9 us | 0.19% |
| 32 | 101.2 us | 21.1 us | 0.23 us | 24.4 us | 4.7 us | 0.32% |
| 64 | 203.1 us | 42.2 us | 0.25 us | 22.8 us | 5.5 us | 0.67% |

So 3.2 us for a voice with a new pitch and volume: 8% of the CPU if all 64 had them in every step. The 0.7 us for a voice that stays as it is went into logarithms. Since then those are only
worked out for a number that changed; what that costs now isn't measured. 330 notes, none missing, no voice stuck, opened in 223 ms.

**What healthy looks like** in the lines about the units, from the same run (state 1: stands still, control 1d: runs, with interrupts):

| | chip status | interrupts | front end | setup engine | processors | codec | both outputs |
|---|---|---|---|---|---|---|---|
| as found, before the start | 0 | d8 | 00071f8f | 7 | 0 1 | control 2, status 00300100 | state 1, control 0 |
| while it runs | 0, or 4 for a moment | d9 | 00071f0f or 00079f0f | f | 3 3 | the same | state 0, control 1d |

How a stuck one looks isn't known yet: the first log with `THE CHIP DOESN'T ANSWER` will say.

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
| Oscillator notes | Eight short loops, written at the start into the reserved 20 KB of the sample memory |
| Too many notes | The game's own rule: `JASDSPChannel` has 64 and takes the least important. The chip's 80 leave room for voices that are still turning off |
| Damage in a file | Banks, wave tables, sequences and streams are checked. Bad ones are silent, with a line in the log |
| No chip, or no sound files | The game goes on without sound. With no chip every note still takes its time |

### What sounds different

| on the Wii | here |
|---|---|
| Volume glides over the 80 samples of a step | The chip gets the new volume at once and does its own short ramp |
| A note starts exactly at its step | Up to a step later, plus what the alarm is late. Steps that are caught up start their notes together |
| Two filters of eight numbers for each voice, loaded by sequences; the game's table has 128 low-passes | One low-pass with the same -3 dB point. It falls more steeply. For number 8 of the table (936 Hz): +0.4 dB at 239 Hz (Wii -0.8), -15.5 dB at 1,914 Hz (-7.6), -21.1 dB at 3,828 Hz (-13.0). Above 9,717 Hz: no filter |
| Filters that take low notes away | Not made: the chip's filter is a low-pass. The game's own table of 128 has none, so only a sequence or a bank could bring one. Then the note plays unfiltered, and the log says so once: `a note with a filter that takes the low notes away` |
| Reverb: every voice that has a share of it | The least loud are left out when more than 16 have one, or when it takes too much time. See [Reverb](#reverb-a05) |
| Distortion | Not made |
| The two buses at the back | Folded into left and right |
| Pitch up to 16 times the wave's rate | Up to 6 times (the chip's 191,983 Hz) |
| The sound of a movie | Two voices of its own, see "Movies" below |

### What the game does without its sounds

If one of the six sound files is missing from the pack, the log names it, no `AudSystem` is made, and the game runs silently: the title and the staff roll don't wait for their music. A single
sound, bank or wave file that's missing or too big for the memory is silent, with one line. 

## Streams (A03)

Streamed music is `src/sdk/ax/stream.cpp`, our own code behind the game's `JASAramStream`: the class keeps its layout and its promises, because `JAIStream` drives it and
`AudBgmTempoAdjuster` reads the place out of it. **It has run on a Mac with models of the chip and the drive, not on a console.**

A stream has a ring in the sample memory, 20 blocks (the Wii had 36), cut into rows: one block of each channel, 0.56 s at 32 kHz. With four channels, for music that comes in two
versions, that is 2.8 s, in stereo 5.6 s. Two streams can play at once. The audio thread does everything, a little in each step:

| | |
|---|---|
| Reading | One row at a time, straight from the pack's reader with the priority `GXB_PACK_STREAM`, so it waits for at most one read of 128 KB. The disk reads into one buffer of 40 KB; the audio thread copies from there. The stream with less left goes first. The Wii's thread for sound files, where a stream waited behind a whole file of samples, isn't used |
| Ready | With 4 rows. The Wii filled the whole ring first |
| Where it is | Counted from the pitch, and every 40 ms corrected to the chip: `gxb_audio_place()` gives the block that it plays. By at most 8 samples each time, so the drums that follow the music never jump. After a start or a hold of the program by as much as it takes. A chip that says nothing useful changes nothing |
| Loops | Lie on whole rows ([audio-format.md](audio-format.md#streams)). The ring goes round and round, and which row comes next is all there is to a loop |
| Left and right | Begin, stand still and go on in the same chip step, `gxb_audio_start_together()`, `_hold()`, `_go()`. Started one by one they could be 0.67 ms apart, which moves the sound to one side |
| Pause | The voices stay and stand still, 2.5 ms after their volume went to 0 |
| Fade, pan, pitch, stop | The game's own code, in each step |

**When the drive doesn't keep up:**

| what happens | what is heard |
|---|---|
| A row comes late | Nothing, for up to 2.1 s with four channels, 4.9 s in stereo |
| Later than that | 32 ms before the last row ends, the voices stand still. The game sees a pause, and stops the drums that go with the music. Once 4 rows are there it goes on where it was. The log says `ran dry` |
| A row can't be read (the pack's reader tried 4 times, twice) | 0.56 s of silence in its place, then on. A line in the log |
| 8 in a row | The stream ends, as if the game had stopped it |
| The header can't be read, 3 times | The stream ends before it began. The title and the staff roll no longer wait for it |
| The audio thread itself is held for longer than the ring lasts | Behind the last row there is always a silent one. After that old rows come round again: only code that stops the audio thread can do this |

On the Wii one read error stopped all streams until the console was switched off.

**The simulation** (`python3 tests/audio/run.py --only streams`). After every step it compares the block that the chip plays with the one that belongs there. The drive model takes 20 MB/s
([boot-safety.md](boot-safety.md)) and 5,400 turns a minute ([prep-tool.md](prep-tool.md)). **Seek times are an assumption, as no document of ours has them:** 2 ms to the next track, 25 ms across
the disk, 0.3 ms for a command, and a random part of a turn. Results with made-up music, one stream with four channels and one in stereo at once:

| while | ready after | a row takes up to | underruns in 20 minutes |
|---|---|---|---|
| files of 4 MB load without a pause | 0.2 s | 45 ms | 0 |
| files of 32 KB load, 8 at a time, all over the disk | 0.2 s | 42 ms | 0 |
| every single read crosses the disk and waits a whole turn | 0.4 s | 82 ms | 0 |

A chip crystal that is 200 parts in a million fast or slow (an assumption: two ordinary crystals, each 100 off) would be 1.4 s away after two hours. With the correction the place stays within 1.5 ms
of the chip's.

## Samples of a scene (A04)

The game loads files of samples whole: 10 banks at the start, the player's when a stage begins, and up to five for the stage and the scenario (`AudSceneMgr`). A bank is a file of the
disc; bank 34 has one for Mario and one for Luigi. On the Wii all that a scene has fits in 14 MB. Here there are 2,853,120 bytes. So the game keeps its scheme, but loading a file only says that
its samples can be asked for: it gets addresses in a memory of 48 MB that doesn't exist, and `src/sdk/ax/waves.cpp` keeps single waves in the real one. **It has run on a Mac with models of the
chip and the drive, not on a console, and with made-up samples.**

| | |
|---|---|
| Before a scene begins | Its waves are read ahead: all, if all files of the scene together fit. Else those up to a length for which they fill three quarters of the room, as short ones are most of the sounds and a late one is heard most. The game waits for that, as it did for the files |
| Any other wave | Is read when a note asks for it, in pieces of 32 KB. The note waits at its first sample, and begins when the first piece is there |
| Later than half a second | A sound that ends by itself is left out, and counted as `missed`. A long tone still comes |
| Making room | The cheapest stretch goes: waves that no file of the scene has first, then long ones that weren't used for 10 s |
| A wave that a voice plays | Never goes, whatever the game does with its file, until the chip has really turned the voice off. A voice that is stuck keeps its wave for good |
| The next scene | Often has the same banks. Waves stay until their room is needed |
| Order on the disk | Before the game's loads, at the streams' priority. At most three pieces are in front of a stream |
| The stage changes while a note waits | It still gets its own wave, though its address belongs to another file by then |
| A wave that can't be read | Is silent, and tried again after 10 s. The scene begins all the same |

Always there: banks 0 to 8 and 11, and 34 for the player. The stages, from the game's tables (stages that aren't named have none):

| scenes | banks of effects | bank of music | by scenario |
|---|---|---|---|
| HellProminence | 13 16 20 33 | - | - |
| OceanRing | 14 9 | 10 | 35 36 in 1, 2, 3, 5, 6; 40 in 4 |
| OceanFloaterLand | 14 41 9 35 | - | - |
| OceanPhantomCave | 14 9 | - | 18 in 1, 4; 41 in 2; 35 in 3 |
| EggStar | 14 46 | - | 20 in 1, 4; 17 in 3 |
| StarDust | 13 | - | 18 in 2; 15 in 3 |
| BattleShip | 12 21 16 46 | - | - |
| CannonFleet | 21 16 9 | - | - |
| Phantom | 39 46 | - | - |
| CosmosGarden | 22 29 14 13 | - | - |
| AstroDome, LibraryRoom | 26 37 38 | 23 | - |
| IceVolcano | 13 14 35 40 | - | - |
| HeavenlyBeach, E3HeavenlyBeach | 14 9 35 | 10 | - |
| KoopaBattleVs1, KoopaBattleVs2 | 27 | - | - |
| Astro | 38 37 46 | - | - |
| HoneyBeeKingdom | 24 36 46 | - | 25 in 3; 40 in 4 |
| ReverseKingdom | 24 36 | - | 40 in 4 |
| FileSelect | 26 47 | 23 | - |
| SurfingLv1, SurfingLv2 | 9 32 35 | 10 | - |
| SandClock | 30 14 | - | - |
| TriLegLv1 | 12 21 | - | - |
| TriLegLv2 | 12 | - | - |
| KoopaJrShipLv1, KoopaJrDriver | 21 | - | - |
| Factory | 31 13 | - | - |
| HoneyBeeEx | 24 36 | - | - |
| TamakoroExLv1, TamakoroExLv2, BeltConveyerEx | 33 | - | - |
| HeavensDoor | 44 38 37 42 | - | - |
| FloaterOtaKing | 17 21 | - | - |
| TransformationEx | 30 | - | - |
| PeachCastleGarden | 37 43 | - | - |
| FishTunnel | 14 9 19 35 | - | - |
| TearDrop | 14 9 35 | - | - |
| EpilogueDemoStage | 45 37 | - | - |
| KoopaBattleVs3 | 27 21 | - | - |
| DarkRoom | 22 | - | - |
| PeachCastleFinal | 37 43 36 35 | - | - |
| SkullShark | 14 19 9 | - | - |
| CocoonEx, TeresaMario2D, BreakDownPlanet, CubeBubbleExLv1, CubeBubbleExLv2, FlipPanelEx, SnowCapsule | - | - | - |

**Only the real files can say how much of this fits.** The census of the real disc (P12) says: every stage needs 12.4 to 13.5 MB, 435 to 472% of the room (which was 72 KB bigger then), 12.4 MB of it for the banks that are always loaded. So the scheme below is always at work, in every stage. The numbers below come from made-up banks with many short waves and a few long ones, all 41 different stages in turn with
notes all the time, and the drive of the streams' simulation:

| a stage has | notes that waited | at most | missed | the game waits for up to |
|---|---|---|---|---|
| 1.3 to 2.6 MB: all fits | 0 % | - | 0 | 0.7 s |
| 1.5 to 3.2 MB: a few are too big | 0.8 % | 265 ms | 0 | 2.0 s |
| 3.3 to 6.6 MB | 15 % | 72 ms | 0 | 1.8 s |
| 6.0 to 13.8 MB, all that a Wii could hold | 30 % | 107 ms | 0 | 2.9 s |
| the same, while the game loads without a pause and every read is the worst that a disk can do | 30 % | 210 ms | 0 | 12.0 s |

In a stage that fits, no note waits once its waves have been read, whatever stage came before. There is one exception: a wave that a note of the last stage still plays can't be moved, and can leave no
stretch that is long enough for a very long one. That one comes when it is played, and the log says so. The test checks this for each scene of five made-up discs; 500 discs were tried when it was written.

So what is missing in memory costs time and not sounds: a sound comes later by a seek the first time it is heard in a while. If that turns out to be audible, the cure is room.

## Reverb (A05)

`src/sdk/ax/reverb.cpp`. The game sets the Wii's four effect lines all alike: what comes in is heard again after 160 ms, about half as loud, and goes in once more. Lines 0 and 2 are heard on
the left, 1 and 3 on the right, so here there are two. The card's name for the file was `src/hw/audio_fx.cpp`; it lives with the voices because it needs the game's channels and not the chip.

**Why not on the chip's effects processor:** it runs programs only from an image, and RXDK has no image for effects. The two that its DirectSound loads at start came from Microsoft. One of our own
would need our own assembler and image writer, couldn't be tested without a console, and a mistake in it can leave the chip stuck until power-off.

**How:** the voices' samples can't be had back from the chip. So the CPU decodes the voices that have a share a second time and does the mixer's sums. That sound isn't heard until 160 ms
later, which leaves time: it is written as Xbox ADPCM 120 ms ahead, into two rings of 128 blocks (`ring.cpp`), and played by two ordinary voices. The chip's crystal isn't the clock's, so the rings'
pitch moves by up to 0.1 % to keep the distance.

**What it costs:** *counted, not measured.* `default.xbe` on the made-up console needs 24,000 instructions a step with one voice, 50,000 to 65,000 with 8 and 84,000 to 113,000 when 24
want one and 16, the most, get it: unfiltered, at the wave's own pitch and at twice that. A console needs more than one cycle for some instructions, so only `step_us` there says what it is. It watches itself: over
250 us of the 2,498 us in a step, on average over a second, it goes from 16 voices to 8, to 4 and to none, and logs that. Without it the game sounds dry, and nothing else changes.

**Against the mixer's sums:** within 32 dB, at most 0.4 ms from its place. The voices themselves differ by more, see the table above.

## The Remote's speaker (A05)

`src/sdk/ax/remote.cpp`. The game's own mixer of these sounds (`SpkMixingBuffer`) still runs. On a Wii an alarm took 40 samples at 6,000 Hz from it for each Remote, encoded and sent them. Here the audio
thread takes them when it needs them and plays all Remotes together in the middle. They are heard about 45 ms after the game began them. A Remote's speaker is there when its pad is.

## Damaged files of the rhythm code (A05)

The phrases that follow the music, their names, the chords, the remixes and the Remote's two tables are checked when they are loaded (`gxbTableGood`, `src/sdk/ax/check.cpp`), and a phrase again at each
command. A bad table counts as missing, with one line in the log. A phrase that never waits, or runs out of its file, stops.

## Volume

Music and Effects in the settings (`gxb_volume_set()`). Music is every sequence and stream, effects are everything else, with the sounds that follow the rhythm. The factor is the square of the
percentage: 50% is 12 dB less, 0% is silence. It comes on top of the game's own volumes. A sequence or effect that the game itself makes louder than a voice can be (its master is 1.2) is turned down
by up to 1.6 dB less. Remote sounds have their own row, and Effects doesn't touch them. At 0% the game hears that the Remote's speaker is off, and plays its replacements on the TV where it has any, as on a Wii.

## Movies (G15)

`src/sdk/thp/` plays the game's movies (THP: a JPEG picture and a piece of ADPCM sound for each frame). The files stay as they are on the disc, big-endian. On the owner's console two of the real
ones (640x368, 59.94 pictures a second) ran at full speed with sound: 30 pictures a second shown, `waits` at most 1, `bad=0`. They had dark dashes, see "In the game" in [renderer.md](renderer.md); the change for that hasn't been on a console yet.

| | |
|---|---|
| Who does what | `game.cpp` is the game's `THPSimplePlayerWrapper`, written anew. `player.cpp` has the drive, the textures and the memory, `movie.cpp` the file and the rules of time, `sound.cpp` the voices, `picture.cpp` the decoder |
| Time | The sound leads. What the chip plays now, and how far a picture is from being seen (one or two steps), say which picture is due. Pictures go evenly with the game's steps, and are moved by whole ones when they are off by more than three quarters of one: left out, or held |
| Sound | A ring of 128 ms, 4.5 KB in the sample memory, as for the Remote. Decoded on the audio thread straight from the frames, 32 ms ahead. The Wii added it behind the master volume, so that is taken out again. It takes the louder one of Music and Effects |
| No voice, no chip, a stuck chip | The movie goes by the steps, without sound. When a voice gets free the sound joins in at the right place |
| Pause | The game's steps stop, and after 200 ms the sound does too, turned down first. It goes on where it was |
| Reading | Straight from the pack, before all loads. 20 frames of memory as on the Wii, 0.67 s. It reads when 8 are free, and then all of them one after the other: with other loads in between, each trip of the drive costs two seeks |
| The drive is slow or silent | Picture and sound stand still together until 8 frames are there. After 10 s without one the movie is over, and the story goes on. The game draws all the time, so this is no hang for the watchdog |
| Skipping and the end | At once, also in the middle of a read: the memory is given back when the drive has let go of it, at the latest before the next movie |
| A damaged file | A bad picture or piece of sound costs that frame. A bad header, a broken chain of frames or a cut file ends the movie there. Each has a line in the log, `[movie]` |
| A file that isn't there | The Wii stopped with a panic, and waited for ever for one that didn't open. Here the movie counts as seen |
| Subtitles and rumble | They start at the number of a picture. All numbers since the last picture are gone through, so none is missed when pictures are left out, and none comes twice |
| Picture | SSE and MMX, the same bytes as plain C++. 640x368 takes 2.7 to 6.7 million instructions for files of 11 to 50 KB. **How long that takes on a console is a guess: 5 to 12 ms of 33** |
| Colors | The game's own `THPDraw.c`, unchanged: one pass of three combiners with three textures of 8 bits, off by at most 4 of 255 (`tests/tev`, state "movie") |
| Memory | In the game's own heap for movies (`MoviePlayerSimple`), less than the Wii needed. The Wii has that heap, 1,752,960 bytes, in MEM1 among the scene's objects; here it is in `scene.gddr`, since `scene.napa` has no room for it. Only the scenes make it that can play a movie: the opening, the observatory's last scenario, the epilogue and some steps of the story. The log says how much of it a movie uses. One set of textures, 345 KB: a picture is decoded a whole picture's time after the last was drawn, so the graphics chip is done. If it isn't, that is waited for and logged. On the made-up console nothing waits with a chip 40 times as slow as its model; with 60 times it is 4 ms at most, and pictures and sound stay together |


## Tests

`python3 tests/audio/run.py`: the voices on a model of the chip; the game's own sequencer and banks on made-up data against the mixer's arithmetic, with damaged files and ten minutes of music;
streams with a model of the drive; the samples of all stages, with a look at every block that a voice plays; and the reverb against the mixer's sums, 20 minutes of clocks that differ, the Remote, and 14,000 damaged tables and phrases. `python3 tests/thp/run.py` is for the movies, and `tests/console/movie.py` plays them through the game's own classes, and fails if a picture is drawn before the processor's cache was written back. `python3 tests/dvd/test_dvd.py` starts `default.xbe` with a pack that has sound, and listens to the title's music.

With the real files, on a console, for Gabe: build with `GXB_START_GAME=1`, and

1. record the title's music, and the same on a Wii. Same key, and still together after two minutes?
2. listen for clicks in long notes, and for notes that are missing or hang;
3. send `boot.log`. `[audio]` comes once a minute: `steps` must be 24,021, `lost_ms`, `refused` and `stuck` 0. `step_us` is what the sequencer costs in each step of 2,498 us.
   The line `audio: free memory ...` must not say `TOO SMALL`.
4. For streams: `[audio] streams:` must say `dry=0 silent=0 failed=0`, also while scenes load. `row_most_ms` is the longest that a row took; the simulation's worst is 82.
5. For samples: `[audio] waves: ... files with ... KB, ... KB of them are there, room for 2714 KB` comes when a scene has loaded. `All fit`, or how much is missing: **write that down for each galaxy, it is the
   number that decides whether 2.7 MB are enough.** Once a minute `[audio] waves: notes= late= late_most_ms= missed= read_kb= broken=`: `missed` and `broken` must be 0.
6. For reverb: go where the game has some, a cave or a ghost house, and compare with a Wii: an echo a sixth of a second later, no clicks, no hum. `[audio] reverb: steps= step_us= voices_most= left_out= restarts=`
   comes once a minute: **send `step_us`**; `restarts` must be 0, and a line `the reverb took ... us` means that it was too slow.
7. For the Remote: collect star bits, shoot one, and listen whether the Remote's sounds are too loud or too soft next to the rest. Then set Remote sounds to 0%.
8. If the loading screen ever says NO SOUND, note what crashed before it, and whether switching off and on cured it. Nothing on a computer can make a chip stuck, so neither the check nor the message has been seen at work.
9. Movies: do lips and noises fit the picture, at the start and at the end of a long one? Are the colors as on the Wii, and is there any flicker or a picture torn in two? A line `[movie] over after picture ...`
   comes after each: `waits`, `bad` and `bad_sound` must be 0, `held` small, and `dropped` small for 30 pictures a second. **Send it, and the `frame:` lines around it: they say whether decoding is fast enough.**
10. Play a stage twice and listen for effects that come late the first time. Then turn Music to 0% in the settings, and Effects.
