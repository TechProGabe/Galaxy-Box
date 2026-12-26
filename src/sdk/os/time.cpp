// SPDX-License-Identifier: GPL-3.0-only
//
// OSGetTime on gxb_time_ns(), the calendar, and what is left of the Wii's processor (S04).
#include "gxb/clock.h"
#include "sdk/os/sched.h"

namespace gxb::os {
namespace {

s64 date_base;  // OSGetTime at tick 0 of the clock. OSTime counts from 1 January 2000, in local time

constexpr s64 kSecond = GXB_OS_TICKS_PER_SECOND;

// Days since 1 January of year 0 in today's calendar.
constexpr s32 kDaysTo2000 = 730485;

s32 days_before(s32 year) { return year * 365 + (year + 3) / 4 - (year + 99) / 100 + (year + 399) / 400; }

}  // namespace

// Once, so the date can't jump when somebody sets the console's clock.
void set_date_base() {
    date_base = static_cast<s64>(gxb_ns_to_os_ticks(kernel::local_time_ns())) - static_cast<s64>(gxb_os_ticks());
}

}  // namespace gxb::os

using namespace gxb::os;

extern "C" {

OSTime __OSGetSystemTime(void) { return static_cast<OSTime>(gxb_os_ticks()); }
OSTime __OSTimeToSystemTime(OSTime time) { return time - date_base; }

OSTime OSGetTime(void) {
    current_thread();  // the first call sets the date
    return static_cast<OSTime>(gxb_os_ticks()) + date_base;
}

OSTick OSGetTick(void) { return static_cast<unsigned int>(OSGetTime()); }

void OSTicksToCalendarTime(OSTime ticks, OSCalendarTime* out) {
    s64 part = ticks % kSecond;
    if (part < 0) part += kSecond;
    s64 seconds = (ticks - part) / kSecond;
    s64 days = seconds / 86400;
    s32 second = static_cast<s32>(seconds - days * 86400);
    if (second < 0) {
        second += 86400;
        --days;
    }
    // Whole units of the SDK's own macros: 486 ticks are 8 us, 60750 are 1 ms.
    out->usec = static_cast<int>(part * 8 / 486 % 1000);
    out->msec = static_cast<int>(part / 60750 % 1000);
    out->sec = second % 60;
    out->min = second / 60 % 60;
    out->hour = second / 3600;

    s32 day = static_cast<s32>(days) + kDaysTo2000;
    s32 year = day / 365;
    while (days_before(year) > day) --year;
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    s32 in_year = day - days_before(year);
    out->wday = (day + 6) % 7;
    out->year = year;
    out->yday = in_year;
    static const unsigned char lengths[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    s32 month = 0;
    for (;; ++month) {
        s32 length = lengths[month] + (month == 1 && leap);
        if (in_year < length) break;
        in_year -= length;
    }
    out->mon = month;
    out->mday = in_year + 1;
}

// --- the PowerPC -------------------------------------------------------------------------------------------------------

// The sound code's interrupt handlers set a context of their own while they run. Nothing is saved in one here; it is only
// remembered, so that asking gives back what was set.
void OSSetCurrentContext(OSContext* now) {
    Masked off;
    if (in_interrupt()) interrupt_context = now;
}

OSContext* OSGetCurrentContext(void) {
    Masked off;
    if (in_interrupt() && interrupt_context) return interrupt_context;
    static OSContext nobody;
    OSThread* thread = current_thread();
    return thread ? &thread->context : &nobody;
}

void OSClearContext(OSContext* cleared) { cleared->mode = cleared->state = 0; }

u32 OSGetStackPointer(void) {
    return static_cast<u32>(reinterpret_cast<__UINTPTR_TYPE__>(__builtin_frame_address(0)));
}

// The machine state register. The only bit that means something here is "interrupts on".
u32 PPCMfmsr(void) { return interrupts_off() ? 0 : 0x8000; }
void PPCMtmsr(u32 state) { OSRestoreInterrupts((state & 0x8000) != 0); }

// The Wii's processor may reorder what other chips see. This one doesn't, outside write-combined memory, which has its own
// flush (S03). The compiler still has to keep the order.
void PPCSync(void) { __asm__ volatile("" : : : "memory"); }

}  // extern "C"
