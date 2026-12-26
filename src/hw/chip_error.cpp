// Errors of the graphics chip. SPDX-License-Identifier: GPL-3.0-or-later
//
// RXDK's Direct3D answers an error of the chip with DbgPrint and then `int3`, in CMiniport::ServiceGrInterrupt (a method or a value the
// chip refuses) and ServiceFifoInterrupt (a word that is no command). Both run in Direct3D's DPC, where no thread's crash handler
// reaches, so on a console the whole machine is expected to stop, with nothing in any log. These are the only two int3 in the library.
//
// CMakeLists.txt links with --wrap, so this takes DbgPrint's place, and steps over the int3. It only notes what happened: nothing may wait
// there. The watchdog writes it to boot.log and hang.log. Then:
//
// - Refused by the drawing part: the game goes on. The library has told the chip that it knows (0x400100) before it calls DbgPrint, and
//   right after the int3 it lets the chip take its next word (0x400720 = 1). What is lost is the one thing that was refused. For a method
//   that the chip doesn't know at all (bit 6 of the source) the library does just this, without a word; so does Linux's nouveau for all.
// - No command: the chip stops for good. The library would go on one word later. But then the chip reads the data of the broken command as
//   commands, and among those may be an address to draw to. So it gets no more words. What it has already taken it still draws, which the
//   library's own code after the int3 waits for. The watchdog reports, and the quit buttons work.
//
// tests/crash/test_reports.cpp runs both with the library's real code.
//
// In the graphics test (GXB_GFX_TEST=1) the first error of either kind stops the chip, and stays on the screen (src/hw/gpu_error.cpp).
#include "gxb/chip_core.h"
#include "gxb/log.h"
#include "gxb/report.h"
#include "hw/gpu_error.h"

namespace gxb::hw {
namespace {

enum : uint32_t {
    kDmaPush = 0x3220,      // bit 0: the chip may fetch words
    kDmaState = 0x3228,     // the command it is in; the top three bits: what is wrong
    kPut = 0x3240, kGet = 0x3244,
};
volatile uint32_t& reg(uint32_t offset) { return *reinterpret_cast<volatile uint32_t*>(0xFD000000u + offset); }

core::Refusals refused;
struct {
    bool happened;
    uint32_t get, jumped_from, word, state;
} no_command;
volatile bool stopped;

uint32_t kinds_said, total_said;  // the watchdog's
bool stop_said;

#if GXB_GFX_TEST
uint32_t shown[8];  // DbgPrint's arguments
bool shown_drawing;
#endif

}  // namespace

// stack: where DbgPrint returns to, then its arguments. True: it was an error of the chip, go on after the int3.
extern "C" __attribute__((used)) GXB_INTEGER_ONLY uint32_t gxb_direct3d_said(const uint32_t* stack) {
    // add esp, n; int3
    const uint8_t* const after = reinterpret_cast<const uint8_t*>(stack[0]);
    if (after[0] != 0x83 || after[1] != 0xC4 || after[3] != 0xCC) return false;
    const bool drawing = after[2] == 0x1C;      // seven arguments: ServiceGrInterrupt. Else four: ServiceFifoInterrupt
    if (stopped) return true;
    if (drawing && !refused.note({stack[2], stack[4], stack[5], stack[6], stack[7] & 0x7FFFFFFF})) return true;
    if (!drawing) no_command = {true, stack[2] & 0x7FFFFFFF, stack[3], stack[4], reg(kDmaState)};
    if (!drawing || GXB_GFX_TEST) {
        reg(kDmaPush) = reg(kDmaPush) & ~1u;
        stopped = true;
#if GXB_GFX_TEST
        for (uint32_t i = 0; i < (drawing ? 8u : 5u); ++i) shown[i] = stack[i];
        shown_drawing = drawing;
        gxb_gpu_error_show(shown, drawing);
#endif
    }
    wake_watchdog();
    return true;
}

bool chip_stopped() { return stopped; }

bool check_chip() {
    const uint32_t before = kinds_said, total = refused.total();
    for (; kinds_said < refused.kinds(); ++kinds_said) {
        const core::Refusal& one = refused[kinds_said];
        gxb_log("[chip] refused: class %02x method %04x data %08x, source %x, get %08x. %s%s", one.object_class, one.method,
                one.data, one.source, one.get, stopped ? "The chip gets no more words" : "Going on without it",
                kinds_said + 1 == core::Refusals::kKinds ? "; more kinds are only counted" : "");
    }
    // Once, or in every picture? A line at 10, 100, 1000 and so on tells, and can't fill the log
    if (total >= 10 && total / 10 >= total_said) {
        total_said = 1;
        while (total / 10 >= total_said) total_said *= 10;
        gxb_log("[chip] refused %u times by now", total);
    }
    if (stopped && !stop_said) {
        stop_said = true;
        if (no_command.happened) {
            gxb_log("[chip] no command: word %08x before get %08x, last jump from %08x, state %08x. The chip gets no more words", no_command.word,
                    no_command.get, no_command.jumped_from, no_command.state);
        }
        return true;
    }
    return kinds_said != before;
}

void chip_reported() {
#if GXB_GFX_TEST
    gxb_gpu_error_show(shown, shown_drawing);
#endif
}

void say_chip() {
    if (!refused.total()) return;
    say("[chip] refused %u times in this run, first:", refused.total());
    for (uint32_t i = 0; i < refused.kinds(); ++i) {
        const core::Refusal& one = refused[i];
        say("[chip]  class %02x method %04x data %08x, source %x, get %08x", one.object_class, one.method, one.data, one.source, one.get);
    }
}

}  // namespace gxb::hw

// After an error of the chip, this does the caller's `add esp, n` and goes on behind its int3. Any other text ends here: with --wrap there is
// no way on to the kernel's DbgPrint. __real_DbgPrint is not known to LTO, and the linker makes an __imp__DbgPrint that points to this.
__asm__(
    ".globl ___wrap_DbgPrint\n"
    "___wrap_DbgPrint:\n"
    "    pushl %esp\n"
    "    call _gxb_direct3d_said\n"
    "    addl $4, %esp\n"
    "    testl %eax, %eax\n"
    "    jne 1f\n"
    "    ret\n"  // eax is 0: a success
    "1:\n"
    "    popl %edx\n"
    "    movzbl 2(%edx), %ecx\n"
    "    addl %ecx, %esp\n"
    "    addl $4, %edx\n"
    "    jmp *%edx\n");
