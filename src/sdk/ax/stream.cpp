// SPDX-License-Identifier: GPL-3.0-or-later
//
// Streamed music: the game's JASAramStream, written anew for the chip and a hard disk (A03). The class keeps its layout and what
// it promises, because JAIStream drives it and AudBgmTempoAdjuster reads the place out of it. Inside, nothing is left of the
// Wii's: there a second thread read blocks through a queue shared with all other sound files, moved the end of the ring around, and
// one read error stopped all music until the console was switched off.
//
// A stream has a ring at the end of the sample memory, which its voices play round and round. The ring is cut into rows: one block of each
// channel, 17,920 samples. Row n of the music goes to place n % rows. Everything is done here in the audio thread, a little in each
// step: find out where the chip is, silence the row that it has left, ask for the next one, copy it when it has come. The disk
// reads into one buffer of ours, so whoever gets a ring next never finds somebody else's data coming in.
//
// Why it can't get stuck and can't repeat old music:
// - Behind the last row that has been read lies a silent one.
// - Before the chip gets there, the voices are held, and go on once there is music for two seconds again.
// - A row that can't be read is silence. After a few in a row the stream ends, as if it had been stopped.
// docs/audio.md, "Streams".
#include "gxb/game_audio.h"
#include "gxb/log.h"
#include "gxb/pack.h"
#include "sdk/ax/aram.h"
#include "sdk/ax/steps.h"
#include "sdk/ax/waves.h"

#include "JSystem/JAudio2/JASAiCtrl.hpp"
#include "JSystem/JAudio2/JASAramStream.hpp"
#include "JSystem/JAudio2/JASChannel.hpp"
#include "JSystem/JAudio2/JASCriticalSection.hpp"
#include "JSystem/JAudio2/JASDSPInterface.hpp"
#include "JSystem/JAudio2/JASDriverIF.hpp"
#include "JSystem/JAudio2/JASHeapCtrl.hpp"
#include "JSystem/JKernel/JKRSolidHeap.hpp"
#include <cstring>
#include <revolution/dvd.h>

JASTaskThread* JASAramStream::sLoadThread;
u8* JASAramStream::sReadBuffer;
u32 JASAramStream::sBlockSize;
u32 JASAramStream::sChannelMax;

namespace {

constexpr int kPlayers = 2;  // JAUStreamStaticAramMgr_<2>
constexpr int kSides = JASAramStream::CHANNEL_MAX;

// Rows that must be there before a stream begins, or goes on after it ran dry: 2.24 s.
constexpr s32 kReady = 4;
// The chip may be this far behind the place we think it is at, in samples: a row isn't touched before. 50 ms.
constexpr s32 kBehind = 1600;
// And this far ahead: the voices are held before the end of the last row. 32 ms.
constexpr s32 kAhead = 1024;

// How often something is tried. The pack's reader tries four times itself in each. A row has to come soon, a stream that hasn't
// begun can wait.
constexpr int kRowTries = 2, kHeaderTries = 3;
constexpr u32 kRowWait = 100, kHeaderWait = 400;  // steps in between: 0.25 s and 1 s
constexpr int kHopeless = 8;       // silent rows one after another, then the stream ends

// Why the voices are held: bits of JASAramStream::_0AE, which JAIStream::isPaused() looks at.
enum : u8 { kByGame = 1, kDry = 2 };

struct Player {
    JASAramStream* stream;  // null: nobody's
    enum State : u8 { kHeader, kFilling, kPrepared, kPlaying, kEnding } state;
    bool loop;
    bool over;              // ends as soon as its voices are off
    bool settled;           // the chip has told where it began
    u32 sector, bytes;      // the file
    u32 stride;             // bytes from one row to the next in the file
    s32 ring;               // rows in the ring
    s32 first, last;        // rows of the music: where a loop goes back to, and the last one
    // Counted from the start of the stream. With a loop they go on and on: 24 days until 31 bits are full.
    s32 filled, silenced;   // rows
    long long position;     // samples
    u32 place;              // sample in the ring, when we last looked
    int tries, silent;
    u32 wait;               // steps until the next try
    u32 asked;              // the step in which the read began
    JASDsp::TChannel* dsp[kSides];
    int where;              // which of the two rings
};
Player players[kPlayers];

// One read at a time, for both streams.
GxbPackRead read;
Player* reader;  // whose it is; null: free, or given up and still coming in
bool reading;

GxbStreamStats stats;
u32 now_step() { return JASDriver::getSubFrameCounter(); }

u32 row_samples() { return JASAramStream::sBlockSize / GXB_ADPCM_BLOCK_BYTES * GXB_ADPCM_BLOCK_SAMPLES; }

Player* player_of(const JASAramStream* stream) {
    for (Player& p : players) {
        if (p.stream == stream) return &p;
    }
    return nullptr;
}

u32 slot(const Player& p, int side, s32 row) {
    return GXB_ARAM_STREAMS + static_cast<u32>(p.where) * GXB_STREAM_RING + JASAramStream::sBlockSize * (p.ring * side + row % p.ring);
}

// Which row of the file comes as the nth.
s32 in_file(const Player& p, s32 row) { return row <= p.last ? row : p.first + (row - p.last - 1) % (p.last - p.first + 1); }

bool complete(const Player& p) { return !p.loop && p.filled > p.last; }
long long there_is(const Player& p) { return static_cast<long long>(p.filled) * row_samples(); }

bool enough(const Player& p) {
    const s32 rows = kReady < p.ring ? kReady : p.ring - 1;
    return complete(p) || there_is(p) - p.position >= static_cast<long long>(rows - 1) * row_samples() + kBehind;
}

// The first row that may not be written yet: the one in its place in the ring isn't over.
s32 free_until(const Player& p) {
    const long long left = p.position - kBehind;
    return p.ring + (left > 0 ? static_cast<s32>(left / row_samples()) : 0);
}

// --- reading ------------------------------------------------------------------------------------------------------------------------

bool wants(const Player& p) {
    if (!p.stream || p.wait || p.state == Player::kEnding) return false;
    return p.state == Player::kHeader || (!complete(p) && p.filled < p.silenced);
}

void ask(Player& p) {
    const bool header = p.state == Player::kHeader;
    read = {};
    read.sector = p.sector;
    read.offset = header ? 0 : GXB_STREAM_SECTOR + static_cast<u32>(in_file(p, p.filled)) * p.stride;
    read.to = JASAramStream::sReadBuffer;
    read.size = header ? GXB_STREAM_SECTOR : p.stride;
    read.priority = GXB_PACK_STREAM;
    read.may_fail = 1;
    reader = &p;
    reading = true;
    p.asked = now_step();
    gxb_pack_read(&read);
}

// The one with less left goes first.
void ask_for_somebody() {
    if (reading) return;
    Player* next = nullptr;
    for (Player& p : players) {
        if (wants(p) && (!next || there_is(p) - p.position < there_is(*next) - next->position)) next = &p;
    }
    if (next) ask(*next);
}

bool take_header(Player& p) {
    const JASAramStream::Header& header = *reinterpret_cast<const JASAramStream::Header*>(JASAramStream::sReadBuffer);
    JASAramStream& s = *p.stream;
    // The format has 16 bits, and starts in front of what the struct calls so.
    const u32 format = *reinterpret_cast<const u16*>(&header._4[4]), channels = header.channels, samples = row_samples();
    const bool loop = header.loop != 0;
    if (format != GXB_ADPCM_FORMAT || !channels || channels > JASAramStream::sChannelMax || channels > kSides ||
        header.block_size != JASAramStream::sBlockSize || header._10 <= 0 || header.loop_end <= 0 || header.loop_start < 0 ||
        header.loop_start >= header.loop_end || (loop && (header.loop_start % samples || header.loop_end % samples))) {
        return false;
    }
    p.stride = gxbStreamStride(JASAramStream::sBlockSize, channels);
    p.first = static_cast<s32>(header.loop_start / samples);
    p.last = static_cast<s32>((header.loop_end - 1) / samples);
    p.loop = loop;
    p.ring = static_cast<s32>(GXB_STREAM_RING / JASAramStream::sBlockSize / channels);
    if (p.ring < 3 || p.bytes < GXB_STREAM_SECTOR || static_cast<u32>(p.last) >= (p.bytes - GXB_STREAM_SECTOR) / p.stride) return false;
    s._158 = static_cast<u16>(format);
    s.mChannelNum = static_cast<u16>(channels);
    s._164 = static_cast<u32>(header._10);
    s.mLoop = loop;
    s.mLoopStart = static_cast<u32>(header.loop_start);
    s.mLoopEnd = static_cast<u32>(header.loop_end);
    s.mVolume = header._28 / 127.0f;
    s.mBufCount = s._160 = static_cast<u32>(p.ring);
    return true;
}

void row_done(Player& p) {
    ++p.filled;
    p.tries = 0;
}

void read_failed(Player& p) {
    const bool header = p.state == Player::kHeader;
    if (++p.tries < (header ? kHeaderTries : kRowTries)) {
        p.wait = header ? kHeaderWait : kRowWait;
        return;
    }
    if (header) {
        gxb_log("audio: a stream at sector %u can't be read. Not played", static_cast<unsigned>(p.sector));
        ++stats.failed;
        p.over = true;
        return;
    }
    ++stats.silent;
    if (++p.silent < kHopeless) {
        gxb_log("audio: row %d of the stream at sector %u can't be read: silence", static_cast<int>(in_file(p, p.filled)),
                static_cast<unsigned>(p.sector));
        return row_done(p);  // its place in the ring is silent already
    }
    gxb_log("audio: the stream at sector %u can't be read any more. It ends here", static_cast<unsigned>(p.sector));
    ++stats.failed;
    p.over = true;
}

void look_at_reader() {
    if (!reading) return;
    const int state = __atomic_load_n(&read.state, __ATOMIC_ACQUIRE);
    if (state == GXB_PACK_WAITING) return;
    reading = false;
    Player* const p = reader;
    reader = nullptr;
    if (!p) return;  // its stream is gone
    if (state != GXB_PACK_DONE) return read_failed(*p);
    if (p->state == Player::kHeader) {
        if (take_header(*p)) {
            p->state = Player::kFilling;
            p->tries = 0;
        } else {
            gxb_log("audio: the stream at sector %u isn't in the pack's format, or damaged. Not played", static_cast<unsigned>(p->sector));
            ++stats.failed;
            p->over = true;
        }
        return;
    }
    const u32 ms = (now_step() - p->asked) * 5 / 2;
    if (ms > stats.worst_ms) stats.worst_ms = ms;
    ++stats.rows;
    for (int side = 0; side < p->stream->mChannelNum; ++side) {
        gxbAramWrite(slot(*p, side, p->filled), JASAramStream::sReadBuffer + sizeof(JASAramStream::BlockHeader) + JASAramStream::sBlockSize * side,
                     JASAramStream::sBlockSize);
    }
    p->silent = 0;
    row_done(*p);
}

// Without waiting: the buffer is free again when look_at_reader() sees it.
void give_up_read(Player& p) {
    if (reader != &p) return;
    gxb_pack_cancel(&read);
    reader = nullptr;
}

// --- playing ------------------------------------------------------------------------------------------------------------------------

const JASOscillator::Point kRelease[2] = {{0, 2, 0}, {15, 0, 0}};
const JASOscillator::Data kEnvelope = {0, 1.0f, nullptr, kRelease, 1.0f, 0.0f};
const u32 kAlways = 1;  // JASWaveInfo asks through a pointer whether the samples are there

void begin(Player& p) {
    JASAramStream& s = *p.stream;
    p.state = Player::kPlaying;
    p.position = 0;
    p.place = 0;
    p.settled = false;
    for (int side = 0; side < s.mChannelNum; ++side) {
        JASWaveInfo wave;
        wave.mFormat = GXB_ADPCM_FORMAT;
        wave.mLoopFlags = -1;
        wave.mSampleLoopStart = 0;
        wave.mSampleLoopEnd = static_cast<int>(p.ring * row_samples());
        wave.mSampleCount = wave.mSampleLoopEnd;
        wave.mpLastSample = 0;
        wave.mpPenultSample = 0;
        wave._24 = &kAlways;
        JASChannel* channel = new JASChannel(JASAramStream::channelCallback, &s);
        if (!channel) continue;
        channel->setPriority(0x7F7F);
        for (u32 i = 0; i < 6; ++i) channel->setMixConfig(i, s._1DC[i]);
        channel->setInitPitch(s._164 / JASDriver::getDacRate());
        channel->setOscInit(0, &kEnvelope);
        channel->mWaveInfo = wave;
        channel->mWavePtr = kWavePhysical + slot(p, side, 0);
        channel->mChannelType = JASChannel::CH_WAVE;
        s.mChannels[side] = channel;  // first: if there is no room for it, playForce() deletes it, and we are told
        channel->playForce();
    }
}

bool any_channel(const JASAramStream& s) {
    for (const JASChannel* channel : s.mChannels) {
        if (channel) return true;
    }
    return false;
}

void stop(Player& p, u16 release) {
    p.over = true;
    if (p.state != Player::kPlaying) return;
    p.state = Player::kEnding;
    for (JASChannel* channel : p.stream->mChannels) {
        if (channel) channel->release(release);
    }
}

// Shows the game where the music is.
void show(Player& p) {
    JASAramStream& s = *p.stream;
    const long long end = s.mLoopEnd;
    if (p.loop && p.position >= end) {
        const long long round = end - s.mLoopStart, over = p.position - end;
        s._0C4 = static_cast<u32>(over / round) + 1;
        s._0B8 = s.mLoopStart + static_cast<u32>(over % round);
    } else {
        s._0B8 = static_cast<u32>(p.position < end ? p.position : end);
    }
    s._0C8 = static_cast<f32>(p.position / static_cast<double>(s._164));
}

// The chip has overtaken what was read, because the program stood still for too long. What it has passed isn't needed any more.
void catch_up(Player& p) {
    const s32 now = static_cast<s32>(p.position / row_samples());
    if (now < p.filled || complete(p)) return;
    give_up_read(p);
    p.filled = p.silenced = now;
    p.tries = 0;
    if (!p.loop && p.filled > p.last) p.filled = p.last + 1;
}

void moved(Player& p, int samples) {
    p.position += samples;
    if (p.position < 0) p.position = 0;
    catch_up(p);
    show(p);
}

void follow_voices(Player& p) {
    if (!p.dsp[0] || !p.stream->mChannels[0]) return;
    const s32 round = p.ring * static_cast<s32>(row_samples());
    const u32 place = static_cast<u32>(p.dsp[0]->_68);
    const s32 samples = (static_cast<s32>(place) - static_cast<s32>(p.place) + round) % round;
    p.place = place;
    moved(p, samples);
}

// Before what was read ends, the voices stand still. The game sees a pause, and stops the drums that go with the stream too.
void mind_the_end(Player& p) {
    JASAramStream& s = *p.stream;
    if (s._0AE & kDry) {
        if (enough(p)) s._0AE &= static_cast<u8>(~kDry);
    } else if (!complete(p) && p.position + kAhead >= there_is(p)) {
        s._0AE |= kDry;
        if (++stats.dry <= 20) {
            gxb_log("audio: the stream at sector %u ran dry after %u s: waits for the disk", static_cast<unsigned>(p.sector),
                    static_cast<unsigned>(s._0C8));
        }
    }
}

void set_params(const JASAramStream& s) {
    for (int i = 0; i < s.mChannelNum; ++i) {
        if (!s.mChannels[i]) continue;
        JASChannelParams params;
        // The player's volume comes after the limit, which the game's own (up to 2.6) can go beyond.
        const f32 volume = s.mVolume * s.mChannelVolume[i];
        params.mVolume = (volume < 1.0f ? volume : 1.0f) * gxbVolumes.music;
        params.mPitch = s.mPitch;
        params.mPan = s.mChannelPan[i];
        params.mFxMix = s.mChannelFxMix[i];
        params.mDolby = s.mChannelDolby[i];
        s.mChannels[i]->setParams(params);
    }
}

void do_orders(Player& p) {
    JASAramStream& s = *p.stream;
    OSMessage message;
    while (OSReceiveMessage(&s._000, &message, OS_MESSAGE_NOBLOCK)) {
        const u32 order = static_cast<u32>(reinterpret_cast<uintptr_t>(message));
        switch (order & 0xFF) {
            case 0:
                if (p.state == Player::kPrepared) begin(p);
                break;
            case 1: stop(p, static_cast<u16>(order >> 16)); break;
            case 2: s._0AE |= kByGame; break;
            case 3: s._0AE &= static_cast<u8>(~kByGame); break;
            default: break;
        }
    }
}

// Afterwards the stream may be gone.
s32 finish(Player& p) {
    give_up_read(p);
    JASAramStream* const stream = p.stream;
    const JASAramStream::StreamCallback callback = stream->mCallback;
    p.stream = nullptr;
    stream->mCallback = nullptr;
    if (callback) callback(JASAramStream::CB_START, stream, stream->mCallbackData);  // which means "over"
    return -1;
}

s32 step_player(Player& p) {
    JASAramStream& s = *p.stream;
    if (p.wait) --p.wait;
    if (s._0AE) p.settled = false;

    if (p.state == Player::kPlaying) follow_voices(p);
    if (s._114) stop(p, 10);  // cancelled
    if (p.state != Player::kHeader && p.state != Player::kFilling) do_orders(p);

    if (p.state == Player::kPlaying) {
        if (p.over) stop(p, 10);
        // A little later than the end, in case the chip is behind us: what follows is silence.
        else if (!p.loop && p.position >= s.mLoopEnd + 160) stop(p, 0);
        else mind_the_end(p);
    }
    // While it plays, no channel left means that somebody took them all away.
    if (p.state >= Player::kPlaying ? !any_channel(s) : p.over) return finish(p);

    if (p.state != Player::kHeader && p.state != Player::kEnding) {
        // One row in a step, and always one more than was read.
        if (p.silenced <= p.filled + 1 && p.silenced < free_until(p)) {
            for (int side = 0; side < s.mChannelNum; ++side) gxbAramClear(slot(p, side, p.silenced), JASAramStream::sBlockSize);
            ++p.silenced;
        }
        if (p.state == Player::kFilling && enough(p)) {
            p.state = Player::kPrepared;
            if (s.mCallback) s.mCallback(JASAramStream::CB_STOP, &s, s.mCallbackData);  // which means "ready"
        }
    }
    set_params(s);
    return 0;
}

}  // namespace

const GxbStreamStats& gxbStreamStats() { return stats; }
void gxbStreamStatsSeen() { stats.worst_ms = 0; }

void gxbStreamsFollow(unsigned long long next, bool lost) {
    static u8 rounds;
    const bool due = ++rounds % 16 == 0 || lost;  // 40 ms
    for (Player& p : players) {
        if (!p.stream || p.state != Player::kPlaying || p.stream->_0AE || (p.settled && !due)) continue;
        JASDsp::TChannel* group[kSides];
        int count = 0;
        for (int side = 0; side < p.stream->mChannelNum; ++side) {
            if (p.stream->mChannels[side] && p.dsp[side]) group[count++] = p.dsp[side];
        }
        if (!count || group[0] != p.dsp[0]) continue;
        int samples = 0;
        p.settled |= gxbDspFollow(group, count, next, lost, samples);
        if (!samples) continue;
        p.place = static_cast<u32>(group[0]->_68);
        moved(p, samples);
    }
}

// --- the class ----------------------------------------------------------------------------------------------------------------------

void JASAramStream::initSystem(u32 blockBytes, u32 channels) {
    if (sReadBuffer) return;
    // Whole sectors go straight from the disk to an address like this.
    sReadBuffer = new (JASDram, 0x200) u8[gxbStreamStride(blockBytes, channels)];
    sBlockSize = blockBytes;
    sChannelMax = channels;
}

JASAramStream::JASAramStream() {
    __builtin_memset(this, 0, sizeof *this);
    mVolume = mPitch = 1.0f;
}

void JASAramStream::init(u32 address, u32 bytes, StreamCallback callback, void* data) {
    __builtin_memset(this, 0, sizeof *this);
    _148 = static_cast<int>(address);
    _14C = bytes;
    mCallback = callback;
    mCallbackData = data;
    mVolume = mPitch = 1.0f;
    for (int i = 0; i < CHANNEL_MAX; ++i) {
        mChannelVolume[i] = 1.0f;
        mChannelPan[i] = 0.5f;
    }
    _1DC[0] = 0xFFFF;
    OSInitMessageQueue(&_000, _040, 16);
}

// The second number is how many blocks must be there before it is ready. The game always asks for all of them; kReady is enough.
bool JASAramStream::prepare(s32 file, int) {
    if (!sReadBuffer || !DVDFastOpen(file, &mDvdFileInfo)) return false;
    JASCriticalSection critical;
    Player* const p = player_of(nullptr);
    if (!p) return false;
    *p = {};
    p->stream = this;
    p->where = static_cast<int>(p - players);
    p->sector = mDvdFileInfo.startAddr;
    p->bytes = mDvdFileInfo.length;
    if (JASDriver::registerSubFrameCallback(channelProcCallback, this)) return true;
    p->stream = nullptr;
    return false;
}

bool JASAramStream::start() { return OSSendMessage(&_000, nullptr, OS_MESSAGE_NOBLOCK); }
bool JASAramStream::stop(u16 release) { return OSSendMessage(&_000, reinterpret_cast<OSMessage>(static_cast<uintptr_t>(release << 16 | 1)), OS_MESSAGE_NOBLOCK); }
bool JASAramStream::pause(bool on) { return OSSendMessage(&_000, reinterpret_cast<OSMessage>(static_cast<uintptr_t>(on ? 2 : 3)), OS_MESSAGE_NOBLOCK); }

// For a stream that hasn't begun.
bool JASAramStream::cancel() {
    _114 = 1;
    return true;
}

u32 JASAramStream::getBlockSamples() const { return row_samples(); }

s32 JASAramStream::channelProcCallback(void* stream) {
    Player* const p = player_of(static_cast<JASAramStream*>(stream));
    if (!p) return -1;
    look_at_reader();
    if (step_player(*p) < 0) return -1;
    ask_for_somebody();
    return 0;
}

// From JASChannel, before each step of a channel.
void JASAramStream::channelCallback(u32 what, JASChannel* channel, JASDsp::TChannel* dsp, void* data) {
    JASAramStream* const stream = static_cast<JASAramStream*>(data);
    Player* const p = player_of(stream);
    if (!p) return;
    for (int side = 0; side < kSides; ++side) {
        if (stream->mChannels[side] != channel) continue;
        if (what == JASChannel::CB_STOP) {
            stream->mChannels[side] = nullptr;
            p->dsp[side] = nullptr;
        } else if (dsp) {
            p->dsp[side] = dsp;
            gxbDspStream(dsp);
        }
    }
    if (what != JASChannel::CB_STOP) channel->setPauseFlag(stream->_0AE != 0);
}
