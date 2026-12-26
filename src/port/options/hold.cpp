// SPDX-License-Identifier: GPL-3.0-only
//
// The loop that holds the program while the options screen is open (gxb/options.h).
#include "gxb/log.h"
#include "gxb/options.h"

namespace {

bool back_down, spoiled, wanted;
gxb::Options options;

// Buttons that would still be down for whoever reads the pads next.
constexpr unsigned kButtons = GXB_PAD_A | GXB_PAD_B | GXB_PAD_X | GXB_PAD_Y | GXB_PAD_BACK | GXB_PAD_START | GXB_PAD_UP |
                              GXB_PAD_DOWN | GXB_PAD_LEFT | GXB_PAD_RIGHT;

}  // namespace

void gxb_options_watch(unsigned held) {
    if (held & GXB_PAD_BACK) {
        back_down = true;
        if (held & (GXB_PAD_L | GXB_PAD_R | GXB_PAD_BLACK | GXB_PAD_WHITE)) spoiled = true;
        return;
    }
    if (back_down && !spoiled) wanted = true;
    back_down = spoiled = false;
}

void gxb_options_ask(void) { wanted = true; }

int gxb_options_wanted(void) {
    const bool was = wanted;
    wanted = false;
    return was;
}

void gxb_options_read_pads(gxb::OptionsInput* input) {
    input->held = 0;
    input->x = input->y = 0.0f;
    for (int i = 0; i < GXB_PADS; ++i) {
        const GxbPad* pad = gxb_pad_get(i);
        input->held |= pad->held;
        if (pad->lx * pad->lx + pad->ly * pad->ly > input->x * input->x + input->y * input->y) input->x = pad->lx, input->y = pad->ly;
    }
}

void gxb_options_hold(const GxbOptionsHost* host) {
    gxb_log("[options] open");
    host->stop_rumble();
    gxb::OptionsInput input = {};
    host->poll(&input);
    options.open(host->check_files != nullptr, input.held);
    for (;;) {
        const gxb::OptionsEvent event = options.update(input, host->time_ms());
        if (event == gxb::OptionsEvent::kChanged) gxb_settings_apply();
        if (event == gxb::OptionsEvent::kCheckFiles) host->check_files();
        if (event == gxb::OptionsEvent::kClose || event == gxb::OptionsEvent::kQuit) {
            if (gxb_settings_dirty()) {
                options.saving();
                host->draw(&options);
                host->save();
            }
            if (event == gxb::OptionsEvent::kQuit) host->quit();
            break;
        }
        if (options.changed()) host->draw(&options);
        host->wait();
        host->poll(&input);
    }
    while (input.held & kButtons) {
        host->wait();
        host->poll(&input);
    }
    // The press that closed the screen opens nothing.
    back_down = spoiled = wanted = false;
    gxb_log("[options] closed");
}
