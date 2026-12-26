// What the graphics chip refuses. SPDX-License-Identifier: GPL-3.0-or-later
//
// Only for the graphics test (GXB_GFX_TEST=1): the first error stands on the screen, drawn by the CPU. src/hw/chip_error.cpp notices it,
// for every build, and gets it to the disk.
//
// The same DPC also never ends while an interrupt of the chip stays that it doesn't clear, such as PFIFO's bits other than 0, 12, 20
// and 24. Threads stand still then, but it goes on calling our vertical blank callback. So when the watchdog's thread hasn't come back
// from its wait for 5 seconds of blanks, the chip's registers go on the screen.
#if GXB_GFX_TEST
#include "hw/gpu_error.h"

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

void close() {
    __asm__ volatile("sfence");
    // What the chip has fetched last, only for whoever reads the memory. It is some words ahead of what it draws
    const uint32_t at = reg(0x3244) & 0x07FFFFFC;
    const volatile uint32_t* const words = reinterpret_cast<const volatile uint32_t*>(0xF0000000u | at);
    char* const end = gxb_gpu_error + sizeof gxb_gpu_error;
    if (at >= 64 && at < 0x04000000)
        for (int i = -16; i < 0; ++i) text += print(text, static_cast<uint32_t>(end - text), "%08x ", words[i]);
}

volatile uint32_t blanks_alone;
volatile bool waits;

}  // namespace

// Around each wait of the watchdog's thread. While it writes a report the disk may keep it for longer than 5 seconds
void gxb_gpu_error_waits(bool now) { waits = now, blanks_alone = 0; }

// From the vertical blank, in Direct3D's DPC
void gxb_gpu_error_blank() {
    if (!waits) return;
    blanks_alone = blanks_alone + 1;
    if (blanks_alone < 300 || gxb_gpu_error[0]) return;  // an error that is on the screen says more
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
    for (;;) __asm__ volatile("pause");
}

// stack: where DbgPrint returns to, then its arguments. Twice: at once, in case that no thread ever runs again, and when the report is on
// the disk, over what the chip has drawn since.
void gxb_gpu_error_show(const uint32_t* stack, bool drawing) {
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
#endif
