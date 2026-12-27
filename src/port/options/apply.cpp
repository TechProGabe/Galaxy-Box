// SPDX-License-Identifier: GPL-3.0-only
//
// The settings that have a feature, handed to it. A card that adds a feature adds its line here, or reads gxb_setting()
// itself, and sets `ready` in the table in settings.cpp.
#include "gxb/camera_mode.h"
#include "gxb/game_audio.h"
#include "gxb/pad.h"
#include "gxb/post.h"
#include "gxb/settings.h"
#include "gxb/video.h"
#include "sdk/wpad/remote.h"

namespace {
int percent(int id) {  // 0: auto
    const int value = gxb_setting(id);
    return value == gxb::setting_info(id).max ? 0 : value;
}
}  // namespace

void gxb_settings_apply(void) {
    gxb_video_adjust(percent(GXB_SET_PICTURE_WIDTH), percent(GXB_SET_PICTURE_HEIGHT), gxb_setting(GXB_SET_PICTURE_ACROSS), gxb_setting(GXB_SET_PICTURE_DOWN));
#ifndef GXB_HOST  // the host build has no pads and no sound
    gxb_pad_set_rumble_strength(gxb_setting(GXB_SET_RUMBLE));
    gxb_pad_set_dead_zone(gxb_setting(GXB_SET_DEAD_ZONE));
    gxb_volume_set(gxb_setting(GXB_SET_MUSIC), gxb_setting(GXB_SET_EFFECTS), gxb_setting(GXB_SET_REMOTE_SOUNDS));
#endif
    gxb_bloom = gxb_setting(GXB_SET_BLOOM);  // the choices are in the same order
    // From the pointer's own default, so that this gives the same answer however often it is called.
    gxb::pointer_feel.cross_seconds = gxb::PointerFeel().cross_seconds * 100.0f / static_cast<float>(gxb_setting(GXB_SET_POINTER_SPEED));
    gxb::pointer_feel.magnet = gxb_setting(GXB_SET_POINTER_MAGNET);
    gxb::camera_feel.grab_bits = gxb_setting(GXB_SET_AUTO_STAR_BITS);
    gxb::camera_feel.on = gxb_setting(GXB_SET_RIGHT_STICK);
    gxb::camera_feel.invert_x = gxb_setting(GXB_SET_INVERT_X);
    gxb::camera_feel.invert_y = gxb_setting(GXB_SET_INVERT_Y);
}
