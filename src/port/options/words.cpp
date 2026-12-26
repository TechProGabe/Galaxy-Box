// SPDX-License-Identifier: GPL-3.0-only
//
// What the options screen says, in both of its looks (gxb/options.h).
#include <stdio.h>

#include "gxb/options.h"

namespace gxb {

const char* const kOptionsThanks[3] = {"Thanks to Petari, Prime-X, RXDK", "and Nebula Engine by keepvaibin.", "GPL-3.0. Details: NOTICE"};

const char* options_label(int row) {
    static const char* const kActions[] = {"Check game files", "Defaults", "Quit to dashboard"};
    return row < GXB_SETTINGS ? setting_info(row).label : kActions[row - kRowCheckFiles];
}

void options_value(char* out, unsigned size, const Options& options, int row) {
    if (row < GXB_SETTINGS) {
        const SettingInfo& s = setting_info(row);
        const bool range = s.kind == SettingKind::kRange;
        if (range && !(s.choices[0] && gxb_setting(row) == s.max)) snprintf(out, size, "%d%s", gxb_setting(row), s.unit);
        else snprintf(out, size, "%s", s.choices[range ? 0 : gxb_setting(row)]);
        return;
    }
    const bool asked = options.asking() && options.row(options.cursor()) == row;
    snprintf(out, size, "%s", row == kRowCheckFiles && options.check_asked() ? "next start" : asked ? "A again?" : "");
}

const char* options_help(int row, const char*& when) {
    if (row < GXB_SETTINGS) {
        when = setting_info(row).restart ? "Takes effect after a restart." : "Takes effect at once.";
        return setting_info(row).help;
    }
    when = row == kRowCheckFiles ? "Takes effect after a restart." : "A asks again first.";
    return row == kRowCheckFiles ? "Reads every byte of the game files." : row == kRowDefaults ? "All settings as at first." : "Leaves Galaxy-Box.";
}

}  // namespace gxb
