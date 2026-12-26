/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Voices of the Xbox's sound chip (card A01), for A02 to A05. Each plays Xbox ADPCM out of one block of sample memory; the
 * chip does the pitch, the volume and the mixing. docs/audio.md has the rules and what each call costs.
 *
 * One thread at a time: whoever calls gxb_audio_open() hands over to the game's audio thread. DirectSound has one lock for
 * everything, so a second thread would only wait there. No call waits for the chip, except open and close.
 *
 * Written so that both Petari's headers and RXDK's can stand next to it: built-in types only.
 * On the console: src/hw/audio.cpp. In the tests: a model of the chip in tests/audio/. The host build has no sound. */
#ifndef GXB_AUDIO_H
#define GXB_AUDIO_H

#ifdef __cplusplus
extern "C" {
#endif

/* More than the game's 64, because a voice that was told to stop is still busy for up to 2 ms, and starting it again would
 * wait for that. */
#define GXB_AUDIO_VOICES 80

#define GXB_ADPCM_BLOCK_BYTES 36u
#define GXB_ADPCM_BLOCK_SAMPLES 64u

/* The Wii's output: 32,000 Hz * 1.0008897. A pitch of 0x1000 plays one sample for each of these. As a fraction, because the
 * sequencer's clock is made of it: 80 samples are one step. */
#define GXB_AUDIO_RATE_NUM 3202847u
#define GXB_AUDIO_RATE_DEN 100u

/* Starts the sound chip and gives it the memory that all samples are in: contiguous, a multiple of 4,096 bytes, and it stays.
 * The first 4,096 bytes must be silence (zeros) and stay so. Returns 0, and has logged why, when there is no sound; then
 * every other call does nothing and no voice ever starts. Takes about 384 KB: the ledger's audio.hw. */
int gxb_audio_open(void* samples, unsigned int bytes);
int gxb_audio_is_open(void);
int gxb_audio_stuck(void); /* the start failed because the chip or the codec doesn't answer: only the power switch helps */
void gxb_audio_close(void); /* stops all voices, for leaving the program */
void gxb_audio_rest(void);  /* after a crash: silence at once, for good. Any thread, any level */

/* In bytes from the start of the sample memory. start: a multiple of 4. The rest: whole blocks of 36. */
typedef struct GxbWave {
    unsigned int start, length;
    unsigned int skip;                    /* where to begin, less than length */
    unsigned int loop_start, loop_length; /* from `start`. loop_length 0: play once. The end of the loop is the wave's end */
} GxbWave;

/* What a voice sounds like. In the units of the Wii's mixer, so nothing is rounded twice. */
typedef struct GxbSound {
    unsigned short pitch;             /* 0x1000 is 1.0. At most 0x5FE8, the chip's limit; more is played at that */
    unsigned short left, right;       /* 0x10000 would be 1.0, before the master volume */
    unsigned short cutoff;            /* 0: no filter. Otherwise a low-pass, 3 dB down at this many Hz */
} GxbSound;

/* A number from 0, or -1: no voice free, or a wave outside the sample memory (logged). */
int gxb_audio_start(const GxbWave* wave, const GxbSound* sound);
void gxb_audio_set(int voice, const GxbSound* sound); /* tells the chip only what changed */
int gxb_audio_playing(int voice);                     /* 0 once a wave without a loop is over */
/* Where the chip is, in bytes from the wave's start, rounded down to a block. -1: it hasn't told yet. The chip's own crystal
 * moves it, so over minutes it leaves gxb_time_ns(). A few writes to the chip and a read: not for every voice in every step. */
int gxb_audio_place(int voice);
/* Both give the voice back; its number means nothing afterwards. */
void gxb_audio_stop(int voice);   /* now: turn the volume down before, or it clicks */
/* For voices that must not be apart, like the two sides of a stream. The chip works in steps of 0.67 ms, and started one after the
 * other, two voices can end up a step apart. These three take effect in the next gxb_audio_work(), for all
 * such voices at once. A held voice stands still where it is: turn its sound down first. */
int gxb_audio_start_together(const GxbWave* wave, const GxbSound* sound);
void gxb_audio_hold(int voice);
void gxb_audio_go(int voice);
void gxb_audio_finish(int voice); /* it plays to its end by itself. A loop is stopped */
/* After either: 1 while the chip may still read the wave. Ask only until it says 0, because then the number is given out again,
 * and before the next gxb_audio_start(). */
int gxb_audio_resting(int voice);

/* 0x1000 is 1.0. For all voices, at their next gxb_audio_set(). */
void gxb_audio_master(unsigned short volume);
/* Once in each round of the audio thread: DirectSound's own housekeeping, and voices that are done become free. */
void gxb_audio_work(void);

typedef struct GxbAudioStats {
    unsigned int started, refused, busy, most_busy; /* refused: no voice was free */
    unsigned int writes;                            /* calls that reached DirectSound */
    unsigned int stuck;                             /* voices that didn't stop in time and aren't used any more */
} GxbAudioStats;
void gxb_audio_stats(GxbAudioStats* out);

#ifdef __cplusplus
}
#endif
#endif
