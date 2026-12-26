// SPDX-License-Identifier: GPL-3.0-or-later
//
// Drives the game's sequencer, banks, channels and streams as its audio thread does, and stands in for the few things below them
// that aren't sound: heaps, threads, the disc. Compiled with the game's flags.
#include "Game/AudioLib/AudEffector.hpp"
#include "Game/AudioLib/AudSceneMgr.hpp"
#include "Game/AudioLib/AudSystem.hpp"
#include "Game/AudioLib/AudWrap.hpp"
#include "Game/RhythmLib/AudChordInfo.hpp"
#include "Game/RhythmLib/AudMeTrack.hpp"
#include "Game/RhythmLib/AudMeTrackCallback.hpp"
#include "Game/Speaker/SpkData.hpp"
#include "Game/Speaker/SpkMixingBuffer.hpp"
#include "Game/Speaker/SpkSound.hpp"
#include "Game/Speaker/SpkSpeakerCtrl.hpp"
#include "Game/Speaker/SpkSystem.hpp"
#include "JSystem/JAudio2/JASAiCtrl.hpp"
#include "JSystem/JAudio2/JASAramStream.hpp"
#include "JSystem/JAudio2/JASAudioThread.hpp"
#include "JSystem/JAudio2/JASBNKParser.hpp"
#include "JSystem/JAudio2/JASBankTable.hpp"
#include "JSystem/JAudio2/JASBasicBank.hpp"
#include "JSystem/JAudio2/JASBasicWaveBank.hpp"
#include "JSystem/JAudio2/JASCalc.hpp"
#include "JSystem/JAudio2/JASChannel.hpp"
#include "JSystem/JAudio2/JASDSPChannel.hpp"
#include "JSystem/JAudio2/JASDSPInterface.hpp"
#include "JSystem/JAudio2/JASDriverIF.hpp"
#include "JSystem/JAudio2/JASDvdThread.hpp"
#include "JSystem/JAudio2/JASHeapCtrl.hpp"
#include "JSystem/JAudio2/JASOscillator.hpp"
#include "JSystem/JAudio2/JASSimpleWaveBank.hpp"
#include "JSystem/JAudio2/JASTaskThread.hpp"
#include "JSystem/JAudio2/JASTrack.hpp"
#include "JSystem/JAudio2/JASWSParser.hpp"
#include "JSystem/JAudio2/JASWaveArcLoader.hpp"
#include "JSystem/JAudio2/JAUSectionHeap.hpp"
#include "JSystem/JKernel/JKRAram.hpp"
#include "JSystem/JKernel/JKRArchive.hpp"
#include "JSystem/JKernel/JKRDvdAramRipper.hpp"
#include "JSystem/JKernel/JKRExpHeap.hpp"
#include "JSystem/JKernel/JKRSolidHeap.hpp"
#include <cstring>
#include <revolution/dvd.h>
#include <revolution/os.h>
#include <revolution/wpad.h>

#include "bridge.h"
#include "gxb/game_audio.h"
#include "gxb/mem.h"
#include "sdk/ax/aram.h"
#include "sdk/ax/filter.h"
#include "sdk/ax/reverb.h"
#include "sdk/wpad/remote.h"

extern "C" {
void* calloc(__SIZE_TYPE__, __SIZE_TYPE__);
void* malloc(__SIZE_TYPE__);
void free(void*);
__attribute__((noreturn)) void abort();
int printf(const char*, ...);
int vsnprintf(char*, __SIZE_TYPE__, const char*, __builtin_va_list);
}

// --- memory -------------------------------------------------------------------------------------------------------------------------
// The game's sound heaps are zeroed and never give anything back until the end. Here each block is the computer's own, so that
// the sanitizer sees its edges.
void* operator new(size_t size, JKRHeap*, int) { return calloc(1, size); }
void* operator new[](size_t size, JKRHeap*, int) { return calloc(1, size); }

namespace {
alignas(16) u8 fake_heap[1024], fake_thread[1024];  // only their addresses are used
alignas(64) u8 mem2[GXB_MEM_ARAM_BYTES + 256];
JKRHeap* heap() { return reinterpret_cast<JKRHeap*>(fake_heap); }
}  // namespace
JKRHeap *JKRHeap::sSystemHeap, *JKRHeap::sCurrentHeap;
void* JKRArchive::getResource(u16) { abort(); }  // the tests hand their tables over themselves
s32 JKRHeap::getFreeSize() { return 1 << 20; }
JKRExpHeap* JKRExpHeap::create(u32, JKRHeap*, bool) { return reinterpret_cast<JKRExpHeap*>(fake_heap); }

extern "C" {
void gxb_mem_arena(int which, void** low, void** high) {
    *low = which == GXB_MEM2 ? mem2 : test_memory;
    *high = which == GXB_MEM2 ? mem2 + sizeof mem2 : test_memory + sizeof test_memory;
}
void gxb_mem_cpu_wrote(const void*, uint32_t) {}
void gxb_mem_gpu_sync(void) {}
unsigned long long gxb_time_ns(void) { return test_now += test_look_ns; }

void gxb_log(const char* format, ...) {
    char text[512];
    __builtin_va_list args;
    __builtin_va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    __builtin_va_end(args);
    test_log(text);
}
void gxb_log_once(unsigned char* told, const char* format, ...) {
    if (*told) return;
    *told = 1;
    test_log(format);
}

// --- the system ---------------------------------------------------------------------------------------------------------------------
void DCFlushRange(void*, u32) {}
void DCInvalidateRange(void*, u32) {}
void DCStoreRange(void*, u32) {}
void DCZeroRange(void*, u32) {}
void OSReport(const char*, ...) {}
BOOL OSDisableInterrupts() { return FALSE; }
BOOL OSRestoreInterrupts(BOOL) { return FALSE; }
void OSInitMutex(OSMutex*) {}
void OSLockMutex(OSMutex*) {}
void OSUnlockMutex(OSMutex*) {}
void OSYieldThread() {}
OSTime OSGetTime() { return 0; }

static OSAlarmHandler alarm_rings;
void OSCreateAlarm(OSAlarm*) {}
void OSCancelAlarm(OSAlarm*) { alarm_rings = nullptr; }
void OSSetPeriodicAlarm(OSAlarm*, OSTime, OSTime, OSAlarmHandler handler) { alarm_rings = handler; }

void OSInitMessageQueue(OSMessageQueue* q, OSMessage* array, s32 count) { q->msgArray = array, q->msgCount = count, q->firstIndex = q->usedCount = 0; }
BOOL OSSendMessage(OSMessageQueue* q, OSMessage message, s32 flags) {
    if (q->usedCount == q->msgCount) {
        if (flags == OS_MESSAGE_BLOCK) abort();  // nobody would ever empty it here
        return FALSE;
    }
    q->msgArray[(q->firstIndex + q->usedCount++) % q->msgCount] = message;
    return TRUE;
}
BOOL OSReceiveMessage(OSMessageQueue* q, OSMessage* message, s32) {
    if (!q->usedCount) return FALSE;
    *message = q->msgArray[q->firstIndex];
    q->firstIndex = (q->firstIndex + 1) % q->msgCount;
    --q->usedCount;
    return TRUE;
}

// --- the disc: the test's files ---------------------------------------------------------------------------------------------------------
s32 DVDConvertPathToEntrynum(const char* path) {
    const char* name = path;
    for (const char* p = path; *p; ++p) {
        if (*p == '/') name = p + 1;
    }
    for (int i = 0; i < test_file_count; ++i) {
        if (!strcmp(test_files[i].name, name)) return i;
    }
    return -1;
}
BOOL DVDFastOpen(s32 entry, DVDFileInfo* file) {
    if (entry < 0 || entry >= test_file_count) return FALSE;
    file->startAddr = entry * TEST_FILE_SECTORS;
    file->length = test_files[entry].bytes;
    return TRUE;
}
BOOL DVDClose(DVDFileInfo*) { return TRUE; }
s32 DVDGetDriveStatus() { return DVD_STATE_END; }
}

namespace {
unsigned steps;
}
// Nothing of the game's sound uses its loading thread any more.
int JASTaskThread::sendCmdMsg(JASThreadCallback, void*) { abort(); }
int JASTaskThread::sendCmdMsg(JASThreadCallback, const void*, u32) { abort(); }
JASTaskThread* JASDvd::getThreadPointer() { return reinterpret_cast<JASTaskThread*>(fake_thread); }
JKRAramBlock* JKRDvdAramRipper::loadToAram(s32, u32, JKRExpandSwitch, u32, u32, u32*) { abort(); }

volatile int JASAudioThread::snIntCount;

// --- the test's calls -----------------------------------------------------------------------------------------------------------------------
namespace {

JASSoundParams track_params[64];
JASTrack* tracks[64];

void audio_dma() { gxbAudioRound(); }

JASWaveBank* wave_banks[256];
u32 wave_groups[256];

JASBankTable<256>& banks() { return *JASDefaultBankTable::getInstance(); }

alignas(16) u8 fake_section[sizeof(JAUSectionHeap)];
AudSceneMgr* scenes;
bool scene_set;

struct Stream {
    JASAramStream stream;
    bool ready, over;
};
void stream_tells(u32 what, JASAramStream*, void* data) {
    Stream* stream = static_cast<Stream*>(data);
    if (what == JASAramStream::CB_START) stream->over = true;  // its name is wrong: the end
    else stream->ready = true;
}

}  // namespace

// What AudSceneMgr asks for, as JAUSectionHeap does it. Bit i of `arcs` is file i of the bank.
bool JAUSection::loadWaveArc(u32 bank, u32 arcs) {
    for (u32 i = 0; wave_banks[bank] && i < wave_groups[bank]; ++i) {
        if (arcs & 1u << i) wave_banks[bank]->getWaveArc(i)->load(nullptr);
    }
    return true;
}
bool JAUSection::loadWaveArc(u32 bank) { return loadWaveArc(bank, 0xFFFFFFFF); }
bool JAUSection::eraseWaveArc(u32 bank, u32 arcs) {
    for (u32 i = 0; wave_banks[bank] && i < wave_groups[bank]; ++i) {
        if (arcs & 1u << i) wave_banks[bank]->getWaveArc(i)->erase();
    }
    return true;
}
bool JAUSection::eraseWaveArc(u32 bank) { return eraseWaveArc(bank, 0xFFFFFFFF); }
bool JAUSectionHeap::isWaveLoaded(u32 bank, u32 arc) {
    return !wave_banks[bank] || arc >= wave_groups[bank] || !gxbWavesBusy(wave_banks[bank]->getWaveArc(arc));
}
AudSystem* AudWrap::getSystem() { abort(); }
void AudSystem::initSceneVolume() { abort(); }

// The Remote of every player is there and does as it is told.
gxb::RemoteHooks gxb::remote_hooks;
extern "C" {
s32 WPADControlSpeaker(s32 remote, u32, WPADCallback done) {
    if (done) done(remote, WPAD_ERR_NONE);
    return WPAD_ERR_NONE;
}
u8 WPADGetSpeakerVolume() { return static_cast<u8>(gxb::remote_hooks.speaker ? gxb::remote_hooks.speaker() : 0); }
BOOL WPADIsSpeakerEnabled(s32) { return WPADGetSpeakerVolume() != 0; }
s32 WPADProbe(s32, u32*) { return WPAD_ERR_NONE; }
OSTime OSGetTime();
}

namespace {
alignas(16) u8 fake_system[sizeof(AudSystem)];
AudChordInfo* chord_info;
AudChordData chord = {0, {0, 4, 7, 11}, {2, 0x7F, 0x7F}};
u8 scale_notes[12] = {0, 2, 4, 5, 7, 9, 11, 0x7F, 0x7F, 0x7F, 0x7F, 0x7F};
AudScaleData scale = {scale_notes, scale_notes};
SpkSystem* speaker_system;
}  // namespace
AudSystem* AudSystem::msBasic;
AudChordInfo* AudSystem::getChordInfo() { return chord_info; }

extern "C" {

void game_open(void) {
    if (__builtin_offsetof(JASTrack, mNode) != TEST_NODE) {
        printf("run.py: TEST_NODE should be %u\n", static_cast<unsigned>(__builtin_offsetof(JASTrack, mNode)));
        abort();
    }
    JKRHeap::sSystemHeap = heap();
    JASKernel::setupRootHeap(reinterpret_cast<JKRSolidHeap*>(heap()), 0x1000);
    JASKernel::setupAramHeap(0, GXB_ARAM_VIRTUAL);
    JASTrack::newMemPool(0x80);
    JASTrack::TChannelMgr::newMemPool(64);
    // JASAudioThread::run
    JASDriver::initAI(audio_dma);
    JASDsp::boot(nullptr);
    JASDsp::initBuffer();
    JASDSPChannel::initAll();
    JASPoolAllocObject_MultiThreaded<JASChannel>::newMemPool(0x48);
    JASDriver::startDMA();
    JASDriver::setDSPLevel(0.9f);  // AudSystemWrapper
    JASAramStream::initSystem(0x2760, 4);  // AudParams
    JASDriver::setOutputMode(1);
}
void game_round(void) {
    const u32 before = JASDriver::getSubFrameCounter();
    if (alarm_rings) alarm_rings(nullptr, nullptr);
    steps += JASDriver::getSubFrameCounter() - before;
}
unsigned game_steps(void) { return steps; }

void game_reset(void) {
    for (JASTrack*& track : tracks) {
        if (track && track->getStatus() == JASTrack::STATUS_RUN) track->stopSeq();
    }
    for (int i = 0; i < 64; ++i) JASDSPChannel::getHandle(i)->drop();
    for (int i = 0; i < 256; ++i) game_no_bank(i);
    JASDriver::setOutputMode(1);
}

void game_waves(int number, int load) {
    for (u32 i = 0; wave_banks[number] && i < wave_groups[number]; ++i) {
        JASWaveArc* arc = wave_banks[number]->getWaveArc(i);
        if (!arc) continue;
        if (load) arc->load(nullptr);
        else arc->erase();
    }
}
int game_bank_loaded(int number) {
    for (u32 i = 0; wave_banks[number] && i < wave_groups[number]; ++i) {
        if (wave_banks[number]->getWaveArc(i)->mStatus == 2) return 1;
    }
    return 0;
}
int game_waves_busy(int number) {
    for (u32 i = 0; wave_banks[number] && i < wave_groups[number]; ++i) {
        const JASWaveArc* arc = wave_banks[number]->getWaveArc(i);
        if (arc && gxbWavesBusy(arc)) return 1;
    }
    return 0;
}
void game_start_scenes(void) {
    scenes = new (heap(), 0) AudSceneMgr(reinterpret_cast<JAUSectionHeap*>(fake_section));
    game_waves(7, 1);
    scenes->loadStaticResource();
}
void game_scene(const char* stage, int scenario, int luigi) {
    if (luigi) scenes->setPlayerModeLuigi();
    else scenes->setPlayerModeMario();
    scenes->loadStageResource("Game", stage);
    scenes->loadScenarioResource("Game", stage, scenario);
    scene_set = true;
}
int game_scene_loading(void) {
    return !scenes->isLoadDoneSystemInit() || !scenes->isLoadDoneStaticResource() || (scene_set && (!scenes->isLoadDoneStageResource() || !scenes->isLoadDoneScenarioResource()));
}
void game_waves_stats(GameWaves* out) {
    static_assert(sizeof(GameWaves) == sizeof(GxbWaveStats));
    memcpy(out, &gxbWaveStats(), sizeof *out);
}

void game_no_bank(int number) {
    game_waves(number, 0);
    wave_banks[number] = nullptr;
    banks().registBank(number, nullptr);
}

int game_tables(int number, const void* bank, const void* waves) {
    JASBank* made = JASBNKParser::createBank(bank, heap());
    JASWaveBank* wave_bank = waves ? JASWSParser::createWaveBank(waves, heap()) : nullptr;
    if (wave_bank) {
        wave_banks[number] = wave_bank, wave_groups[number] = JASWSParser::getGroupCount(waves);
    }
    if (made) made->assignWaveBank(wave_bank), banks().registBank(number, made);
    return (made != nullptr) | (wave_bank != nullptr) << 1;
}

int game_bank(int number, const void* bank, const void* waves) {
    const int made = game_tables(number, bank, waves);
    game_waves(number, 1);
    return made;
}

void* game_start(const void* sequence, unsigned offset) {
    for (int i = 0; i < 64; ++i) {
        if (tracks[i] && tracks[i]->getStatus() == JASTrack::STATUS_RUN) continue;
        delete tracks[i];
        JASTrack* track = tracks[i] = new JASTrack();
        track->setSeqData(const_cast<void*>(sequence), offset);
        track->setChannelMgrCount(1);
        track_params[i].init();
        track->assignExtBuffer(0, &track_params[i]);
        track->startSeq();
        return track;
    }
    return nullptr;
}
void game_stop(void* track) { static_cast<JASTrack*>(track)->stopSeq(); }
int game_running(void* track) { return static_cast<JASTrack*>(track)->getStatus() == JASTrack::STATUS_RUN; }
void game_pause(void* track, int paused) { static_cast<JASTrack*>(track)->pause(paused != 0); }
void game_params(void* track, float volume, float pitch, float pan, float dolby) {
    for (int i = 0; i < 64; ++i) {
        if (tracks[i] != track) continue;
        track_params[i].mVolume = volume, track_params[i].mPitch = pitch, track_params[i].mPan = pan, track_params[i].mDolby = dolby;
    }
}
unsigned game_port(void* track, int port) { return static_cast<JASTrack*>(track)->getPort(port); }
int game_track_channels(void* track) { return static_cast<JASTrack*>(track)->getChannelCount(); }

void* game_note(int bank, int program, int key, int velocity, int priority, int release_priority) {
    return JASBank::noteOn(banks().getBank(bank), program, key, velocity, static_cast<u16>(priority | release_priority << 8), nullptr, nullptr);
}
void game_note_release(void* channel, int release) { static_cast<JASChannel*>(channel)->release(static_cast<u16>(release)); }

int game_note_channel(void* channel) { return static_cast<int>(static_cast<JASChannel*>(channel)->mDspCh - JASDSPChannel::sDspChannels); }

void game_channel(int index, GameChannel* out) {
    const JASDSPChannel& channel = *JASDSPChannel::getHandle(index);
    const JASDsp::TChannel& dsp = *channel.mChannel;
    *out = {static_cast<int>(channel.mStatus), channel.mPriority, dsp.mIsActive, dsp.mIsFinished, dsp.mPitch, dsp._10[0][1], dsp._10[1][1],
            static_cast<unsigned>(dsp._68), channel.field_0xc};
}
void game_output_mode(int mode) { JASDriver::setOutputMode(mode); }

void* game_stream(int file, int ring) {
    Stream* stream = new (heap(), 0) Stream;
    const u32 bytes = GXB_STREAM_RING, address = GXB_ARAM_VIRTUAL - (ring + 1) * bytes;  // the test's waves are at the low end
    stream->stream.init(address, bytes, stream_tells, stream);
    return stream->stream.prepare(file, -1) ? stream : nullptr;
}
int game_stream_start(void* s) {
    Stream* stream = static_cast<Stream*>(s);
    return stream->ready && stream->stream.start();
}
void game_stream_pause(void* s, int paused) { static_cast<Stream*>(s)->stream.pause(paused != 0); }
void game_stream_stop(void* s, int release) { static_cast<Stream*>(s)->stream.stop(static_cast<u16>(release)); }
void game_stream_cancel(void* s) { static_cast<Stream*>(s)->stream.cancel(); }
void game_stream_sound(void* s, float volume, float pitch) {
    static_cast<Stream*>(s)->stream.setVolume(volume);
    static_cast<Stream*>(s)->stream.setPitch(pitch);
}
int game_stream_ready(void* s) { return static_cast<Stream*>(s)->ready; }
int game_stream_held(void* s) { return static_cast<Stream*>(s)->stream._0AE; }
unsigned game_stream_place(void* s, unsigned* loops) {
    const JASAramStream& stream = static_cast<Stream*>(s)->stream;
    *loops = stream._0C4;
    return stream._0B8;
}
unsigned game_streams_dry(void) { return gxbStreamStats().dry; }
unsigned game_streams_worst(void) { return gxbStreamStats().worst_ms; }
void game_streams_seen(void) { gxbStreamStatsSeen(); }
int game_stream_over(void* s) { return static_cast<Stream*>(s)->over; }
float game_stream_seconds(void* s) { return static_cast<Stream*>(s)->stream._0C8; }

int game_lines_as_built(void) {
    const s16 taps[8] = {0, 0x1000, 0, 0, 0, 0, 0x3FFF, 0};
    for (int i = 0; i < 4; ++i) {
        const JASDsp::FxlineConfig_& line = AudEffector::mFxLine[i];
        const s16 left = i % 2 ? 0 : 0x7000, right = i % 2 ? 0x7000 : 0;
        if (line._0 != 1 || line._4 != left || line._8 != right || line._C != 64 || memcmp(line._10, taps, sizeof taps)) return 0;
    }
    return 1;
}
void game_reverb(GameReverb* out) {
    const GxbReverbStats stats = gxbReverbStats();
    *out = {stats.allowed, stats.restarts, stats.ahead};
}

int game_table_good(int kind, const void* table, long bytes) { return gxbTableGood(static_cast<GxbTable>(kind), table, bytes); }
void game_remote_open(const void* table, const void* waves) {
    if (!speaker_system) {
        SpkSystem::newSoundMemPool(64);
        speaker_system = new (heap(), 0) SpkSystem(heap());
        speaker_system->mData = new (heap(), 0) SpkData(nullptr);
    }
    speaker_system->mData->mTable.setResource(const_cast<void*>(table));
    speaker_system->mData->mWave.setResource(const_cast<void*>(waves));
}
void game_remote_start(int remote, int sound) { speaker_system->startSound(remote, sound, nullptr); }
void game_remote_stop(int fade) {
    for (auto& list : speaker_system->mSoundHolder->mSoundList) {
        for (JSULink<SpkSound>* link = list.getFirst(); link; link = link->getNext()) link->getObject()->stop(fade);
    }
}
void game_remote_frame(void) { speaker_system->framework(); }
int game_remote_volume(void) { return static_cast<int>(SpkSystem::getDeviceVolume(-1) * 127.0f + 0.5f); }
int game_remote_sounds(void) {
    int count = 0;
    for (auto& list : speaker_system->mSoundHolder->mSoundList) {
        for (JSULink<SpkSound>* link = list.getFirst(); link; link = link->getNext()) ++count;
    }
    return count;
}

void game_phrases_open(void) {
    if (chord_info) return;
    if (__builtin_offsetof(AudMeTrack, mNode) != TEST_PHRASE_NODE) {
        printf("run.py: TEST_PHRASE_NODE should be %u\n", static_cast<unsigned>(__builtin_offsetof(AudMeTrack, mNode)));
        abort();
    }
    AudMeTrack::newMemPool(256);
    chord_info = new (heap(), 0) AudChordInfo();
    chord_info->mTable.mLoaded = true;
    chord_info->mCurChord = &chord, chord_info->mCurScale = &scale;
    chord_info->expandChordNote();
    AudSystem::msBasic = reinterpret_cast<AudSystem*>(fake_system);
}
void* game_phrase(const void* phrases, unsigned offset) {
    AudMeTrack* track = new AudMeTrack();
    if (!track) return nullptr;
    track->setSeqData(const_cast<void*>(phrases), offset);
    track->startSeq();
    return track;
}
int game_phrase_status(void* phrase) { return static_cast<AudMeTrack*>(phrase)->mStatus; }
void game_phrase_stop(void* phrase) { delete static_cast<AudMeTrack*>(phrase); }
void game_beat(int kind) { AudMeTrackCallback::callback(kind, 0); }

const short* game_cutoffs(void) { return sIIRCutoff[0]; }
unsigned game_biquad(const short* k) { return gxb::filter::biquad(k); }
unsigned game_fir(const short* k) { return gxb::filter::fir8(k); }
const float* game_curve(int kind) {
    const float* const curves[] = {JASOscillator::sCurveTableLinear, JASOscillator::sCurveTableSquare, JASOscillator::sCurveTableSqRoot,
                                   JASOscillator::sCurveTableSampleCell};
    return curves[kind];
}

void game_envelope(const void* points, int in_sequence, float* values, int count) {
    const JASOscillator::Data data = {in_sequence ? GXB_OSC_IN_SEQUENCE : 0u, 1.0f, static_cast<const JASOscillator::Point*>(points), nullptr, 1.0f, 0.0f};
    JASOscillator oscillator;
    oscillator.initStart(&data);
    oscillator.update();
    for (int i = 0; i < count; ++i) {
        values[i] = oscillator.getValue();
        oscillator.incCounter(48000.0f / JASDriver::getDacRate());
    }
}
}

// No movie plays in these tests: tests/thp has them. This one would read the next frames.
namespace gxb::thp {
void poll();
void poll() {}
}  // namespace gxb::thp
