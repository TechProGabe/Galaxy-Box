// SPDX-License-Identifier: GPL-3.0-only
//
// Which language is spoken. The interface is gxb/language.h.
#include "gxb/language.h"

#include "gxb/log.h"
#include "gxb/settings.h"

extern "C" {

int gxb_language(void) {
    const int chosen = gxb_setting(GXB_SET_LANGUAGE);
    return chosen ? chosen - 1 : gxb_language_of_dashboard();
}

int gxb_language_of_game(void) {
    static int decided = -1;  // the game reads its files in it, so it can't follow the options screen
    if (decided < 0) {
        static const char* const kNames[GXB_LANGUAGES] = {"English", "French", "Spanish"};
        decided = gxb_language();
        gxb_log("[language] %s, %s", kNames[decided], gxb_setting(GXB_SET_LANGUAGE) ? "from the options" : "as the dashboard");
    }
    return decided;
}

}  // extern "C"
