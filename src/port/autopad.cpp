// SPDX-License-Identifier: GPL-3.0-only
//
// Scripted input (H03): the port's part. gxb/autopad.h has the interface, gxb/pad_script.h reads the script.
//
// The script's clock is the reads of the pad, not the time: one in each step of the game. So two runs give the game the same input
// at the same step, however long the pictures take. Loading does take a number of steps that differs from run to run on a console, so
// a line that has to be exact counts from a place that comes after it.
//
// Memory: 30 KB of statics (`xbe`), in developer builds only.
#include "gxb/autopad.h"

#if GXB_DEVELOPER
#include <stdio.h>

#include <xtl.h>

#include "gxb/clock.h"
#include "gxb/frame.h"
#include "gxb/log.h"
#include "gxb/pad_script.h"
#include "gxb/report.h"
#include "gxb/skip.h"
#include "sdk/wpad/remote.h"

namespace {

constexpr char kFile[] = "D:\\script.txt";
constexpr int kLines = 160, kPlaces = 96;

pad_script::Script<kLines> script;
char text[8192];
struct Place {
    char name[24];
    int at;
} places[kPlaces];
int reads = -1;  // the number of the last read
bool on;
GxbScriptPad pad;

// state.bin: a head, then records. A scene's start is a record too, with a step that never comes, and its name instead of the numbers.
// Written about once a second, into the drive's cache: a run that ends without warning loses less than that.
constexpr unsigned kTogether = 64;
constexpr struct {
    char magic[4] = {'G', 'X', 'S', 'H'};
    unsigned version = 1, parts = GXB_STATE_PARTS, record = sizeof(GxbStateRecord);
} kHead;
GxbStateRecord records[kTogether];
unsigned waiting, hashed;
unsigned long long spent;  // ns, on hashing
HANDLE states = INVALID_HANDLE_VALUE, details = INVALID_HANDLE_VALUE;

HANDLE create(const char* path) {
    return CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

void write(HANDLE& file, const void* data, unsigned bytes) {
    DWORD done = 0;
    if (file == INVALID_HANDLE_VALUE || (WriteFile(file, data, bytes, &done, nullptr) && done == bytes)) return;
    gxb_log("[state] can't write any more: the drive is full?");
    CloseHandle(file);
    file = INVALID_HANDLE_VALUE;
}

// The scenes in the order of play, and the steps of the last one, for gxb_autopad_where
struct {
    char stage[32];
    int scenario;
} here, before;
unsigned scenes, steps;

void step() {
    ++steps;
    gxb_autopad_step();
    if (!on) return;
    const unsigned long long before = gxb_time_ns();
    gxb_statehash_step();
    gxb_roam_step();
    spent += gxb_time_ns() - before;
}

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

void whole() {
    gxb_frame_whole_steps(1);
    gxb_log("[script] from here every step does all of its work, drawn or not");
}

void slow() {
    gxb_scenes_slow = true;
    gxb_log("[script] from here a scene that is skipped runs no faster");
}

}  // namespace

extern "C" {

void gxb_autopad_start() {
    gxb::remote_hooks.step = step;
    const HANDLE file = CreateFileA(kFile, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD bytes = 0;
    const bool good = ReadFile(file, text, sizeof text - 1, &bytes, nullptr);
    CloseHandle(file);
    text[good ? bytes : 0] = 0;
    if (!good || bytes == sizeof text - 1) return gxb_log("[script] %s can't be read, or is too long", kFile);
    if (!script.read(text)) return gxb_log("[script] line %d can't be understood; nothing of the script is played", script.bad);
    on = true;
    states = create(GXB_DATA_DIR "\\state.bin");
    write(states, &kHead, sizeof kHead);
    gxb_log("[script] %d lines. The controller only quits, and no save is read or written", script.count);
}

int gxb_autopad_on() { return on; }

const GxbScriptPad* gxb_autopad_read() {
    const pad_script::Pad now = script.at(++reads, reached, stage, gxb_statehash_details, whole, gxb_autopad_miss, slow, gxb_autopad_star, gxb_roam, gxb_roam_fault);
    pad.buttons = now.buttons;
    for (int i = 0; i < 4; ++i) pad.stick[i] = now.stick[i / 2][i % 2];
    gxb_roam_pad(&pad);
    return &pad;
}

const GxbScriptPad* gxb_autopad_last() { return &pad; }

void gxb_autopad_record(const GxbStateRecord* record) {
    records[waiting++] = *record;
    if (waiting == kTogether) {
        write(states, records, sizeof records);
        waiting = 0;
    }
    if (record->step == ~0u || ++hashed % 1024) return;
    gxb_log("[state] %u steps, %u actors now, %u us for each of the last 1024", hashed, record->actors, static_cast<unsigned>(spent / 1024 / 1000));
    spent = 0;
}

void gxb_autopad_scene(unsigned number, const char* scene, const char* stage) {
    GxbStateRecord start = {number, ~0u, 0, {}};
    strncpy(reinterpret_cast<char*>(start.part), stage[0] ? stage : scene, sizeof start.part - 1);
    gxb_log("[state] scene %u: %s %s", number, scene, stage);
    gxb_autopad_record(&start);
    if (stage[0]) gxb_autopad_place(stage);
}

void gxb_autopad_details(const char* line, unsigned length) {
    if (details == INVALID_HANDLE_VALUE) details = create(GXB_DATA_DIR "\\state.txt");
    write(details, line, length);
}

void gxb_autopad_begins(const char* name, int scenario) {
    before = here;
    snprintf(here.stage, sizeof here.stage, "%s", name);
    here.scenario = scenario;
    ++scenes;
    steps = 0;
}

unsigned gxb_autopad_where(char* where, unsigned size) {
    snprintf(where, size, "%s:%d, step %u, after %s:%d", here.stage, here.scenario, steps, before.stage[0] ? before.stage : "nothing", before.scenario);
    return scenes;
}

int gxb_autopad_float(unsigned* control, unsigned* tags, unsigned* sse) {
    unsigned short old[14];  // fnstenv masks the exceptions, so it is loaded again
    __asm__ volatile("fnstenv %0\n\tfldenv %0\n\tstmxcsr %1" : "=m"(old), "=m"(*sse));
    *control = old[0];
    *tags = old[4];
    return gxb_float_mode_ok();
}

void gxb_autopad_place(const char* name) {
    if (!on || reached(name) >= 0) return;
    for (Place& place : places) {
        if (place.name[0]) continue;
        strncpy(place.name, name, sizeof place.name - 1);
        place.at = reads + 1;  // the read that this step is about to make
        gxb_log("[script] place %s", name);
        if (!strcmp(name, "stage") && pad.buttons) gxb_log("[script] the stage begins with buttons held: %x", pad.buttons);
        return;
    }
}

void gxb_autopad_again(const char* name) {
    static struct {
        const char* name;
        unsigned times;
    } all[6];
    for (auto& one : all) {
        if (one.name && strcmp(one.name, name)) continue;
        one.name = name;
        char numbered[24];
        snprintf(numbered, sizeof numbered, "%s%u", name, ++one.times);
        return gxb_autopad_place(numbered);
    }
}

}  // extern "C"
#endif
