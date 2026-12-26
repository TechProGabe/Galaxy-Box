// SPDX-License-Identifier: GPL-3.0-or-later
//
// The owner's sound test (GXB_SOUND_TEST=1): docs/audio.md, "The sound test". Only on the console.
#pragma once

namespace gxb::audio {

struct TestScreen {
    void (*show)(const char* text, int progress);  // one picture. progress: 0 to 1000
    int (*next)();                                 // once a picture: 0, or the pages to move by
};
// Returns only if there is no memory for it. Everything it measures is also a "[sound]" line in boot.log.
void test_run(const TestScreen& screen);

}  // namespace gxb::audio
