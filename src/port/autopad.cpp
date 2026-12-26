// SPDX-License-Identifier: GPL-3.0-only
//
// Scripted input (H03): the port's part. gxb/autopad.h has the interface, gxb/pad_script.h reads the script.
//
// The script's clock is the reads of the pad, not the time: one in each step of the game. So two runs give the game the same input
// at the same step, however long the pictures take. Loading does take a number of steps that differs from run to run on a console, so
// a line that has to be exact counts from a place that comes after it.
//
// Memory: 25 KB of statics (`xbe`), in developer builds only.
#include "gxb/autopad.h"

#if GXB_DEVELOPER
#include <xtl.h>

#include "gxb/log.h"
#include "gxb/pad_script.h"
#include "sdk/wpad/remote.h"

namespace {

constexpr char kFile[] = "D:\\script.txt";
constexpr int kLines = 200, kPlaces = 16;

pad_script::Script<kLines> script;
char text[8192];
struct Place {
    char name[24];
    int at;
} places[kPlaces];
int reads = -1;  // the number of the last read
bool on;
GxbScriptPad pad;

int reached(const char* name) {
    for (const Place& place : places) {
        if (!strcmp(place.name, name)) return place.at;
    }
    return -1;
}

bool stage(const char* name, int scenario) {
    const int answer = gxb_autopad_stage(name, scenario);
    if (answer < 0) gxb_log("[script] there is no stage %s with a star %d: the line is left out", name, scenario);
    return answer != 0;
}

}  // namespace

extern "C" {

void gxb_autopad_start() {
    const HANDLE file = CreateFileA(kFile, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD bytes = 0;
    const bool good = ReadFile(file, text, sizeof text - 1, &bytes, nullptr);
    CloseHandle(file);
    text[good ? bytes : 0] = 0;
    if (!good || bytes == sizeof text - 1) return gxb_log("[script] %s can't be read, or is too long", kFile);
    if (!script.read(text)) return gxb_log("[script] line %d can't be understood; nothing of the script is played", script.bad);
    on = true;
    gxb::remote_hooks.step = gxb_autopad_step;
    gxb_log("[script] %d lines. The controller only quits, and no save is read or written", script.count);
}

int gxb_autopad_on() { return on; }

const GxbScriptPad* gxb_autopad_read() {
    const pad_script::Pad now = script.at(++reads, reached, stage);
    pad.buttons = now.buttons;
    for (int i = 0; i < 4; ++i) pad.stick[i] = now.stick[i / 2][i % 2];
    return &pad;
}

void gxb_autopad_place(const char* name) {
    if (reached(name) >= 0) return;
    for (Place& place : places) {
        if (place.name[0]) continue;
        strncpy(place.name, name, sizeof place.name - 1);
        place.at = reads + 1;  // the read that this step is about to make
        return gxb_log("[script] place %s", name);
    }
}

}  // extern "C"
#endif
