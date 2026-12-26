// SPDX-License-Identifier: GPL-3.0-or-later
//
// Between the tests (test_game.cpp, an ordinary program) and the game's sound classes (game_side.cpp, compiled with the game's
// flags and headers). The two can't share more than plain C.
#pragma once

extern "C" {

// --- the test's part ---
extern unsigned long long test_now;  // gxb_time_ns()
struct TestFile {
    const char* name;  // as in the disc's folder of waves, or any for a stream
    const unsigned char* data;
    unsigned bytes;
};
extern const TestFile* test_files;
extern int test_file_count;
#define TEST_FILE_SECTORS 0x10000u  // files are this far apart in the pack: 128 MB
extern unsigned char test_memory[4 << 20];  // MEM1. Sequences have to be in it
void test_log(const char* line);

// --- the game's ---
void game_open(void);          // what JAU_JASInitializer and the audio thread do before the first step
void game_round(void);         // the alarm rang: the audio thread's AUDIOMSG_DMA
unsigned game_steps(void);
void game_reset(void);         // every track and channel stops, and no bank is there

int game_bank(int number, const void* bank, const void* waves);  // 0: refused. Its waves are loaded, all groups
int game_tables(int number, const void* bank, const void* waves);  // the same without loading anything
void game_no_bank(int number);  // and its waves leave the sample memory
void* game_start(const void* sequence, unsigned offset);
void game_stop(void* track);   // as JAISeq does
int game_running(void* track);
void game_pause(void* track, int paused);
void game_params(void* track, float volume, float pitch, float pan, float dolby);
unsigned game_port(void* track, int port);
int game_track_channels(void* track);

// A note without a track.
void* game_note(int bank, int program, int key, int velocity, int priority, int release_priority);
void game_note_release(void* channel, int release);

int game_note_channel(void* channel);  // which of the 64 it has

struct GameChannel {
    int status, priority, playing, finished;
    unsigned pitch, left, right, place, serial;
};
void game_channel(int index, GameChannel* channel);  // of the 64
void game_output_mode(int mode);                      // 0 mono, 1 stereo, 2 surround

void* game_stream(int file, int ring);  // ring: 0 or 1, which of two addresses it has
void game_stream_cancel(void* stream);
void game_stream_sound(void* stream, float volume, float pitch);
int game_stream_ready(void* stream);
int game_stream_held(void* stream);  // 1: by the game, 2: ran dry
unsigned game_stream_place(void* stream, unsigned* loops);
unsigned game_streams_dry(void);
unsigned game_streams_worst(void);   // ms that a row took, since game_streams_seen()
void game_streams_seen(void);
int game_stream_start(void* stream);
void game_stream_pause(void* stream, int paused);
void game_stream_stop(void* stream, int release);
int game_stream_over(void* stream);
float game_stream_seconds(void* stream);

int game_waves_busy(int bank);       // are the files of a bank still being read?
void game_waves(int number, int load);  // loads or drops the files of a bank
// The game's own scheme (AudSceneMgr): which banks a scene loads and drops. Banks that were never made are left out.
void game_start_scenes(void);
void game_scene(const char* stage, int scenario, int luigi);
int game_scene_loading(void);
int game_bank_loaded(int number);  // or any of its files
struct GameWaves {
    unsigned notes, late, missed, read_kb, broken, worst_ms, there, waves, used, no_place;
};
void game_waves_stats(GameWaves* out);

const short* game_cutoffs(void);                                   // JASCalc's table: 128 filters of 4
unsigned game_biquad(const short* k);
unsigned game_fir(const short* k);
const float* game_curve(int kind);                                 // 17 values

// JASOscillator alone, on `points`, one value for each step.
void game_envelope(const void* points, int in_sequence, float* values, int count);
}
