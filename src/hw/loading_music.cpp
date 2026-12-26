// SPDX-License-Identifier: GPL-3.0-only
//
// See loading_music.h. Two voices, left and right, go round and round in a ring of two rows, and whenever one row is over the disk
// writes the next one over it. The ring is in the game's sample memory, which is there anyway and which nobody uses before the game starts.
//
// While it plays, the check of the files wants the disk all the time. So the rows are large: 4.8 seconds each at 48,000 Hz, for one move
// of the disk's head there and one back. If the program stands still for longer, because the disk does, the ring repeats.
#include "hw/loading_music.h"

#include <stdint.h>
#include <string.h>

#include <xtl.h>
#include <xboxkrnl/xboxkrnl.h>

#include "gxb/audio.h"
#include "gxb/clock.h"
#include "gxb/game_audio.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "sdk/ax/aram.h"

namespace gxb::splash::music {
namespace {

// As in tools/loading_music.py
struct Head {
    char name[8];
    uint32_t rate, row, rows;  // Hz, bytes of one side in a row, how many rows
};
constexpr uint32_t kSector = 512, kRow = 129024;
static_assert(kRow % kSector == 0 && kRow % GXB_ADPCM_BLOCK_BYTES == 0);

constexpr uint32_t kRing = GXB_ARAM_RESERVED, kRingBytes = 4 * kRow;  // left, left, right, right
static_assert(kRing % kSector == 0 && kRing + kRingBytes <= GXB_MEM_ARAM_BYTES);

// Of full scale, 10 dB down: a finished song is as loud as it can be, and this one is for the background
constexpr float kLoudest = 0.32f * 65536;

struct State {
    HANDLE file;
    uint32_t rows, next;     // the row that is read next
    int voices[2];
    int half;                // of the ring: where the chip was
    float level, towards;    // 0 to 1
    GxbSound sound;
    bool asked, on;
} s;

bool read(uint32_t at, uint32_t to, uint32_t bytes) {
    // The disk writes to memory by itself, past the CPU's cache, which holds nothing of the sample memory
    IO_STATUS_BLOCK status = {};
    LARGE_INTEGER offset;
    offset.QuadPart = at;
    const NTSTATUS result = NtReadFile(s.file, nullptr, nullptr, nullptr, &status, gxbAramBlock() + to, bytes, &offset);
    return result >= 0 && status.Information == bytes;
}

bool read_row(int half) {
    const uint32_t at = kSector + s.next * 2 * kRow, to = kRing + static_cast<uint32_t>(half) * kRow;
    s.next = s.next + 1 == s.rows ? 0 : s.next + 1;
    return read(at, to, kRow) && read(at + kRow, to + 2 * kRow, kRow);
}

bool start() {
    Head head;
    if (!read(0, kRing, kSector)) return false;
    gxbAramRead(kRing, &head, sizeof head);
    if (memcmp(head.name, "GXMUSIC1", sizeof head.name) || head.row != kRow || head.rate < 8000 || head.rate > 48000 || !head.rows ||
        head.rows > 0x7FFFFFFF / (2 * kRow) || GetFileSize(s.file, nullptr) != kSector + head.rows * 2 * kRow) {
        return false;
    }
    s.rows = head.rows;
    if (!read_row(0) || !read_row(1)) return false;
    s.sound = {static_cast<unsigned short>((static_cast<uint64_t>(head.rate) * 0x1000 * GXB_AUDIO_RATE_DEN + GXB_AUDIO_RATE_NUM / 2) / GXB_AUDIO_RATE_NUM), 0, 0, 0};
    for (uint32_t side = 0; side < 2; ++side) {
        const GxbWave wave = {kRing + side * 2 * kRow, 2 * kRow, 0, 0, 2 * kRow};
        s.voices[side] = gxb_audio_start_together(&wave, &s.sound);
    }
    gxb_audio_work();
    return s.voices[0] >= 0 && s.voices[1] >= 0;
}

}  // namespace

void play() {
    if (s.asked) return;
    s = State{};
    s.asked = true;
    s.voices[0] = s.voices[1] = -1;
    if (gxbVolumes.music <= 0) return;
    s.file = CreateFileA("D:\\LOADING.GXM", GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_NO_BUFFERING, nullptr);
    if (s.file == INVALID_HANDLE_VALUE) {
        gxb_log("loading music: no LOADING.GXM, so there is none");
        return;
    }
    if (!gxbAudioStart()) return;  // it has said why
    s.on = start();
    s.towards = 1;
    if (s.on) gxb_log("loading music: %u pieces", static_cast<unsigned>(s.rows));
    else gxb_log("loading music: LOADING.GXM can't be used. Make it again with tools/loading_music.py");
}

void work(float seconds) {
    if (!s.on) return;
    const float step = seconds / (s.towards > s.level ? kFadeIn : kFadeOut);
    if (s.level < s.towards) s.level = s.level + step < s.towards ? s.level + step : s.towards;
    if (s.level > s.towards) s.level = s.level - step > s.towards ? s.level - step : s.towards;
    const int place = gxb_audio_place(s.voices[0]);
    const int half = place < 0 ? s.half : place / static_cast<int>(kRow) & 1;
    if (half != s.half && s.level > 0) {
        if (!read_row(s.half)) {
            gxb_log("loading music: the disk can't read it. Silent from here on");
            s.level = s.towards = 0;
        }
        s.half = half;
    }
    // As loud as asked for, times itself: ears hear even steps then
    const float volume = kLoudest * gxbVolumes.music * s.level * s.level;
    for (int side = 0; side < 2; ++side) {
        s.sound.left = side ? 0 : static_cast<unsigned short>(volume);
        s.sound.right = side ? static_cast<unsigned short>(volume) : 0;
        gxb_audio_set(s.voices[side], &s.sound);
    }
    gxb_audio_work();
}

void fade_out() { s.towards = 0; }
bool playing() { return s.on && s.level > 0; }

void close() {
    if (!s.asked) return;
    if (gxb_audio_is_open()) {
        for (const int voice : s.voices) gxb_audio_stop(voice);
        // The chip needs some milliseconds. A voice that takes too long is left out by gxb/audio_core.h, and must not hold up the game
        const uint64_t since = gxb_time_ns();
        while ((gxb_audio_resting(s.voices[0]) || gxb_audio_resting(s.voices[1])) && gxb_time_ns() - since < 300000000u) {
            Sleep(1);
            gxb_audio_work();
        }
        if (s.on) gxbAramClear(kRing, kRingBytes);
    }
    if (s.file && s.file != INVALID_HANDLE_VALUE) CloseHandle(s.file);
    s = State{};
    s.asked = true;
}

}  // namespace gxb::splash::music
