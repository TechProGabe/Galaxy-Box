// SPDX-License-Identifier: GPL-3.0-only
//
// The Wii's NAND calls, as far as the game makes them (S07). There is one file, GameData.bin; the banner went with D09.
//
// All of them come from the game's own save thread (NANDManager, priority 13), which waits for the answer. A game thread may
// not wait inside the kernel (docs/threads.md), so it sleeps by the Wii's rules, and a thread of ours works with the drive.
// The thread that draws goes on meanwhile.
//
// A write is complete, checked and the newest copy when NANDWrite returns, so there is nothing left for NANDClose.
#include <revolution/nand.h>
#include <revolution/os.h>

#include "gxb/autopad.h"
#include "gxb/clock.h"
#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "sdk/nand/save.h"
#include "sdk/nand/store.h"
#include "sdk/os/interrupt.h"
#include "sdk/os/kernel.h"

extern "C" int strcmp(const char*, const char*);

namespace gxb::save {
namespace {

namespace kernel = os::kernel;

constexpr unsigned kStack = GXB_POOL("system.stack_save", 16 * 1024);

enum class Op { kLook, kFind, kPrepare, kRead, kWrite, kErase };

Store store;
bool older;

// The one job there is. The game's thread fills it in, then opens the gate; the answer comes back in finish().
struct Job {
    Op op;
    void* to;
    const void* from;
    unsigned bytes;
    Status result;
    bool done;
} job;

os::Gate gate;
bool started;
OSMutex one_at_a_time;
OSThreadQueue waiting;

#if GXB_DEVELOPER
// The list of stages (src/port/stage_list.h): the game's data in memory is no longer what the player reached, so what would change the
// files is answered with "done", and left out. Reading goes on.
bool off;
bool left_out(Op op) { return off && (op == Op::kPrepare || op == Op::kWrite || op == Op::kErase); }
#else
constexpr bool left_out(Op) { return false; }
#endif

void finish(void*) {
    job.done = true;
    OSWakeupThread(&waiting);
}

// The part of our stack that was never used still has the fill in it.
constexpr unsigned kFill = 0x5AFEC0DE;
constexpr unsigned kMarker = 64;  // the lowest bytes belong to gxb_crash_guard

#define GXB_STACK_WORK __attribute__((noinline, no_sanitize("address", "thread", "undefined")))
GXB_STACK_WORK unsigned* stack_fill(unsigned* low) {
    volatile unsigned* end = reinterpret_cast<unsigned*>(static_cast<char*>(__builtin_frame_address(0)) - 512);
    for (volatile unsigned* at = low; at < end; ++at) *at = kFill;
    return low;
}
GXB_STACK_WORK unsigned stack_untouched(const unsigned* low) {
    const unsigned* at = low;
    while (*at == kFill) ++at;
    return static_cast<unsigned>(at - low) * sizeof *at + kMarker;
}

void work(void*) {
#if defined(__i386__) || defined(__x86_64__)
    gxb_float_mode_set();
#endif
    char *low = nullptr, *high = nullptr;
    kernel::stack_limits(&low, &high);
    const unsigned* bottom = low ? stack_fill(reinterpret_cast<unsigned*>(low + kMarker)) : nullptr;
    unsigned least = ~0u;
    for (;;) {
        kernel::gate_wait(gate);
        const unsigned long long start = gxb_time_ns();
        switch (job.op) {
        case Op::kLook:
            store.rescan();
            job.result = store.find();
            break;
        case Op::kFind: job.result = store.find(); break;
        case Op::kPrepare: job.result = store.prepare(); break;
        case Op::kRead:
            job.result = store.read(job.to, job.bytes);
            older = older || store.fell_back();
            break;
        case Op::kWrite: job.result = store.write(job.from, job.bytes, static_cast<unsigned>(kernel::local_time_ns() / 1000000000u)); break;
        case Op::kErase: job.result = store.erase(); break;
        }
        static const char* const names[] = {"looked", "found", "files ready", "read", "written", "deleted"};
        static const char* const results[] = {"ok", "no save yet", "damaged", "drive full", "drive error", "from a later version"};
        gxb_log("[save] %s: %s, %u ms", names[static_cast<int>(job.op)], results[static_cast<int>(job.result)],
                static_cast<unsigned>((gxb_time_ns() - start) / 1000000u));
        if (const unsigned left = bottom ? stack_untouched(bottom) : least; left < least) {
            least = left;
            gxb_log("[save] stack: %u of %u bytes used", static_cast<unsigned>(high - low) - left, static_cast<unsigned>(high - low));
        }
        gxb_os_interrupt(finish, nullptr);
    }
}

Status run(Op op, void* to = nullptr, const void* from = nullptr, unsigned bytes = 0) {
    BOOL enabled = OSDisableInterrupts();
    if (!started) {
        started = true;
        OSInitMutex(&one_at_a_time);
        OSInitThreadQueue(&waiting);
        kernel::gate_init(gate);
        // A kernel thread, not one of the game's: it may wait for the drive as long as it takes.
        gxb_mem_note("system.stack_save", "save thread", kStack);
        if (!kernel::thread_start([](void*) { gxb_crash_guard(work, nullptr, "saves"); }, nullptr, kStack)) {
            gxb_fatal("no memory for the save thread: %u bytes", kStack);
        }
    }
    OSRestoreInterrupts(enabled);

    OSLockMutex(&one_at_a_time);
    if (left_out(op)) {  // asked in here: nobody who waited for his turn gets past it
        OSUnlockMutex(&one_at_a_time);
        gxb_log("[save] left out: a stage came from the list");
        return Status::kOk;
    }
    job = {op, to, from, bytes, Status::kDrive, false};
    kernel::gate_open(gate);
    enabled = OSDisableInterrupts();
    while (!job.done) OSSleepThread(&waiting);
    OSRestoreInterrupts(enabled);
    const Status result = job.result;
    OSUnlockMutex(&one_at_a_time);
    return result;
}

s32 code(Status status) {
    switch (status) {
    case Status::kOk: return NAND_RESULT_OK;
    case Status::kNone: return NAND_RESULT_NOEXISTS;
    case Status::kDamaged: return NAND_RESULT_ECC_CRIT;
    case Status::kFull: return NAND_RESULT_MAXBLOCKS;
    case Status::kNewer: return NAND_RESULT_ACCESS;
    case Status::kDrive: break;
    }
    return NAND_RESULT_CORRUPT;
}

bool is_save(const char* path) {
    if (!strcmp(path, "GameData.bin")) return true;
    gxb_log("[save] the game asks for %s, which there is no place for", path);
    return false;
}

}  // namespace
}  // namespace gxb::save

using namespace gxb::save;

extern "C" {

s32 NANDCheck(u32, u32, u32* answer) {
    *answer = 0;
    // Makes the files right away, so that no later save can run out of room.
    Status status = run(Op::kFind);
    if (status == Status::kNone || status == Status::kOk) status = run(Op::kPrepare);
    if (status == Status::kFull) {
        *answer = NAND_CHECK_HOME_INSSPACE;
        return NAND_RESULT_OK;
    }
    if (status == Status::kDamaged) return NAND_RESULT_OK;  // not about room. Reading says so
    return code(status);
}

// Nothing to make yet: an empty file would be a save without a game in it.
s32 NANDCreate(const char* path, u8, u8) {
    if (!is_save(path)) return NAND_RESULT_ACCESS;
    const Status status = run(Op::kFind);
    return status == Status::kOk ? NAND_RESULT_EXISTS : status == Status::kNone ? NAND_RESULT_OK : code(status);
}

s32 NANDDelete(const char* path) { return is_save(path) ? code(run(Op::kErase)) : NAND_RESULT_NOEXISTS; }

// Only the banner was ever moved.
s32 NANDMove(const char* path, const char*) {
    is_save(path);
    return NAND_RESULT_NOEXISTS;
}

s32 NANDOpen(const char* path, NANDFileInfo* info, u8 access) {
    if (!is_save(path)) return NAND_RESULT_NOEXISTS;
    // The game loads at its start and when it is started again. Then the drive has the say, not what was found before.
    const Status status = run(access == NAND_ACCESS_WRITE ? Op::kFind : Op::kLook);
    if (status != Status::kOk && !(status == Status::kNone && access == NAND_ACCESS_WRITE)) return code(status);
    info->fileDescriptor = 0;
    info->accType = access;
    info->stage = 1;  // open
    return NAND_RESULT_OK;
}

s32 NANDClose(NANDFileInfo* info) {
    if (info->stage != 1) return NAND_RESULT_INVALID;
    info->stage = 0;
    return NAND_RESULT_OK;
}

s32 NANDGetLength(NANDFileInfo* info, u32* length) {
    if (info->stage != 1) return NAND_RESULT_INVALID;
    *length = store.bytes();  // the save thread is idle
    return NAND_RESULT_OK;
}

// Only the whole file at once, which is all the game does.
s32 NANDRead(NANDFileInfo* info, void* to, u32 bytes) {
    if (info->stage != 1 || info->accType != NAND_ACCESS_READ) return NAND_RESULT_INVALID;
    const Status status = run(Op::kRead, to, nullptr, bytes);
    return status == Status::kOk ? static_cast<s32>(bytes) : code(status);
}

s32 NANDWrite(NANDFileInfo* info, const void* from, u32 bytes) {
    if (info->stage != 1 || info->accType != NAND_ACCESS_WRITE) return NAND_RESULT_INVALID;
    const Status status = run(Op::kWrite, nullptr, from, bytes);
    return status == Status::kOk ? static_cast<s32>(bytes) : code(status);
}

#if GXB_DEVELOPER
// Waits for a write that is under way, whole as it is
void gxb_save_off(void) {
    if (started) OSLockMutex(&one_at_a_time);
    off = true;
    if (started) OSUnlockMutex(&one_at_a_time);
}
#endif

bool gxb_save_busy(void) { return started && !job.done; }

bool gxb_save_is_older(void) {
    const bool was = older;
    older = false;
    return was;
}

}  // extern "C"
