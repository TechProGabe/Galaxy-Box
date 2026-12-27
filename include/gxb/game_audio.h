// SPDX-License-Identifier: GPL-3.0-or-later
//
// Between the game's sound code (JAudio2, with patches) and the voices of gxb/audio.h (card A02). Everything here runs on the
// game's audio thread, unless it says otherwise. How it works: docs/audio.md, "The game's sound".
//
// The numbers of docs/audio-format.md that the console needs are in this file and nowhere else.
#pragma once

#include "gxb/audio.h"
#include "gxb/mem.h"

struct JASWaveArc;
struct JASWaveInfo;
namespace JASDsp { struct TChannel; }

// --- sample memory: the Wii's ARAM -------------------------------------------------------------------------------------------
// The first GXB_MEM_ARAM_BYTES of MEM2. An address in it is an offset, as on the Wii: below 0x04000000, or the game takes it for
// a pointer. The first bytes are ours, so 0 is never the address of a sample: 4,096 of silence, then the oscillators' waves.
// At the end are the rings of two streams, 20 blocks each. All between is for samples: 2,779,392 bytes.
#define GXB_ARAM_RESERVED 0x5000u
#define GXB_STREAM_RING (20u * 0x2760u)
#define GXB_ARAM_STREAMS (GXB_MEM_ARAM_BYTES - 2u * GXB_STREAM_RING)
// The memory that the game believes to have: room for all samples of the disc. src/sdk/ax/waves.cpp
#define GXB_ARAM_VIRTUAL 0x03000000u

// --- the pack's sound format ----------------------------------------------------------------------------------------------------
#define GXB_ADPCM_FORMAT 0u        // JASWaveInfo::mFormat of every wave, and the format of every stream
#define GXB_STREAM_SECTOR 2048u    // a stream's header, and what the size of its blocks is rounded up to

inline unsigned gxbAdpcmBytes(unsigned samples) { return samples / GXB_ADPCM_BLOCK_SAMPLES * GXB_ADPCM_BLOCK_BYTES; }

// A place in the disc's wave, in samples of the pack's wave: `stretch` is mpLastSample.
inline unsigned gxbWaveSample(unsigned sample, int stretch) {
    const long long moved = (long long)sample + (((long long)sample * stretch) >> 15);
    return moved < 0 ? 0u : (unsigned)moved / GXB_ADPCM_BLOCK_SAMPLES * GXB_ADPCM_BLOCK_SAMPLES;
}

inline unsigned gxbStreamStride(unsigned blockBytes, unsigned channels) {
    return (0x20u + blockBytes * channels + GXB_STREAM_SECTOR - 1u) / GXB_STREAM_SECTOR * GXB_STREAM_SECTOR;
}

// Envelopes, filters and jump tables inside a sequence are big-endian, as on the disc. The ones in a bank aren't.
inline short gxbSequence16(const void* at) {
    const unsigned char* bytes = (const unsigned char*)at;
    return (short)(bytes[0] << 8 | bytes[1]);
}

// --- called by the patches ---------------------------------------------------------------------------------------------------------
bool gxbAudioStart();              // the chip and the sample memory, before the game begins. False: there will be no sound
void gxbAudioOpen();               // JASDsp::boot: the same if it wasn't done yet, and the oscillators
void gxbAudioRound();              // once for each AUDIOMSG_DMA: all steps that are due by now
void gxbDspRender(unsigned group); // JASDsp::releaseHalt: channels group * 16 to + 15 are up to date for this step
void gxbDspSetWave(JASDsp::TChannel* channel, const JASWaveInfo& wave, unsigned address, unsigned skip);
void gxbDspRest();                 // after gxb_audio_work(): voices that are off let go of their waves
void gxbDspMixerLevel(float level);
void gxbDspQuiet(float part);  // of that level, 0 to 1: all of the game's sound together, music too (gxb/skip.h)
extern float gxbMasterLevel;       // the last one: what the sum of all voices is multiplied by
void gxbDspStream(JASDsp::TChannel* channel);  // it belongs to a stream. Said anew before each step
// Corrects the place of a stream's channels, all by the same number of samples, to where the chip really is. False: it didn't tell.
// `next` is when the next step is due. `lost`: steps were left out, so the chip may be far ahead.
bool gxbDspFollow(JASDsp::TChannel* const* group, int count, unsigned long long next, bool lost, int& samples);
void gxbStreamsFollow(unsigned long long next, bool lost);  // that, for all streams. After each round

struct GxbStreamStats {
    unsigned rows;       // read, 0.56 s each
    unsigned dry;        // how often a stream had to stop because the drive didn't keep up
    unsigned silent;     // rows that couldn't be read
    unsigned failed;     // streams given up
    unsigned worst_ms;   // the longest a row took
};
const GxbStreamStats& gxbStreamStats();  // since the start. worst_ms: since the last gxbStreamStatsSeen()
void gxbStreamStatsSeen();

void gxbAudioMissingBank(unsigned bank);  // one line in the log for each bank, not for each note

// False, and logged, if the game would follow an offset or count out of the file. src/sdk/ax/check.cpp
bool gxbBankGood(const void* bank);
bool gxbWavesGood(const void* waveTable);
// The same for the small tables that lie in archives of their own.
enum GxbTable { kGxbPhrases, kGxbPhraseNames, kGxbChords, kGxbRemixes, kGxbSpeakerTable, kGxbSpeakerWaves };
bool gxbTableGood(GxbTable kind, const void* table, long bytes);

// --- volume -------------------------------------------------------------------------------------------------------------------------
// The player's, on top of the game's own: music is sequences and streams, effects are all other sounds, also those that follow the
// rhythm. Factors, read each time that the game mixes.
// `remote` is what the Remote's speaker would have played.
struct GxbVolumes { float music, effects, remote; };
extern GxbVolumes gxbVolumes;
void gxb_volume_set(int music, int effects, int remote);  // in percent, from any thread. Heard at the next picture

// --- samples ------------------------------------------------------------------------------------------------------------------------
// The game's own calls for a file of waves: it has an address, and is to be read; it is dropped; is it still being read?
void gxbWavesAdd(JASWaveArc* file);
void gxbWavesRemove(JASWaveArc* file);
bool gxbWavesBusy(const JASWaveArc* file);

struct GxbWaveStats {
    unsigned notes, late, missed, read_kb, broken, worst_ms;  // since the last line in the log
    unsigned there, waves, used, no_place;                              // bytes and waves in memory, and by how many voices they are used
};
const GxbWaveStats& gxbWaveStats();

// --- sequences ---------------------------------------------------------------------------------------------------------------------
// They are programs, as they are on the disc, and nothing checks them before they run. So the player does: it reads only where
// memory is, uses only what a track has, and stops a track that never waits.
#define GXB_SEQUENCE_LONGEST 256         // bytes of one command, with a text
#define GXB_SEQUENCE_COMMANDS 0x4000     // in one tick. Music needs a few dozen

bool gxbSequenceHas(const void* at, unsigned bytes);
int gxbSequenceBad(const char* what);  // logs, and returns what ends a track
int gxbSequenceNone(const char* language, unsigned command, unsigned number);  // the same: the command's first number leads nowhere

// The short phrases that follow the music have a language of their own (AudMeSeqParser). Whether what a command names by its first
// number is there: a part, a register, or a list of notes in `phrases`.
#define GXB_PHRASE_LONGEST 11            // bytes of one command
bool gxbPhraseGood(unsigned command, unsigned number, const void* phrases);

// JASOscillator::Data::mTarget: its mTable is in a sequence, so big-endian. The game's own targets are 0 to 6.
#define GXB_OSC_IN_SEQUENCE 0x10000u
#define GXB_OSC_POINTS 256               // the longest envelope that is followed
