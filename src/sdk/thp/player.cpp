// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdk/gx/backend.h"  // first: it has types of its own for what the game's headers call otherwise

#include "sdk/thp/player.h"

#include "gxb/audio.h"
#include "gxb/clock.h"
#include "gxb/gpu.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/pack.h"
#include "sdk/thp/picture.h"
#include "sdk/thp/sound.h"

extern "C" {
int OSDisableInterrupts(void);
int OSRestoreInterrupts(int on);
void gxb_frame_rest(void);
void DCStoreRange(void* start, unsigned long bytes);
}

namespace gxb::thp {
namespace {

GxbPackFile file;
GxbPackRead read;
volatile bool reading;  // `read` belongs to the pack's reader
alignas(32) unsigned char start_of_file[64];
Info opened;  // what its file says
enum { kFirst, kHead, kParts, kFrames, kNothing } stage = kNothing;  // kFirst: a read for the last movie is still under way

constexpr int kPatience = Movie::kPatience;     // steps in which the first bytes must come

unsigned up(unsigned n, unsigned to) { return (n + to - 1) & ~(to - 1); }
unsigned pitch_of(int width) { return up(static_cast<unsigned>(width), 64); }  // of a texture that isn't swizzled

void ended(GxbPackRead*);

void ask(void* to, unsigned at, unsigned bytes) {
    read = GxbPackRead();
    read.sector = file.sector, read.offset = at;
    read.to = to, read.size = bytes;
    read.priority = GXB_PACK_STREAM;
    read.may_fail = 1;
    read.done = ended;
    reading = true;
    gxb_pack_read(&read);
}

// How long pictures waited until the chip was done with the one before, for the log
struct {
    unsigned count, worst_us;
} waits;

// The one set of textures is written again for each picture. The last one was drawn a picture ago, so this rarely waits, and never for
// anything but that.
void wait_for_chip(const void* pixels, unsigned bytes) {
    unsigned fence = 0;
    const int on = OSDisableInterrupts();
    const gxb::gx::LetGo state = gxb::gx::gx_let_go(pixels, bytes, gxb_gpu_address(pixels), &fence);
    OSRestoreInterrupts(on);
    if (state != gxb::gx::LET_GO_WAIT) return;  // BUSY is for other threads than the one that draws
    const unsigned long long from = gxb_time_ns();
    while (!gxb::gx::gx_passed(fence)) gxb_frame_rest();
    const unsigned us = static_cast<unsigned>((gxb_time_ns() - from) / 1000);
    ++waits.count;
    if (us > waits.worst_us) waits.worst_us = us;
}

void gone(const char* why) {
    gxb_log("[movie] %s", why);
    player.state = State::kGone;
    stage = kNothing;
}

// With interrupts off
void go_on() {
    Read next;
    if (reading) return;
    if (stage == kFirst) stage = kHead, ask(start_of_file, 0, sizeof start_of_file);
    else if (stage == kFrames && player.movie.next_read(&next)) ask(next.to, next.at, next.bytes);
}

// On the pack's thread. The next read is asked for at once, before any other load gets its turn.
void ended(GxbPackRead*) {
    const int on = OSDisableInterrupts();
    reading = false;
    const bool good = read.state == GXB_PACK_DONE;
    const char* wrong = good ? nullptr : "it can't be read";
    if (stage == kHead) {
        if (!wrong) wrong = read_head(start_of_file, file.size, opened);
        if (!wrong) {
            const unsigned rest = file.size - opened.parts_at;
            stage = kParts;
            ask(start_of_file, opened.parts_at, rest < kPartsBytes ? rest : kPartsBytes);
        } else {
            gone(wrong);
        }
    } else if (stage == kParts) {
        if (!wrong) wrong = read_parts(start_of_file, read.size, opened);
        if (wrong) gone(wrong);
        else stage = kNothing, player.state = State::kOpen;
    } else if (stage == kFrames) {
        player.movie.read_done(good);  // the movie ends when it has played what is there
    }
    go_on();
    OSRestoreInterrupts(on);
}

}  // namespace

Player player;

bool Player::open(const char* path) {
    if (state != State::kNone) return false;
    opening_ = 0, picture_ = -1;
    gxb_log("[movie] %s", path);
    if (!gxb_pack_find(path, &file)) return gone("it isn't in the pack"), true;
    if (file.size < sizeof start_of_file) return gone("it is too short"), true;
    const int on = OSDisableInterrupts();
    state = State::kOpening;
    stage = kFirst;
    go_on();
    OSRestoreInterrupts(on);
    return true;
}

bool Player::reads() const { return reading; }

void poll() {
    const int on = OSDisableInterrupts();
    go_on();
    OSRestoreInterrupts(on);
}

const Info& Player::info() const { return opened; }

// The frames, then the brightness, the colors, the records of the three and the decoder's tables
unsigned Player::pixel_bytes() const {
    const unsigned height = static_cast<unsigned>(opened.height);
    return pitch_of(opened.width) * height + pitch_of(opened.width / 2) * height;
}
unsigned Player::memory() const {
    return up(opened.buffer_bytes, 32) * Movie::kBuffers + 96 + pixel_bytes() + 3 * sizeof(GxbTexture) + kPictureWork;
}

void Player::set_textures(unsigned gpu) {
    for (int i = 0; i < 3; ++i) {
        const int width = i ? opened.width / 2 : opened.width, height = i ? opened.height / 2 : opened.height;
        GxbTexture& t = textures_[i];
        __builtin_memset(&t, 0, sizeof t);
        t.magic = GXB_TEX_MAGIC, t.version = GXB_TEX_VERSION, t.levels = 1;
        t.flags = GXB_TEX_LINEAR | GXB_TEX_HAS_ALPHA;
        t.nv_format = 0x00011B29;  // 2D, rows one after another, 8 bits that stand for all four channels: GX's I8
        t.nv_control1 = pitch_of(width) << 16;
        t.nv_image_rect = static_cast<unsigned>(width << 16 | height);
        t.rt_gpu_address = gpu;
        t.src_width = t.width = static_cast<unsigned short>(width);
        t.src_height = t.height = static_cast<unsigned short>(height);
        t.gx_format = 1, t.gx_palette = 0xFF;
        gpu += pitch_of(width) * static_cast<unsigned>(height);
    }
}

void Player::begin(unsigned char* memory) {
    if (state != State::kOpen) return;
    unsigned char* at = memory + up(opened.buffer_bytes, 32) * Movie::kBuffers;
    at += -reinterpret_cast<__UINTPTR_TYPE__>(at) & 127;  // where a texture may begin
    planes_ = at;
    at += pixel_bytes();
    textures_ = reinterpret_cast<GxbTexture*>(at);
    work_ = at + 3 * sizeof(GxbTexture);
    set_textures(gxb_gpu_address(planes_));
    const unsigned bright = pitch_of(opened.width) * static_cast<unsigned>(opened.height);
    __builtin_memset(planes_, 0, bright);  // black, for a first picture that is damaged
    __builtin_memset(planes_ + bright, 128, pixel_bytes() - bright);
    picture_ = -1, bad_ = 0;
    waits = {};
    movie.start(opened, file.size, memory);
    gxb_log("[movie] %d x %d, %u pictures, %d in 1,000 s, sound: %d x %d Hz", opened.width, opened.height, opened.frames, static_cast<int>(opened.rate * 1000 + 0.5f),
            opened.channels, opened.hertz);
    gxb_log("[movie] uses %u bytes of its heap, frames of %u at most", this->memory(), opened.buffer_bytes);
    const int on = OSDisableInterrupts();
    movie.sound_plays(movie.has_sound() && gxb_audio_is_open());
    state = State::kPlaying;
    stage = kFrames;
    ++sound.serial;
    sound.movie = &movie;
    OSRestoreInterrupts(on);
    poll();
}

void Player::step(unsigned long long now) {
    poll();
    if (state == State::kOpening && ++opening_ > kPatience) gone("the drive says nothing");
    if (state != State::kPlaying) return;
    sound.step = now;
    const int on = OSDisableInterrupts();
    const bool more = movie.step();
    OSRestoreInterrupts(on);
    if (more) return;
    if (movie.waiting()) gxb_log("[movie] the drive says nothing for %d s", kPatience / 60);
    else if (movie.cut()) gxb_log("[movie] its file is damaged from here on");
    state = State::kGone;
}

int Player::due(unsigned long long now, float delay) {
    if (state != State::kPlaying) return -1;
    unsigned where;
    const bool heard = sound_heard(now, &where);
    const int on = OSDisableInterrupts();
    if (heard) movie.follow(where + static_cast<unsigned>(delay * opened.rate * 256));
    const int frame = movie.due();
    OSRestoreInterrupts(on);
    return frame;
}

void Player::decode(int frame) {
    wait_for_chip(planes_, pixel_bytes());
    unsigned bytes;
    const unsigned char* const from = movie.picture(frame, &bytes);
    const unsigned bright = pitch_of(opened.width) * static_cast<unsigned>(opened.height), color = pitch_of(opened.width / 2);
    unsigned char* const u = planes_ + bright;
    const Planes to = {planes_, u, u + color * static_cast<unsigned>(opened.height / 2), static_cast<int>(pitch_of(opened.width)), static_cast<int>(color)};
    const char* const wrong = decode_picture(from, bytes, opened.width, opened.height, to, work_);
    if (wrong && !bad_++) gxb_log("[movie] picture %d: %s; logged once", frame, wrong);
    DCStoreRange(planes_, pixel_bytes());
    gxb::gx::gx_data_written();  // the game has drawn in this picture already, and shows the movie's in the same one
    picture_ = frame;
    const int on = OSDisableInterrupts();
    movie.shown(frame);
    OSRestoreInterrupts(on);
}

void Player::stop() {
    if (state == State::kNone) return;
    const int on = OSDisableInterrupts();
    stage = kNothing;
    sound.movie = nullptr;
    if (reading) gxb_pack_cancel(&read);
    OSRestoreInterrupts(on);
    if (picture_ >= 0) {
        const Movie::Counts& c = movie.counts;
        gxb_log("[movie] over after picture %d: dropped=%u held=%u waits=%u bad=%u bad_sound=%u", picture_, c.dropped, c.held, c.waits, bad_, c.bad_sound);
        if (waits.count) gxb_log("[movie] %u pictures waited for the graphics chip, %u us at most", waits.count, waits.worst_us);
    }
    if (picture_ >= 0) gxb_gpu_let_go(planes_, static_cast<long>(pixel_bytes() + 3 * sizeof(GxbTexture)));
    picture_ = -1;
    state = State::kNone;
}

}  // namespace gxb::thp
