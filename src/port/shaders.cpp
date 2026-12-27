// SPDX-License-Identifier: GPL-3.0-only
//
// Programs made while a stage loads (G16): when, and the files. gxb/shaders.h.
//
//   E:\TDATA\<title>\shaders\0.bin, 1.bin   the list, whole, with a number and a checksum
//
// A save goes over the older file, so a power cut leaves the newer one. Both have one size for good, so only the first save
// changes the file table. They have a folder of their own, because each write also changes a folder's sector, and the settings'
// spare copy shouldn't be in it. A list that is lost or damaged costs nothing but the short hitches of a first visit.
//
// Main and the drive's thread take turns with the list: while `job` isn't kNone it is the thread's.
#include "gxb/shaders.h"

#include <stdint.h>
#include <string.h>

#include "gxb/log.h"
#include "gxb/settings.h"

namespace gxb::gx {  // src/sdk/gx/backend.h
void* gx_list(uint32_t* bytes);
uint32_t gx_list_taken();
void gx_list_seal();
bool gx_list_stage(uint32_t name);
bool gx_list_note();
bool gx_list_make(unsigned most);
}  // namespace gxb::gx

extern "C" bool gxb_save_busy(void);  // src/sdk/nand/nand.cpp

namespace {

using namespace gxb;
using settings_io::Io;

#define FOLDER "E:\\TDATA\\" GXB_TITLE_ID_TEXT "\\shaders"
const char* const kFiles[2] = {FOLDER "\\0.bin", FOLDER "\\1.bin"};

// Some 50,000 instructions each. A stage's few hundred are made within a second or two of its load.
constexpr unsigned kEach = 8;
// In a stage, news are saved about once a minute: the console may be switched off at any time.
constexpr unsigned kPictures = 1800;
// But not while the stage loads, which takes 5 seconds on a slow disk: a save is a write, a flush and reading it back, in between its reads.
constexpr unsigned kLater = 300;

enum Job { kNone, kLoad, kSave };
int job;
void (*wake)();
bool loaded, unsaved, failed;
int newest;         // the file with the newest list, -1: neither
unsigned pictures;

char name[64];      // of the scene that is being built, and how many there were
unsigned names, seen;

void give(Job what) { __atomic_store_n(&job, what, __ATOMIC_RELEASE), wake(); }

uint32_t hash(const char* text) {
    uint32_t h = 2166136261u;
    for (; *text; ++text) h = (h ^ static_cast<unsigned char>(*text)) * 16777619u;
    return h;
}

uint32_t load(int file, void* list, uint32_t size) {
    unsigned bytes = 0;
    if (settings_io::read(kFiles[file], list, size, bytes) != Io::kOk) bytes = 0;
    if (bytes != size) memset(list, 0, 4);  // not a list
    return gx::gx_list_taken();
}

}  // namespace

void gxb_shaders_stage(const char* scene, const char* stage) {
    unsigned at = 0;
    const char* const parts[] = {scene, "/", stage};
    for (const char* from : parts)
        for (; *from && at + 1 < sizeof name; ++from) name[at++] = *from;
    name[at] = 0;
    __atomic_store_n(&names, names + 1, __ATOMIC_RELEASE);
}

void gxb_shaders_writer(void (*f)(void)) { wake = f; }

void gxb_shaders_picture() {
    uint32_t bytes;
    if (__atomic_load_n(&job, __ATOMIC_ACQUIRE) != kNone || !gx::gx_list(&bytes)) return;
    if (!loaded) {
        loaded = true;
        if (wake) return give(kLoad);
    }
    const unsigned now = __atomic_load_n(&names, __ATOMIC_ACQUIRE);
    if (now != seen) {
        seen = now, pictures = 0;
        unsaved |= gx::gx_list_stage(hash(name));
    } else if (++pictures == kPictures) {
        pictures = 0;
        unsaved |= gx::gx_list_note();
    }
    if (unsaved && pictures >= kLater && wake && !failed && !gxb_save_busy()) {
        unsaved = false;
        gx::gx_list_seal();
        return give(kSave);
    }
    gx::gx_list_make(kEach);
}

void gxb_shaders_work() {
    const int what = __atomic_load_n(&job, __ATOMIC_ACQUIRE);
    if (what == kNone) return;
    uint32_t size;
    void* const list = gx::gx_list(&size);
    if (what == kLoad) {
        settings_io::folder(FOLDER);  // the ones above it are there since the settings were loaded
        const uint32_t first = load(0, list, size), second = load(1, list, size);
        // The later one, also after the numbers have gone round
        newest = first && (!second || static_cast<int32_t>(first - second) > 0) ? 0 : second ? 1 : -1;
        if (newest == 0 && !load(0, list, size)) newest = -1;
        gxb_log("[shaders] list %u", static_cast<unsigned>(newest < 0 ? 0 : newest ? second : first));
    } else {
        const int file = newest == 0;
        failed = settings_io::write(kFiles[file], list, size) != Io::kOk;
        if (failed) gxb_log("[shaders] the list can't be saved. No more tries until the next start");
        else newest = file;
    }
    __atomic_store_n(&job, kNone, __ATOMIC_RELEASE);
}

#ifdef GXB_SETTINGS_TEST
void restart_shaders() {
    job = kNone, wake = nullptr, loaded = unsaved = failed = false, newest = 0, pictures = names = seen = 0;
}
#endif
