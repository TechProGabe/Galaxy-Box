// SPDX-License-Identifier: GPL-3.0-only
//
// Back + White in a developer build writes the picture on the screen to E:\UDATA\<title id>\shot_N.bmp, N from 1 to 8, the oldest one
// replaced, and a line to the log: where the game is, and the settings that aren't as delivered. docs/testing.md, "A picture of what the
// console drew". The file has the color buffer as the GPU left it: what makes a picture brighter or darker behind that, the video chip's
// table of colors, the TV's signal, the TV, isn't in it. The table is in the line.
//
// On the game's main thread, between two pictures. It waits for the GPU and the drive, about a tenth of a second.
// Memory: none but the stack.
#if GXB_DEVELOPER
#include <stdio.h>
#include <string.h>
#include <xtl.h>

#include "gxb/autopad.h"
#include "gxb/log.h"
#include "gxb/pad.h"
#include "gxb/report.h"
#include "gxb/settings.h"
#include "gxb/shot.h"
#include "hw/video.h"

extern "C" void GXDrawDone(void);

namespace {

constexpr int kShots = 8, kWidth = 640, kHeight = 480;

#pragma pack(push, 1)
struct Head {                    // a .bmp of 32 bits, from the top row down
    char type[2];
    uint32_t file_bytes, number;  // number: which shot of all it is. The format calls these four bytes reserved
    uint32_t pixels_at, info_bytes;
    int32_t width, height;
    uint16_t planes, bits;
    uint32_t compression, pixel_bytes, zero[4];
};
#pragma pack(pop)
static_assert(sizeof(Head) == 54, "as the format has it");

uint32_t number;                 // of the last one
bool looked, down;

void name_of(char (&to)[64], uint32_t n) { snprintf(to, sizeof to, GXB_DATA_DIR "\\shot_%u.bmp", static_cast<unsigned>((n - 1) % kShots + 1)); }

// The console's clock may be anything, so the files themselves say which is the newest.
void look_for_last() {
    looked = true;
    for (uint32_t i = 1; i <= kShots; ++i) {
        char name[64];
        name_of(name, i);
        const HANDLE file = CreateFileA(name, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) continue;
        Head head;
        DWORD got = 0;
        if (ReadFile(file, &head, sizeof head, &got, nullptr) && got == sizeof head && head.type[0] == 'B' && (head.number - 1) % kShots + 1 == i &&
            head.number > number)
            number = head.number;
        CloseHandle(file);
    }
}

bool write(const char* name, const gxb::video::Picture& picture) {
    const HANDLE file = CreateFileA(name, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    constexpr DWORD kRow = kWidth * 4;
    const Head head = {{'B', 'M'}, sizeof(Head) + kRow * kHeight, number, sizeof(Head), 40, kWidth, -kHeight, 1, 32, 0, kRow * kHeight, {}};
    DWORD done = 0;
    bool good = WriteFile(file, &head, sizeof head, &done, nullptr) && done == sizeof head;
    if (picture.pitch == kRow) {
        good = good && WriteFile(file, picture.pixels, kRow * kHeight, &done, nullptr) && done == kRow * kHeight;
    } else {
        for (int y = 0; good && y < kHeight; ++y)
            good = WriteFile(file, reinterpret_cast<const uint8_t*>(picture.pixels) + static_cast<uint32_t>(y) * picture.pitch, kRow, &done, nullptr) && done == kRow;
    }
    return CloseHandle(file) && good;
}

void shoot() {
    if (!looked) look_for_last();
    ++number;
    char name[64], where[128], table[80], changed[150] = "";
    name_of(name, number);
    GXDrawDone();  // the last picture is whole then
    const gxb::video::Picture picture = gxb::video::on_screen();
    const bool good = picture.pixels && write(name, picture);
    gxb_autopad_where(where, sizeof where);
    gxb::video::describe_table(table);
    unsigned used = 0;
    for (int i = 0; i < GXB_SETTINGS; ++i) {
        const gxb::SettingInfo& info = gxb::setting_info(i);
        const int value = gxb_setting(i);
        if (value == info.preset) continue;
        const int n = info.kind == gxb::SettingKind::kChoice && info.choices[value] ? snprintf(changed + used, sizeof changed - used, " %s=%s", info.name, info.choices[value])
                                                                                   : snprintf(changed + used, sizeof changed - used, " %s=%d", info.name, value);
        if (n < 0 || used + static_cast<unsigned>(n) >= sizeof changed) break;
        used += static_cast<unsigned>(n);
    }
    gxb_log("[shot] %s%s, number %u: %s", name, good ? "" : " could NOT be written", static_cast<unsigned>(number), where);
    gxb_log("[shot] color table %s; settings changed:%s", table, used ? changed : " none");
}

}  // namespace

void gxb_shot_between() {
    bool held = false;
    for (int i = 0; i < GXB_PADS; ++i) held = held || (gxb_pad_get(i)->held & (GXB_PAD_BACK | GXB_PAD_WHITE)) == (GXB_PAD_BACK | GXB_PAD_WHITE);
    if (held && !down) shoot();
    down = held;
}
#endif
