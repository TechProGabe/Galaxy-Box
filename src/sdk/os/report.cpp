// The game's own messages and stops (S01): OSReport goes to boot.log, and OSPanic ends in a crash report.
//
// The game's crash screen (JUTException) stays silent: crashes go to src/hw/crash.cpp, never to an OSErrorHandler.
#include <revolution.h>

#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/log_core.h"

extern "C" {

u32 __OSFpscrEnableBits;  // which FPU errors stop a Wii. Written by JUTException, read by nobody here

// Each line of the text becomes a line of the log. A call that doesn't end its line does so here all the same.
void OSVReport(const char* format, va_list args) {
    char text[gxb::core::kLine];
    gxb::core::format_text(text, sizeof text, nullptr, format, args);
    for (const char* line = text; *line;) {
        int length = 0;
        while (line[length] && line[length] != '\n') ++length;
        if (length) gxb_log("%.*s", length, line);
        line += length;
        if (*line) ++line;
    }
}

void OSReport(const char* format, ...) {
    va_list args;
    va_start(args, format);
    OSVReport(format, args);
    va_end(args);
}

void OSPanic(const char* file, int line, const char* format, ...) {
    char text[128];
    va_list args;
    va_start(args, format);
    gxb::core::format_text(text, sizeof text, nullptr, format, args);
    va_end(args);
    gxb_fatal("%s:%d: %s", file, line, text);
}

void PPCHalt() { gxb_fatal("PPCHalt"); }  // the message is in the log just before

OSErrorHandler OSSetErrorHandler(OSError error, OSErrorHandler handler) {
    static OSErrorHandler handlers[OS_ERROR_FPE + 1];
    if (error > OS_ERROR_FPE) return nullptr;
    OSErrorHandler before = handlers[error];
    handlers[error] = handler;
    return before;
}

void OSFillFPUContext(OSContext*) {}  // only called by an OSErrorHandler, and those never run

}
