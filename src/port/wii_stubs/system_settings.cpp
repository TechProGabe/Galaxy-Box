// The Wii's system settings, answered with the Xbox dashboard's. The game reads each of them once, at start.
//
// The values are those of Petari's revolution/sc.h, which can't be included here: this side has RXDK's headers.
#ifndef GXB_HOST
#include <xtl.h>
#endif

namespace {

#ifdef GXB_HOST  // fixed, so that every run is the same
const bool kProgressive = false, kWide = false;
unsigned char language() { return 1; }
unsigned char sound() { return 1; }
bool video_flag(bool value) { return value; }
#else
const DWORD kProgressive = XC_VIDEO_FLAGS_HDTV_480p, kWide = XC_VIDEO_FLAGS_WIDESCREEN;

bool video_flag(DWORD flag) { return (XGetVideoFlags() & flag) != 0; }

// The USA disc has three languages. Any other would send the game to files that don't exist.
unsigned char language() {
    switch (XGetLanguage()) {
        case XC_LANGUAGE_FRENCH: return 3;
        case XC_LANGUAGE_SPANISH: return 4;
        default: return 1;  // English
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

unsigned char SCGetLanguage() { return language(); }
unsigned char SCGetSoundMode() { return sound(); }
unsigned char SCGetAspectRatio() { return video_flag(kWide); }             // 1 is 16:9
unsigned char SCGetProgressiveMode() { return video_flag(kProgressive); }  // the game also asks VIGetDTVStatus
unsigned char SCGetEuRgb60Mode() { return 1; }                             // a PAL console runs at 60 Hz too

// A library telling the Wii's system which version it is.
void OSRegisterVersion(const char*) {}

}  // extern "C"
