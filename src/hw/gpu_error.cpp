// What the graphics chip refuses. SPDX-License-Identifier: GPL-3.0-or-later
//
// RXDK's Direct3D answers an error of the chip with DbgPrint and then `int3`, in CMiniport::ServiceGrInterrupt (a method or a value the
// chip refuses) and ServiceFifoInterrupt (a word that is no command). Both run in Direct3D's DPC, where no thread's crash handler
// reaches, so on a console the whole machine is expected to stop, with nothing in any log. These are the only two int3 in the library.
//
// In the graphics test (GXB_GFX_TEST=1; CMakeLists.txt links it with --wrap) this takes DbgPrint's place: the first error is drawn on the
// screen by the CPU, and the machine stands. Needs no disk.
//
// The same DPC also never ends while an interrupt of the chip stays that it doesn't clear, such as PFIFO's bits other than 0, 12, 20
// and 24. Threads stand still then, but it goes on calling our vertical blank callback. So when the watchdog's thread hasn't run for
// 5 seconds of blanks, the chip's registers go on the screen.
#if GXB_GFX_TEST
#include <stdarg.h>
#include <stdint.h>

#include "gxb/clock.h"
#include "gxb/log_core.h"
#include "hw/video.h"
#include "port/splash_simple.h"

extern "C" {
__attribute__((used)) char gxb_gpu_error[600];      // the same text, for whoever looks for it in memory
}

namespace {

uint32_t reg(uint32_t offset) { return *reinterpret_cast<volatile uint32_t*>(0xFD000000u + offset); }

GXB_INTEGER_ONLY uint32_t print(char* out, uint32_t room, const char* format, ...) {
    va_list args;
    va_start(args, format);
    bool cut;
    const uint32_t used = gxb::core::format_text(out, room, &cut, format, args);
    va_end(args);
    return used;
}

// GET and what the chip has fetched last. It is some words ahead of what it draws
char* place(char* p, char* end) {
    const uint32_t at = reg(0x3244) & 0x07FFFFFC;
    p += print(p, static_cast<uint32_t>(end - p), "GET %08x PUT %08x\n", at, reg(0x3240));
    const volatile uint32_t* const words = reinterpret_cast<const volatile uint32_t*>(0xF0000000u | at);
    if (at >= 64 && at < 0x04000000)
        for (int i = -16; i < 0; i += 2) p += print(p, static_cast<uint32_t>(end - p), "%08x %08x\n", words[i], words[i + 1]);
    return p;
}

[[noreturn]] void show() {
    const gxb::SplashState screen = {"", 0, "GPU ERROR", 0, 0, gxb_gpu_error};
    for (const gxb::video::Picture& picture : gxb::video::pictures)
        if (picture.pixels) gxb::splash_draw({picture.pixels, 640, 480, picture.pitch}, screen);
    __asm__ volatile("sfence");
    for (;;) __asm__ volatile("pause");
}

volatile uint32_t blanks_alone;

}  // namespace

// From the watchdog's thread, once a second
void gxb_gpu_error_alive() { blanks_alone = 0; }

// From the vertical blank, in Direct3D's DPC
void gxb_gpu_error_blank() {
    blanks_alone = blanks_alone + 1;
    if (blanks_alone < 300) return;
    char* p = gxb_gpu_error;
    char* const end = p + sizeof gxb_gpu_error;
    p += print(p, sizeof gxb_gpu_error, "NO THREAD RUNS\nINTR %08x\nFIFO %08x %08x\nDRAW %08x %08x\nMETHOD %08x DATA %08x\nSTATUS %08x %08x\nPUSH %x PULL %x DMA %08x\n",
               reg(0x0100), reg(0x2100), reg(0x2080), reg(0x400100), reg(0x400108), reg(0x400704), reg(0x400708), reg(0x400700), reg(0x3214),
               reg(0x3220), reg(0x3250), reg(0x3228));
    place(p, end);
    show();
}

// stack: where DbgPrint returns to, then its arguments
extern "C" __attribute__((used)) void gxb_direct3d_said(const uint32_t* stack) {
    // add esp, n; int3
    const uint8_t* const after = reinterpret_cast<const uint8_t*>(stack[0]);
    if (after[0] != 0x83 || after[1] != 0xC4 || after[3] != 0xCC) return;
    const bool drawing = after[2] == 0x1C;      // seven arguments: ServiceGrInterrupt. Else four: ServiceFifoInterrupt
    char* p = gxb_gpu_error;
    char* const end = p + sizeof gxb_gpu_error;
    const auto room = [&] { return static_cast<uint32_t>(end - p); };
    if (drawing) p += print(p, room(), "METHOD %04x DATA %08x\nCLASS %x SOURCE %x\n", stack[5], stack[6], stack[4], stack[2]);
    else p += print(p, room(), "NO COMMAND %08x %08x\nDMA STATE %08x\n", stack[3], stack[4], reg(0x3228));
    place(p, end);
    show();
}

__asm__(
    ".globl ___wrap_DbgPrint\n"
    "___wrap_DbgPrint:\n"
    "    pushl %esp\n"
    "    call _gxb_direct3d_said\n"
    "    addl $4, %esp\n"
    "    xorl %eax, %eax\n"
    "    ret\n");
#endif
