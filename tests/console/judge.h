// SPDX-License-Identifier: GPL-3.0-or-later
//
// What GX would have made of the pixels that a game really draws (card G03): for each pixel, with its own texels, vertex colors and registers,
// GX's integers (tests/tev/gx_model.h) beside the register combiners. Counts for each material how far the two are apart on the screen.
//
// Only the TEV and what comes after it. Textures, lights and coordinates are taken as this program has them, in whole steps of 255.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "gx/tev/tev.h"
#include "painter.h"
#include "sdk/gx/told.h"

namespace painter {

class GxJudge final : public Judge {
  public:
    // The program is about to push this draw's words
    void told(const GxbGxTold& draw) { waiting_[draw.number] = draw; }
    void reached(u32 number) override;

    bool begin(const u32* registers) override;
    Pixel pixel(const f4 texels[4], const f4 colors[2]) const override;
    void count(Count& to, const u8 ours[4], const u8 theirs[4], const Pixel& p, bool other_test) const override;
    void end(const std::vector<Count>& counts, u64 pixels) override;

    void print() const;  // for tools/owner/colors.py

  private:
    struct Material {
        GxbGxTold first;  // as it was drawn at the pixel furthest off
        Count count;
        u32 draws = 0;
        bool gray = false;
    };
    std::map<u32, GxbGxTold> waiting_;
    GxbGxTold now_{};
    bool known_ = false;
    enum { kGray = 4 };                          // in place of a texture without a unit
    bool gray_ = false;                          // now_ reads that
    gxb::tev::State state_{};                    // of now_, its textures by the units that read them
    std::map<std::string, Material> materials_;  // by state and name
    std::map<std::string, Material> left_;       // more than one pass: only their first one's pixels are counted
    bool leave_ = false;                         // now_ is one
    u32 judged_ = 0, passes_ = 0, foreign_ = 0;
};

}  // namespace painter
