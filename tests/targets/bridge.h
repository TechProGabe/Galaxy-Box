/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Between the two halves of this test, as in tests/layout2d: game_side.cpp is compiled like the game, the others are ordinary
 * C++ with the chip model. Only plain types cross. */
#ifndef GXB_TESTS_TARGETS_BRIDGE_H
#define GXB_TESTS_TARGETS_BRIDGE_H
#ifdef __cplusplus
extern "C" {
#endif

/* Makes the game's objects for everything below, as a scene does. Returns the bytes it asked its heaps for. */
unsigned g_scene(void);

void g_capture(const char* timing);       /* CaptureScreenDirector::captureIfAllow */
void g_pause(int on);                     /* ScreenPreserver::activate, deactivate */
void g_pause_capture(void);               /* GameSystem calls it after each picture */
void g_pause_draw(void);
void g_blur(float a, float b, unsigned char alpha, unsigned char old_alpha);      /* MR::drawFullScreenBlur */
void g_bloom(float intensity);            /* BloomEffectSimple */
void g_big_bloom_before(void);            /* BloomEffect */
void g_big_bloom_after(void);
void g_screen_blur(void);                 /* ScreenBlurEffect */
void g_silhouette(void);                  /* MR::fillSilhouetteColor */
void g_water(void);                       /* the copy WaterCameraFilter makes, and that it is done with it */

const void* g_image(const char* name);    /* the names of copies: "screen", "blur", "alpha" */

#ifdef __cplusplus
}
#endif
#endif
