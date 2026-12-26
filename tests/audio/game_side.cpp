// SPDX-License-Identifier: GPL-3.0-or-later
//
// Drives the game's sequencer, banks, channels and streams as its audio thread does, and stands in for the few things below them
// that aren't sound: heaps, threads, the disc. Compiled with the game's flags.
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
#include "JSystem/JKernel/JKRAram.hpp"
#include "JSystem/JKernel/JKRDvdAramRipper.hpp"
#include "JSystem/JKernel/JKRExpHeap.hpp"
#include "JSystem/JKernel/JKRSolidHeap.hpp"
#include <cstring>
#include <revolution/dvd.h>
#include <revolution/os.h>

#include "bridge.h"
#include "gxb/game_audio.h"
#include "gxb/mem.h"
#include "sdk/ax/aram.h"
#include "sdk/ax/filter.h"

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
JKRHeap* JKRHeap::sSystemHeap;
s32 JKRHeap::getFreeSize() { return 1 << 20; }
JKRExpHeap* JKRExpHeap::create(u32, JKRHeap*, bool) { return reinterpret_cast<JKRExpHeap*>(fake_heap); }

extern "C" {
void gxb_mem_arena(int which, void** low, void** high) {
    *low = which == GXB_MEM2 ? mem2 : test_memory;
    *high = which == GXB_MEM2 ? mem2 + sizeof mem2 : test_memory + sizeof test_memory;
}
void gxb_mem_cpu_wrote(const void*, uint32_t) {}
void gxb_mem_gpu_sync(void) {}
unsigned long long gxb_time_ns(void) { return test_now; }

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
s32 DVDReadPrio(DVDFileInfo* file, void* to, s32 bytes, s32 offset, s32) {
    if (test_read_fails || offset < 0 || bytes < 0 || static_cast<u32>(offset + bytes) > file->length) return -1;
    memcpy(to, test_files[file->startAddr / TEST_FILE_SECTORS].data + offset, bytes);
    return bytes;
}
}

JKRAramBlock* JKRDvdAramRipper::loadToAram(s32 entry, u32 address, JKRExpandSwitch, u32, u32, u32*) {
    if (test_read_fails) return nullptr;
    const TestFile& file = test_files[entry];
    if (address < GXB_ARAM_RESERVED || address + file.bytes > GXB_MEM_ARAM_BYTES) abort();
    gxbAramWrite(address, file.data, file.bytes);
    return reinterpret_cast<JKRAramBlock*>(fake_heap);
}
JKRAramBlock* JKRAram::mainRamToAram(u8* from, u32 address, u32 bytes, JKRExpandSwitch, u32, JKRHeap*, int, u32*) {
    if (address < GXB_ARAM_RESERVED || address + bytes > GXB_MEM_ARAM_BYTES) abort();
    gxbAramWrite(address, from, bytes);
    return reinterpret_cast<JKRAramBlock*>(fake_heap);
}

// --- the loading thread: does each thing `test_disc_steps` after it was told ----------------------------------------------------------------
namespace {
struct Task {
    void (*what)(void*);
    void* pointer;
    unsigned when;
    bool copied;
    alignas(8) u8 copy[32];
} tasks[256];
unsigned first_task, task_count, steps, extra_steps;

bool add_task(void (*what)(void*), void* pointer, const void* data, u32 bytes) {
    if (task_count == 128) return false;  // as the game's queue
    Task& task = tasks[(first_task + task_count++) % 256];
    task.what = what, task.pointer = pointer, task.when = steps + test_disc_steps, task.copied = data != nullptr;
    if (bytes > sizeof task.copy) abort();
    if (data) memcpy(task.copy, data, bytes);
    return true;
}
void do_tasks() {
    while (task_count && static_cast<int>(steps - tasks[first_task].when) >= 0) {
        Task task = tasks[first_task];
        first_task = (first_task + 1) % 256, --task_count;
        task.what(task.copied ? task.copy : task.pointer);
    }
}
}  // namespace
int JASTaskThread::sendCmdMsg(JASThreadCallback callback, void* message) { return add_task(callback, message, nullptr, 0); }
int JASTaskThread::sendCmdMsg(JASThreadCallback callback, const void* message, u32 bytes) { return add_task(callback, nullptr, message, bytes); }
JASTaskThread* JASDvd::getThreadPointer() { return reinterpret_cast<JASTaskThread*>(fake_thread); }

volatile int JASAudioThread::snIntCount;

// --- the test's calls -----------------------------------------------------------------------------------------------------------------------
namespace {

JASSoundParams track_params[64];
JASTrack* tracks[64];

void audio_dma() { gxbAudioRound(); }

JASWaveBank* wave_banks[256];
u32 wave_groups[256];

JASBankTable<256>& banks() { return *JASDefaultBankTable::getInstance(); }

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

extern "C" {

void game_open(void) {
    if (__builtin_offsetof(JASTrack, mNode) != TEST_NODE) {
        printf("run.py: TEST_NODE should be %u\n", static_cast<unsigned>(__builtin_offsetof(JASTrack, mNode)));
        abort();
    }
    JKRHeap::sSystemHeap = heap();
    JASKernel::setupRootHeap(reinterpret_cast<JKRSolidHeap*>(heap()), 0x1000);
    JASKernel::setupAramHeap(0, GXB_MEM_ARAM_BYTES - GXB_ARAM_RESERVED);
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
    do_tasks();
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

void game_no_bank(int number) {
    for (u32 i = 0; wave_banks[number] && i < wave_groups[number]; ++i) {
        if (JASWaveArc* arc = wave_banks[number]->getWaveArc(i)) arc->erase();
    }
    wave_banks[number] = nullptr;
    banks().registBank(number, nullptr);
}

int game_bank(int number, const void* bank, const void* waves) {
    JASBank* made = JASBNKParser::createBank(bank, heap());
    JASWaveBank* wave_bank = waves ? JASWSParser::createWaveBank(waves, heap()) : nullptr;
    if (wave_bank) {
        wave_banks[number] = wave_bank, wave_groups[number] = JASWSParser::getGroupCount(waves);
        for (u32 i = 0; i < wave_groups[number]; ++i) {
            if (JASWaveArc* arc = wave_bank->getWaveArc(i)) arc->load(nullptr);
        }
    }
    if (made) made->assignWaveBank(wave_bank), banks().registBank(number, made);
    return (made != nullptr) | (wave_bank != nullptr) << 1;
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
    const u32 bytes = TEST_RING_BLOCKS * JASAramStream::getBlockSize();
    const u32 address = ((GXB_MEM_ARAM_BYTES - (ring + 1) * bytes) & ~31u);  // the test's waves are at the low end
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
