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
#include "nv2a/gfx_test.h"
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

// One line of the screen and of the text. The owner's photo is of a television: big letters, few words
int32_t row;
char* text;
void line(int32_t scale, const char* format, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0) {
    char* const end = gxb_gpu_error + sizeof gxb_gpu_error;
    char now[48];
    print(now, sizeof now, format, a, b, c);
    text += print(text, static_cast<uint32_t>(end - text), "%s\n", now);
    for (const gxb::video::Picture& picture : gxb::video::pictures)
        if (picture.pixels) gxb::splash_line({picture.pixels, 640, 480, picture.pitch}, row, scale, now);
    row += 10 * scale;
}

void open() {
    for (const gxb::video::Picture& picture : gxb::video::pictures)
        for (uint32_t i = 0; picture.pixels && i < picture.pitch / 4 * 480; ++i) picture.pixels[i] = 0;
    row = 60, text = gxb_gpu_error;
    line(3, "GPU ERROR");
    row += 10;
    line(2, gxb::nv2a::test_where);
    row += 10;
}

[[noreturn]] void close() {
    __asm__ volatile("sfence");
    // What the chip has fetched last, only for whoever reads the memory. It is some words ahead of what it draws
    const uint32_t at = reg(0x3244) & 0x07FFFFFC;
    const volatile uint32_t* const words = reinterpret_cast<const volatile uint32_t*>(0xF0000000u | at);
    char* const end = gxb_gpu_error + sizeof gxb_gpu_error;
    if (at >= 64 && at < 0x04000000)
        for (int i = -16; i < 0; ++i) text += print(text, static_cast<uint32_t>(end - text), "%08x ", words[i]);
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
    open();
    line(3, "NO THREAD RUNS");
    line(2, "METHOD %08x DATA %08x", reg(0x400704), reg(0x400708));
    line(2, "INTR %08x", reg(0x0100));
    line(2, "FIFO %08x %08x", reg(0x2100), reg(0x2080));
    line(2, "DRAW %08x %08x", reg(0x400100), reg(0x400108));
    line(2, "STATUS %08x %08x", reg(0x400700), reg(0x3214));
    line(2, "PUSH %x PULL %x DMA %08x", reg(0x3220), reg(0x3250), reg(0x3228));
    line(2, "GET %08x PUT %08x", reg(0x3244), reg(0x3240));
    close();
}

// stack: where DbgPrint returns to, then its arguments
extern "C" __attribute__((used)) void gxb_direct3d_said(const uint32_t* stack) {
    // add esp, n; int3
    const uint8_t* const after = reinterpret_cast<const uint8_t*>(stack[0]);
    if (after[0] != 0x83 || after[1] != 0xC4 || after[3] != 0xCC) return;
    const bool drawing = after[2] == 0x1C;      // seven arguments: ServiceGrInterrupt. Else four: ServiceFifoInterrupt
    open();
    if (drawing) {
        line(5, "METHOD %04x", stack[5]);
        line(5, "DATA %08x", stack[6]);
        line(2, "CLASS %x SOURCE %x", stack[4], stack[2]);
    } else {
        line(5, "NO COMMAND");
        line(3, "%08x %08x", stack[3], stack[4]);
        line(2, "DMA STATE %08x", reg(0x3228));
    }
    line(2, "GET %08x PUT %08x", reg(0x3244), reg(0x3240));
    close();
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
