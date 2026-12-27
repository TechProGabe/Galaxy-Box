// The Wii's system settings, answered with the Xbox dashboard's, and the port's own where it has one. The game reads each of them once, at start.
//
// The values are those of Petari's revolution/sc.h, which can't be included here: this side has RXDK's headers.
#ifndef GXB_HOST
#include <xtl.h>

#include "gxb/video.h"
#endif
#include "gxb/language.h"

namespace {

#ifdef GXB_HOST  // fixed, so that every run is the same
bool progressive() { return false; }
bool wide() { return false; }
int dashboard() { return GXB_ENGLISH; }
unsigned char sound() { return 1; }
#else
// What the screen was opened with: the port's settings, the cable and the dashboard have had their say there.
bool progressive() { return gxb_video()->progressive != 0; }
bool wide() { return gxb_video()->wide != 0; }

// The USA disc has three languages. Any other would send the game to files that don't exist.
int dashboard() {
    switch (XGetLanguage()) {
        case XC_LANGUAGE_FRENCH: return GXB_FRENCH;
        case XC_LANGUAGE_SPANISH: return GXB_SPANISH;
        default: return GXB_ENGLISH;
    }
}

unsigned char sound() {
    switch (XC_AUDIO_FLAGS_BASIC(XGetAudioFlags())) {
        case XC_AUDIO_FLAGS_MONO: return 0;
        case XC_AUDIO_FLAGS_SURROUND: return 2;
        default: return 1;  // stereo
    }
}
#endif

}  // namespace

extern "C" {

int gxb_language_of_dashboard() { return dashboard(); }

unsigned char SCGetLanguage() {
    static const unsigned char kOfWii[GXB_LANGUAGES] = {1, 3, 4};
    return kOfWii[gxb_language_of_game()];
}
unsigned char SCGetSoundMode() { return sound(); }
unsigned char SCGetAspectRatio() { return wide(); }               // 1 is 16:9
unsigned char SCGetProgressiveMode() { return progressive(); }  // the game also asks VIGetDTVStatus
unsigned char SCGetEuRgb60Mode() { return 1; }                             // a PAL console runs at 60 Hz too

// A library telling the Wii's system which version it is.
void OSRegisterVersion(const char*) {}

}  // extern "C"
