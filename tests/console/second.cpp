// SPDX-License-Identifier: GPL-3.0-or-later
#include "second.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../nv2a/picture.h"

namespace {
constexpr uint32_t kMemory = 64u << 20;
}

struct Second::Model {
    const uint8_t* theirs;
    std::vector<uint8_t> memory = std::vector<uint8_t>(kMemory);
    chip::Chip chip{1024, 4096};
    picture::Screen screen;
    bool on = false;
    uint32_t counts = 0, wrong = 0;
};

Second::Second(const uint8_t* memory) : model_(new Model) {
    Model* const m = model_.get();
    m->theirs = memory;
    m->chip.check_twice = false;
    m->screen.sixteenths = true;
    m->chip.m.regions = {{0, m->memory.data(), kMemory}};
    m->chip.m.on_draw = [m](const rec::Nv& nv, const rec::DrawCall& d) { if (m->on) m->screen.draw(m->chip, nv, d); };
    m->chip.on_immediate = [m](chip::Chip& c) { if (m->on) m->screen.quad(c); };
    m->chip.m.on_clear = [m](const rec::Nv& nv) { if (m->on) m->screen.clear(m->chip, nv); };
}
Second::~Second() = default;

void Second::begin() {
    memcpy(model_->memory.data(), model_->theirs, kMemory);
    model_->on = true;
    model_->counts = model_->wrong = 0;
}
void Second::counted(uint32_t pixels) { model_->counts++, model_->wrong += pixels != model_->chip.counted; }
bool Second::is_on() const { return model_->on; }

void Second::method(uint32_t at, uint32_t v, bool library) {
    chip::Chip& c = model_->chip;
    if (!library || (at >= 0x0B00 && at < 0x0C00) || at == 0x1E9C || at == 0x1EA4 || at == 0x1EA0) return c.method(at, v);
    c.own[at / 4] = c.m.nv.reg[at / 4] = v;
    c.m.nv.set[at / 4] = true;
}

std::string Second::end(uint32_t surface) {
    model_->on = false;
    uint32_t differ = 0, most = 0;
    for (uint32_t i = 0; i < 640 * 480 * 4; ++i) {
        if (i % 4 == 3) continue;  // nobody sees the alpha
        const uint32_t a = model_->memory[surface + i], b = model_->theirs[surface + i], d = a > b ? a - b : b - a;
        differ += d > 2, most = std::max(most, d);
    }
    char words[140];
    snprintf(words, sizeof words, "%u of 921600 bytes differ by more than 2, the most by %u; %u of %u pixel counts differ", differ, most, model_->wrong, model_->counts);
    return words;
}
