// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdk/thp/movie.h"

namespace gxb::thp {
namespace {

using u8 = unsigned char;

unsigned be32(const u8* p) { return static_cast<unsigned>(p[0]) << 24 | static_cast<unsigned>(p[1]) << 16 | static_cast<unsigned>(p[2]) << 8 | p[3]; }
short be16(const u8* p) { return static_cast<short>(p[0] << 8 | p[1]); }

constexpr unsigned kSoundHead = 80;  // two numbers, eight pairs of factors for each side, two samples before the first for each
constexpr unsigned kMostFrames = 32000;  // 9 minutes at 59.94; positions are kept in 65536ths

unsigned adpcm_bytes(unsigned samples) { return (samples + 13) / 14 * 8; }

}  // namespace

const char* read_head(const u8* head, unsigned file_bytes, Info& info) {
    __builtin_memset(&info, 0, sizeof info);
    if (__builtin_memcmp(head, "THP\0", 4) != 0) return "it isn't a movie";
    if (be32(head + 4) != 0x11000) return "it is a movie of another version";
    info.buffer_bytes = be32(head + 8);
    const unsigned rate = be32(head + 16);
    __builtin_memcpy(&info.rate, &rate, 4);
    info.frames = be32(head + 20);
    info.first_bytes = be32(head + 24);
    info.parts_at = be32(head + 32);
    info.first_at = be32(head + 40);
    if (!(info.rate >= 1 && info.rate <= 120)) return "it has a strange number of pictures a second";
    if (!info.frames || info.frames > kMostFrames) return "it has a strange number of frames";
    if (info.buffer_bytes < 16 || info.buffer_bytes > file_bytes || info.first_bytes > info.buffer_bytes) return "its frames have a strange size";
    if (info.parts_at > file_bytes || file_bytes - info.parts_at < 32) return "what it consists of isn't in it";
    if (info.first_at > file_bytes || file_bytes - info.first_at < info.first_bytes) return "its first frame isn't in it";
    return nullptr;
}

const char* read_parts(const u8* parts, unsigned bytes, Info& info) {
    if (bytes < 32) return "what it consists of isn't in it";
    const unsigned count = be32(parts);
    if (count < 1 || count > 2 || parts[4] != 0 || (count == 2 && parts[5] != 1)) return "it doesn't consist of pictures and sound";
    const unsigned width = be32(parts + 20), height = be32(parts + 24);
    if (!width || !height || width > 1024 || height > 1024 || width % 16 || height % 16) return "its pictures have a strange size";
    info.width = static_cast<int>(width), info.height = static_cast<int>(height);
    info.parts = static_cast<int>(count);
    if (count == 1) return nullptr;
    if (bytes < 48) return "what it says of its sound isn't in it";
    const unsigned channels = be32(parts + 32), hertz = be32(parts + 36), tracks = be32(parts + 44);
    if (channels < 1 || channels > 2 || hertz < 8000 || hertz > 48000 || tracks < 1 || tracks > 16) return "its sound is of a strange kind";
    info.channels = static_cast<int>(channels), info.hertz = static_cast<int>(hertz), info.tracks = static_cast<int>(tracks);
    return nullptr;
}

void Movie::start(const Info& info, unsigned file_bytes, u8* buffers) {
    __builtin_memset(static_cast<void*>(this), 0, sizeof *this);
    info_ = info;
    buffers_ = buffers;
    room_ = (info.buffer_bytes + 31) & ~31u;
    file_ = file_bytes;
    at_ = info.first_at, bytes_ = info.first_bytes;
    end_ = info.frames;
    waiting_ = true;
    pace_ = static_cast<unsigned>(info.rate * (65536.0f * 1001 / 60000) + 0.5f);
}

// --- reading ------------------------------------------------------------------------------------------------------------------

bool Movie::next_read(Read* read) {
    const unsigned oldest = has_sound() && sound_plays_ && heard_ < shown_ ? heard_ : shown_;
    if (reading_ || read_ >= end_) return false;
    const unsigned there = read_ - oldest;
    if (there >= kBuffers) filling_ = false;
    else if (there <= kBuffers - kBurst || waiting_) filling_ = true;
    if (!filling_) return false;
    reading_ = true;
    *read = {buffer(read_), at_, bytes_};
    return true;
}

void Movie::read_done(bool good) {
    reading_ = false, waited_ = 0;
    if (read_ >= end_) return;
    const unsigned head = 8 + 4 * static_cast<unsigned>(info_.parts);
    if (!good || bytes_ < head) {
        end_ = read_, cut_ = true, waiting_ = false;
        return;
    }
    const u8* const p = buffer(read_);
    Frame& f = frames_[read_ % kBuffers];
    f.picture = head, f.picture_bytes = be32(p + 8);
    unsigned left = bytes_ - head;
    // A frame that says more than it has: without the picture, or without the sound
    if (f.picture_bytes > left) f.picture_bytes = 0, left = 0;
    left -= f.picture_bytes;
    f.sound = head + f.picture_bytes, f.sound_bytes = info_.parts == 2 ? be32(p + 12) : 0;
    if (f.sound_bytes > left) f.sound_bytes = 0;

    const unsigned next = be32(p);
    at_ += bytes_, bytes_ = next;
    if (read_ + 1 != info_.frames && (next < head || next > info_.buffer_bytes || at_ > file_ || next > file_ - at_)) {
        end_ = read_ + 1, cut_ = true;
    }
    read_ = read_ + 1;
    const unsigned from = has_sound() && sound_plays_ && heard_ > shown_ ? heard_ : shown_;
    if (waiting_ && (read_ >= end_ || read_ - from >= kReady)) waiting_ = false;
}

// --- the sound ------------------------------------------------------------------------------------------------------------------

void Movie::begin_sound() {
    const Frame& f = frames_[heard_ % kBuffers];
    const u8* const p = buffer(heard_) + f.sound;
    taken_ = 0;
    samples_ = 0;
    silent_ = false;
    if (f.sound_bytes >= kSoundHead) {
        const unsigned right = be32(p), samples = be32(p + 4), rest = f.sound_bytes - kSoundHead;
        const bool two = info_.channels == 2;
        if (samples && samples <= 48000 && adpcm_bytes(samples) <= rest && (!two || (right <= rest && adpcm_bytes(samples) <= rest - right))) samples_ = samples;
        for (int side = 0; side < 2; ++side) {
            Side& s = sides_[side];
            const int from = two ? side : 0;
            for (int i = 0; i < 16; ++i) s.c[i / 2][i & 1] = be16(p + 8 + from * 32 + i * 2);
            s.y1 = be16(p + 72 + from * 4), s.y2 = be16(p + 74 + from * 4);
            s.data = p + kSoundHead + (from ? right : 0);
        }
    }
    if (samples_) return;
    // It takes its time all the same.
    ++counts.bad_sound;
    silent_ = true;
    samples_ = static_cast<unsigned>(static_cast<float>(info_.hertz) / info_.rate) + 1;
}

// Sample n of a frame: 14 in 8 bytes, the first of which says how loud they are and which two factors they go by
inline int Movie::next(Side& s, unsigned n) {
    const unsigned place = n % 14;
    if (!place) s.head = *s.data++;
    const int code = place & 1 ? static_cast<int>(static_cast<unsigned>(*s.data++) << 28) >> 28 : static_cast<signed char>(*s.data) >> 4;
    const short* const c = s.c[s.head >> 4 & 7];
    const unsigned sum = static_cast<unsigned>(c[0] * s.y1) + static_cast<unsigned>(c[1] * s.y2) + (static_cast<unsigned>(code) << (s.head & 15) << 11) + 1024;
    int v = static_cast<int>(sum) >> 11;
    v = v < -32768 ? -32768 : v > 32767 ? 32767 : v;
    s.y2 = s.y1, s.y1 = v;
    return v;
}

void Movie::take(short* left, short* right, int count) {
    while (count) {
        if (waiting_ || heard_ >= read_ || heard_ >= end_) {
            if (heard_ >= read_ && read_ < end_) waiting_ = true;
            __builtin_memset(left, 0, static_cast<unsigned>(count) * 2);
            __builtin_memset(right, 0, static_cast<unsigned>(count) * 2);
            return;
        }
        if (!samples_) begin_sound();
        const int here = static_cast<int>(samples_ - taken_) < count ? static_cast<int>(samples_ - taken_) : count;
        if (silent_) {
            __builtin_memset(left, 0, static_cast<unsigned>(here) * 2);
            __builtin_memset(right, 0, static_cast<unsigned>(here) * 2);
        } else {
            for (int i = 0; i < here; ++i) left[i] = static_cast<short>(next(sides_[0], taken_ + static_cast<unsigned>(i)));
            if (info_.channels == 2) {
                for (int i = 0; i < here; ++i) right[i] = static_cast<short>(next(sides_[1], taken_ + static_cast<unsigned>(i)));
            } else {
                __builtin_memcpy(right, left, static_cast<unsigned>(here) * 2);
            }
        }
        taken_ += static_cast<unsigned>(here);
        left += here, right += here, count -= here;
        if (taken_ == samples_) samples_ = taken_ = 0, heard_ = heard_ + 1;
    }
}

unsigned Movie::sound_at() const { return heard_ * 256 + (samples_ ? taken_ * 256 / samples_ : 0); }

// --- the picture ----------------------------------------------------------------------------------------------------------------

bool Movie::step() {
    if (position_ >> 16 >= end_) return false;
    if (waiting_) return ++waited_ < kPatience;
    // The first picture stays until its sound is on its way through the chip, for half a second at most.
    if (has_sound() && sound_plays_ && !heard_any_) {
        if (++before_sound_ < 30) return true;
        sound_plays_ = false;  // so that the frames don't wait for it either
    }
    position_ += pace_;
    const unsigned frame = position_ >> 16;
    if (frame >= end_) return false;
    if (frame >= read_) {
        position_ = (read_ << 16) - 1;
        waiting_ = true, waited_ = 0;
        ++counts.waits;
    }
    // Nobody draws: what is past goes, so that reading goes on.
    if (frame > shown_ + 4) counts.dropped += frame - 1 - shown_, shown_ = frame - 1;
    if (!sound_plays_ && heard_ < shown_) heard_ = shown_, samples_ = taken_ = 0;
    return true;
}

void Movie::follow(unsigned heard) {
    heard_any_ = true;
    if (waiting_ || heard >> 8 >= end_) return;
    const int off = static_cast<int>((heard << 8) - position_);
    if (off <= 49152 && off >= -49152) return;
    const int whole = (off + 32768) >> 16;
    if (whole < 0) counts.held += static_cast<unsigned>(-whole);
    unsigned to = position_ + static_cast<unsigned>(whole) * 65536;
    if (static_cast<int>(to) < 0) to = position_ & 0xFFFF;
    const unsigned most = (read_ << 16) - 1;
    position_ = to < most ? to : most;
}

int Movie::due() const {
    if (!read_) return -1;
    unsigned frame = position_ >> 16;
    if (frame >= read_) frame = read_ - 1;
    return frame >= shown_ ? static_cast<int>(frame) : -1;
}

const u8* Movie::picture(int frame, unsigned* bytes) const {
    const Frame& f = frames_[frame % kBuffers];
    *bytes = f.picture_bytes;
    return buffer(static_cast<unsigned>(frame)) + f.picture;
}

void Movie::shown(int frame) {
    counts.dropped += static_cast<unsigned>(frame) - shown_;
    shown_ = static_cast<unsigned>(frame) + 1;
}

}  // namespace gxb::thp
