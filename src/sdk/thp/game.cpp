// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's THPSimplePlayerWrapper, written anew on player.h (G15). The class keeps its layout and its functions, because
// MoviePlayerSimple drives it: open, wait for _9, give it memory, preload, then once in each step decode(), and drawCurrentFrame() for
// each picture. Inside, the Wii's way of keeping time is gone: there sound and pictures each ran at their own speed and hoped to stay
// together, and a movie that didn't open, or whose file was damaged, was waited for without end.
#include "gxb/clock.h"
#include "gxb/frame.h"
#include "gxb/game_audio.h"
#include "gxb/movie.h"
#include "sdk/thp/player.h"
#include "sdk/thp/sound.h"

#include "Game/Screen/THPSimplePlayerWrapper.hpp"

using gxb::thp::player;
using gxb::thp::State;

THPSimplePlayerStaticAudio THPSimplePlayerWrapper::mStaticAudioPlayer;
THPSimplePlayerWrapper* THPSimplePlayerStaticAudio::mPlayer;

extern "C" unsigned char SCGetSoundMode();

namespace {

constexpr float kStep = 1001.0f / 60000;

// The volume glides: the game says how loud, 0 to 127, and in how many ms.
struct {
    float now, to, each;  // a step
} volume;

void say_volume() {
    const float part = volume.now / 127;
    const float players = gxbVolumes.music > gxbVolumes.effects ? gxbVolumes.music : gxbVolumes.effects;  // there is both in a movie
    gxb::thp::sound.volume = part * part * players;  // the Wii's table is this square
}

}  // namespace

extern "C" int gxb_movie_reads(void) { return player.reads(); }
extern "C" int gxb_movie_gone(void) { return player.state == State::kGone; }
extern "C" BOOL THPInit(void) { return TRUE; }

THPSimplePlayerStaticAudio::THPSimplePlayerStaticAudio() {}

THPSimplePlayerWrapper::THPSimplePlayerWrapper(const char* name) : NerveExecutor(name), _8(0), _9(0), mOpen(0) {}

bool THPSimplePlayerWrapper::init(s32) {
    _8 = 1;
    return true;
}

void THPSimplePlayerWrapper::quit() {
    if (_8) loadStop(), close();
    while (player.reads()) gxb_frame_rest();  // the heap goes next
    _8 = 0;
}

bool THPSimplePlayerWrapper::open(const char* path) {
    if (!_8 || !player.open(path)) return false;
    _9 = 0, mOpen = 1;
    volume.now = volume.to = 127, volume.each = 0;
    gxb::thp::sound.mono = SCGetSoundMode() == 0;
    say_volume();
    return true;
}

// In every step, from MoviePlayerSimple::control(): the class's own steps were nerves.
s32 THPSimplePlayerWrapper::decode(s32) {
    if (!mOpen) return 2;
    if (volume.now != volume.to) {
        volume.now += volume.each;
        if ((volume.each > 0) == (volume.now > volume.to)) volume.now = volume.to;
    }
    say_volume();
    player.step(gxb_time_ns());
    if (player.state == State::kOpen && !_9) {
        const gxb::thp::Info& info = player.info();
        mVideoInfo.xSize = static_cast<u32>(info.width), mVideoInfo.ySize = static_cast<u32>(info.height), mVideoInfo.videoType = 0;
        mHeader.frameRate = info.rate, mHeader.numFrames = info.frames;
        _9 = 1;
    }
    return 0;
}

u32 THPSimplePlayerWrapper::calcNeedMemory() { return _9 ? player.memory() : 0; }

bool THPSimplePlayerWrapper::setBuffer(u8* memory) {
    if (!_9 || !memory) return false;
    player.begin(memory);
    return true;
}

bool THPSimplePlayerWrapper::preLoad(s32) { return true; }  // it began with the memory. No movie of the game plays round and round
bool THPSimplePlayerWrapper::isPreLoading() const { return player.state == State::kPlaying && player.picture() < 0 && player.movie.waiting(); }

// Afterwards the memory may be freed, once gxb_movie_reads() says so too.
bool THPSimplePlayerWrapper::loadStop() {
    if (!mOpen) return false;
    player.stop();
    return true;
}

bool THPSimplePlayerWrapper::close() {
    const bool was = mOpen;
    mOpen = _9 = 0;
    return was;
}

s32 THPSimplePlayerWrapper::getUseTextureCount() const { return 1; }

s32 THPSimplePlayerWrapper::drawCurrentFrame(GXRenderModeObj* mode, u32 x, u32 y, u32 width, u32 height) {
    // What is drawn now is seen when the steps have run that follow it.
    const int steps = gxb_frame_last_steps();
    const int frame = player.due(gxb_time_ns(), kStep * static_cast<float>(steps < 1 ? 1 : steps > 2 ? 2 : steps));
    if (frame >= 0) {
        player.decode(frame);
    }
    if (player.picture() < 0) return -1;
    const GxbTexture* const t = player.textures();
    const auto image = [t](int i) { return reinterpret_cast<u8*>(const_cast<GxbTexture*>(t + i)); };
    THPGXYuv2RgbSetup(mode);
    THPGXYuv2RgbDraw(image(0), image(1), image(2), static_cast<s16>(x), static_cast<s16>(y), t->src_width, t->src_height, static_cast<s16>(width),
                     static_cast<s16>(height));
    THPGXRestore();
    return player.picture();
}

bool THPSimplePlayerWrapper::getVideoInfo(THPVideoInfo* info) const {
    if (!_9) return false;
    *info = mVideoInfo;
    return true;
}
f32 THPSimplePlayerWrapper::getFrameRate() const { return _9 ? mHeader.frameRate : 0.0f; }
s32 THPSimplePlayerWrapper::getTotalFrame() const { return _9 ? static_cast<s32>(mHeader.numFrames) : 0; }

bool THPSimplePlayerWrapper::setVolume(s32 to, s32 ms) {
    if (!mOpen) return false;
    volume.to = static_cast<float>(to < 0 ? 0 : to > 127 ? 127 : to);
    if (ms > 0) volume.each = (volume.to - volume.now) * 16.7f / static_cast<float>(ms);
    else volume.now = volume.to;
    say_volume();
    return true;
}

void THPSimplePlayerWrapper::setUnpauseFrameFlag() {}  // the sound notices by itself when the steps stop, and when they go on
