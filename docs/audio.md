# Audio

The game uses JAudio2: up to 64 DSP voices, 14 MB of samples, sequenced music, streamed music, and note-by-note
effects that follow the background music. The sequencer and sound logic stay as they are. Only the bottom changes.

| Wii | Xbox |
|---|---|
| `JASDSPChannel` voices mixed on the DSP | one DirectSound hardware voice each, playing Xbox ADPCM |
| Samples in ARAM | contiguous sample cache, 5 MB, filled per scene |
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
