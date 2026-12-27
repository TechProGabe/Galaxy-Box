// SPDX-License-Identifier: GPL-3.0-or-later
#include "judge.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../tev/gx_model.h"

namespace painter {

using namespace gxb::tev;

// Numbers come in the order of the push buffer. Those before this one were for words that nothing was drawn with.
void GxJudge::reached(u32 number) {
    const auto found = waiting_.find(number);
    known_ = found != waiting_.end();
    if (!known_) return;
    now_ = found->second;
    waiting_.erase(waiting_.begin(), std::next(found));
}

bool GxJudge::begin(const u32* registers) {
    leave_ = false;
    if (!known_) return false;
    // Others draw too, without the GX layer: the filter for the television, the bloom, the options screen
    bool same = (registers[0x1E60 / 4] & 255) == now_.ncombiners;
    for (u32 i = 0; same && i < now_.ncombiners; ++i) same = registers[0x0AC0 / 4 + i] == now_.color_icw[i] && registers[0x0260 / 4 + i] == now_.alpha_icw[i];
    if (!same) return ++foreign_, false;
    memcpy(&state_, now_.state, sizeof state_);
    gray_ = false;
    bool good = now_.passes == 1 && now_.fog == kFogNormal;
    for (int i = 0; i < state_.nstages && good; ++i) {
        Stage& s = state_.st[i];
        if (s.tex == kNoTex) continue;
        int unit = -1;
        for (int u = 0; u < 4 && unit < 0; ++u) {
            const bool bent = now_.mode[u] == kUnitBent || now_.mode[u] == kUnitDotEnd;
            if (now_.unit[u] == s.tex && (s.bend ? bent && now_.bend[u] == s.bend : now_.mode[u] == kUnitPlain)) unit = u;
        }
        // The compiler leaves out a texture that its own result doesn't depend on, but GX's may. Then nobody knows the texels, and gray has to do.
        const auto reads = [&](int c) { return c == 8 || c == 9; };
        const bool read = reads(s.c_ab & 15) || reads(s.c_ab >> 4) || reads(s.c_cd & 15) || reads(s.c_cd >> 4) || (s.a_ab & 7) == 4 || (s.a_ab >> 4) == 4 || (s.a_cd & 7) == 4 || (s.a_cd >> 4) == 4;
        gray_ |= unit < 0 && read;
        s.tex = unit < 0 ? kGray : static_cast<u8>(unit);
    }
    if (!good) return leave_ = !now_.pass, ++passes_, false;
    ++judged_;
    return true;
}

Judge::Pixel GxJudge::pixel(const f4 texels[4], const f4 colors[2]) const {
    GxInputs in = {};
    for (uint8_t& v : in.tex[kGray]) v = 128;
    const auto whole = [](float v) { return static_cast<uint8_t>((v > 0 ? v < 1 ? v : 1 : 0) * 255 + 0.5f); };
    for (int i = 0; i < 4; ++i) {
        for (int u = 0; u < 4; ++u) in.tex[u][i] = whole(texels[u][i]);
        for (int n = 0; n < 2; ++n) in.ras[n][i] = whole(colors[n][i]);
    }
    memcpy(in.reg, now_.reg, sizeof in.reg), memcpy(in.konst, now_.konst, sizeof in.konst);
    Pixel p = {};
    const GxOutput out = gx_model::run(state_, in, &p.why);
    std::copy(out.color, out.color + 4, p.color);
    p.pass = out.pass;
    return p;
}

void GxJudge::count(Count& to, const u8 ours[4], const u8 theirs[4], const Pixel& p, bool other_test) const {
    u32 most = 0;
    for (int i = 0; i < 3; ++i) most = std::max(most, static_cast<u32>(abs(ours[i] - theirs[i]))), to.brighter += ours[i] - theirs[i];
    ++to.pixels, to.sum += most, to.seen += most > 3, to.clear += most > 15, to.other_test += other_test;
    to.most = std::max(to.most, most);
    for (int i = 0; i < 4 && most > 3; ++i) to.why[i] += p.why >> i & 1;
}

void GxJudge::end(const std::vector<Count>& counts, u64 pixels) {
    Count all;
    for (const Count& c : counts) {
        all.pixels += c.pixels, all.sum += c.sum, all.seen += c.seen, all.clear += c.clear, all.brighter += c.brighter, all.other_test += c.other_test;
        all.most = std::max(all.most, c.most);
        for (int i = 0; i < 4; ++i) all.why[i] += c.why[i];
    }
    if (!all.pixels && (!leave_ || !pixels)) return;
    char key[16];
    snprintf(key, sizeof key, "%08x ", now_.hash);
    if (leave_) all.pixels = pixels;
    Material& m = (leave_ ? left_ : materials_)[key + std::string(now_.name)];
    m.gray |= gray_;
    if (!m.draws++ || all.most > m.count.most) m.first = now_;
    m.count.pixels += all.pixels, m.count.sum += all.sum, m.count.seen += all.seen, m.count.clear += all.clear, m.count.brighter += all.brighter;
    m.count.other_test += all.other_test, m.count.most = std::max(m.count.most, all.most);
    for (int i = 0; i < 4; ++i) m.count.why[i] += all.why[i];
}

void GxJudge::print() const {
    printf("judged draws=%u passes=%u foreign=%u materials=%zu\n", judged_, passes_, foreign_, materials_.size());
    const auto line = [](const char* what, const Material& m) {
        const Count& c = m.count;
        const GxbGxTold& t = m.first;
        printf("%s state=%08x draws=%u pixels=%llu sum=%llu most=%u seen=%llu clear=%llu brighter=%lld test=%u register=%u stage=%u result=%u big=%u why=%u error=%u gray=%d", what, t.hash,
               m.draws, static_cast<unsigned long long>(c.pixels), static_cast<unsigned long long>(c.sum), c.most, static_cast<unsigned long long>(c.seen),
               static_cast<unsigned long long>(c.clear), static_cast<long long>(c.brighter), c.other_test, c.why[0], c.why[1], c.why[2], c.why[3], t.why, t.max_error, m.gray);
        printf(" reg=");
        for (int i = 0; i < 16; ++i) printf(i ? ",%d" : "%d", t.reg[i / 4][i % 4]);
        printf(" konst=");
        for (int i = 0; i < 16; ++i) printf(i ? ",%d" : "%d", t.konst[i / 4][i % 4]);
        printf(" channels=");
        for (int i = 0; i < 9; ++i) printf(i ? ",%x" : "%x", t.channels[i]);
        printf(" bytes=");
        State s;
        memcpy(&s, t.state, sizeof s);
        for (size_t i = 0; i < state_size(s); ++i) printf("%02x", t.state[i]);
        printf(" name=%s\n", t.name);
    };
    for (const auto& [key, m] : materials_) line("material", m);
    for (const auto& [key, m] : left_) line("left", m);
}

}  // namespace painter
