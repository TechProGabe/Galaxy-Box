// The watchdog thread, the black box and the LED (S01). The interface is gxb/watchdog.h, when a hang is a hang is in
// gxb/watchdog_core.h. This thread also writes crash reports, on its own stack.
//
// Memory: 512 bytes for the sector, about 100 of state; a 16 KB stack (system.stack_watchdog).
//
// The black box is E:\UDATA\<title id>\blackbox.txt, one sector, rewritten in place every second past the file cache. After a
// freeze that stops even this thread, it still says what the second before was like; the next start copies it to boot.log.
//
// Why it can't damage anything: it is an ordinary file of our own, and every write is the same 512 bytes at offset 0 of it.
// The first write gives the file its place on the disk; after that it never grows, so the file system has no reason to touch
// its table of who owns which part of the disk. A power cut can at worst spoil this one sector, and the checksum shows that.
// Writing to a fixed place on the disk without the file system would also work after a crash inside the file system, but one
// wrong number there would destroy somebody's saves, so we don't.
//
// The LED registers and patterns are from Prime-X, xbox/src/hw/xhw_led.c (429ece07, GPL-3.0-or-later).
#include "gxb/watchdog.h"

#include "gxb/audio.h"
#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/report.h"
#include "gxb/watchdog_core.h"
#include "gxb_build_id.h"
#include "hw/gpu_error.h"

namespace gxb::hw {
namespace {

alignas(core::kSector) char sector[core::kSector];  // the disk writes it straight from here, so it has a sector's alignment
HANDLE box = INVALID_HANDLE_VALUE;

KEVENT wake;
PKTHREAD self;
volatile bool stopping, stopped;
volatile uint32_t frames, progress;
volatile LONG loading;
int (*volatile buttons_held)();
volatile bool triggers, triggers_new;

// The system chip blinks the LED by itself: four steps, red in the high half and green in the low half, the first step on top.
enum Led : uint8_t { kLedCrash = 0xA0 /* red, off */, kLedHang = 0xAA /* orange, off */ };
void led(uint8_t steps) {
    HalWriteSMBusValue(0x20, 8, FALSE, steps);
    HalWriteSMBusValue(0x20, 7, FALSE, 1);
}
void led_back() { HalWriteSMBusValue(0x20, 7, FALSE, 0); }  // to the system chip

uint32_t free_kb() {
    MM_STATISTICS stats = {};
    stats.Length = sizeof stats;
    return MmQueryStatistics(&stats) < 0 ? 0 : stats.AvailablePages * 4;
}

__attribute__((format(printf, 3, 4))) uint32_t print(char* out, uint32_t room, const char* format, ...) {
    va_list args;
    va_start(args, format);
    uint32_t used = core::format_text(out, room, nullptr, format, args);
    va_end(args);
    return used;
}

void open_box() {
    if (!log_on_e()) return;
    box = CreateFileA(GXB_DATA_DIR "\\blackbox.txt", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (box == INVALID_HANDLE_VALUE) return gxb_log("no black box: error %lu", GetLastError());
    IO_STATUS_BLOCK status = {};
    LARGE_INTEGER start = {};
    NTSTATUS result = NtReadFile(box, nullptr, nullptr, nullptr, &status, sector, core::kSector, &start);
    if (result < 0 || status.Information != core::kSector) return gxb_log("black box: new");
    if (!core::box_good(sector)) return gxb_log("black box: not readable, the power may have gone while it was written");
    if (!memcmp(sector + core::kBoxText, "left", 4)) return gxb_log("the last run ended normally");
    uint32_t end = core::kSector - 1;
    while (end > core::kBoxText && sector[end - 1] == ' ') --end;
    if (core::box_before_reset(sector)) {
        gxb_log("the last run ended while L + R were held: a reset with L + R + Back + Black, unless somebody saw it freeze");
        end = core::kBoxText + core::first_line(sector + core::kBoxText, end - core::kBoxText);  // the rest is in boot_prev.log
    } else {
        gxb_log("the last run did not end normally. Its black box:");
    }
    for (uint32_t at = core::kBoxText; at < end;) {
        uint32_t length = 0;
        while (at + length < end && sector[at + length] != '\r' && sector[at + length] != '\n') ++length;
        if (length) gxb_log("[box] %.*s", static_cast<int>(length), sector + at);
        at += length + 1;
    }
}

void write_box(const char* state, bool with_crash) {
    if (box == INVALID_HANDLE_VALUE) return;
    char* text = sector + core::kBoxText;
    constexpr uint32_t room = core::kSector - core::kBoxText;
    uint32_t ms = log_ms();
    uint32_t used = print(text, room, "%s after %u.%03u s, frame %u, loading %ld, progress %u, %u KB free, build %s\r\n", state,
                          ms / 1000, ms % 1000, frames, loading, progress, free_kb(), GXB_BUILD_ID);
    if (with_crash) {
        used += crash_headline(text + used, room - used - 2);
        text[used++] = '\r';
        text[used++] = '\n';
    }
    used += log_tail(text + used, room - used - 1);
    core::box_seal(sector, used);
    write_at(box, sector, core::kSector, 0);
}

void report_hang(uint32_t seconds) {
    led(kLedHang);  // first: the disk may be what hangs
    write_box("hung", false);
    say("[hang] no frame for %u s: frame %u, loading %ld, progress %u", seconds, frames, loading, progress);
    say_build();
    say_threads();
    say_memory();
    say("[hang] end");
    log_copy("hang.log");
}

// The graphics chip can't go on, so no picture will come any more. Nobody waits ten seconds for that.
void report_chip() {
    led(kLedHang);
    gxb_audio_rest();
    write_box("graphics chip stopped", false);
    say("[hang] the graphics chip is stopped: frame %u, loading %ld, progress %u", frames, loading, progress);
    say_build();
    say_threads();
    say_memory();
    say("[hang] end");
    log_copy("hang.log");
    stop_other_threads();
    chip_reported();
}

void check_buttons() {
    int (*held)() = buttons_held;
    if (!held || !held()) return;
    say("reset by the player");
    HalReturnToFirmware(HalQuickRebootRoutine);
}

void watch(void*) {
    core::HangCheck check;
    bool hung = false, reported = false;
    uint32_t naps = 0;
    for (;;) {
        LARGE_INTEGER wait;
        wait.QuadPart = hung || reported ? -2500000ll : -10000000ll;  // a quarter second, or one
#if GXB_GFX_TEST
        gxb_gpu_error_waits(true);
#endif
        KeWaitForSingleObject(&wake, Executive, KernelMode, FALSE, &wait);
#if GXB_GFX_TEST
        gxb_gpu_error_waits(false);
#endif
        if (crashed && !reported) {
            report_crash();
            reported = true;
        }
        if (stopping && !stopped) {
            if (!reported) led_back(), write_box("left", false);  // only this thread touches `sector`
            stopped = true;
        }
        if (!reported && !stopping && check_chip()) {
            // As after a crash: the log's thread stays out of the way, and a crash that comes now has nothing to add
            if (!chip_stopped()) {
                log_write(true);
                log_copy("hang.log");
            } else if (!InterlockedExchange(&crashed, 1)) {
                report_chip();
                reported = true;
            }
        }
        if (reported || hung) check_buttons();
        if (reported || stopping) continue;
        if (triggers_new && !hung) {
            triggers_new = false;
            write_box(core::kBoxTriggers, false);  // first of all: there may be a tenth of a second left
            continue;
        }
        if (hung && ++naps % 4) continue;
        // The disk comes last. Somebody may be stuck in the middle of a write, and then this thread is too
        switch (check.step(gxb_time_ns(), frames, progress, loading > 0 || frames == 0)) {
            case core::HangCheck::kFine: break;
            case core::HangCheck::kHang:
                hung = true;
                report_hang(check.stood_seconds);
                continue;
            case core::HangCheck::kStillHung: break;
            case core::HangCheck::kBack:
                hung = false;
                led_back();
                gxb_log("[hang] going again after %u s", check.stood_seconds);
                break;
        }
        if (!hung) write_box(triggers ? core::kBoxTriggers : "running", false);  // else it keeps the moment of the hang
        if (log_behind()) log_write(true);  // when the game never lets the log's own thread run
        check_stacks();
        check_divisions();
    }
}

DWORD WINAPI watchdog_thread(void*) {
    gxb_float_mode_set();
    self = KeGetCurrentThread();
    gxb_crash_guard(watch, nullptr, "watchdog");
    return 0;
}

}  // namespace

bool wake_watchdog() {
    if (!self || self == KeGetCurrentThread()) return false;
    KeSetEvent(&wake, 0, FALSE);
    return true;
}

void report_crash() {
    led(kLedCrash);
    gxb_audio_rest();
    write_box("crashed", true);
    say_crash();
    log_copy("crash.log");
    stop_other_threads();
}

}  // namespace gxb::hw

using namespace gxb::hw;

extern "C" {

void gxb_watchdog_start(void) {
    open_box();
    KeInitializeEvent(&wake, SynchronizationEvent, FALSE);
    // GXB_POOL("system.stack_watchdog", 16 * 1024)
    HANDLE thread = CreateThread(nullptr, 16 * 1024, watchdog_thread, nullptr, 0, nullptr);
    if (!thread) return gxb_log("no thread for the watchdog");
    SetThreadPriority(thread, THREAD_PRIORITY_TIME_CRITICAL);  // or a busy hang would keep it from ever running
    CloseHandle(thread);
}

void gxb_watchdog_frame(void) { frames = frames + 1; }
void gxb_watchdog_progress(void) { progress = progress + 1; }
void gxb_watchdog_loading(int on) { on ? InterlockedIncrement(&loading) : InterlockedDecrement(&loading); }
void gxb_watchdog_reset_buttons(int (*held)(void)) { buttons_held = held; }

void gxb_watchdog_triggers(int down) {
    if (triggers == (down != 0)) return;
    triggers = down != 0;
    if (!down) return;  // the next second's box says so
    triggers_new = true;
    wake_watchdog();
}

void gxb_watchdog_stop(void) {
    gxb_log_flush();
    if (!self) return;
    stopping = true;
    KeSetEvent(&wake, 0, FALSE);
    for (int i = 0; i < 100 && !stopped; ++i) sleep_ms(10);
}

}
