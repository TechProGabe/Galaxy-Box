// test_tev.cpp - checks src/gx/tev against two software models. Built and run by run.py.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Every state is compiled, then many pixels are drawn twice: once through the GX model, once through the NV2A
// model running the compiled words, with alpha test, depth and blending between passes. A state that the
// compiler calls exact and that is off by more than 2/255 anywhere fails the run. So does a stated worst case
// that is too small.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "gx_model.h"
#include "nv2a_model.h"
#include "tev.h"

using namespace gxb::tev;

struct Rng {
    uint64_t s;
    uint32_t next() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (uint32_t)(s >> 16); }
    int below(int n) { return (int)(next() % (uint32_t)n); }
    bool chance(int percent) { return below(100) < percent; }
};

static NvRounding g_rounding = NvRounding::kNearest;

// ---- drawing ----
struct Pixel { GxInputs in; double dst[4]; double fog; double fogc[3]; };

static int g_few[3];   // a pixel may draw all its values from these, so that wide compares meet equal ones
static bool g_use_few;
static int channel_value(Rng& r) {
    if (g_use_few) return g_few[r.below(3)];
    static const int edge[] = {0, 1, 127, 128, 129, 254, 255};
    return r.chance(30) ? edge[r.below(7)] : r.below(256);
}
// raw: with the registers' classes as they are. s: canonical, where one has none that is only read as a, b or c. Then every value has to do.
static void random_pixel(Rng& r, const State& raw, const State& s, Pixel* p) {
    memset(p, 0, sizeof *p);
    g_use_few = false;
    for (int& v : g_few) v = channel_value(r);
    g_use_few = r.chance(20);
    for (auto& t : p->in.tex) for (auto& c : t) c = (uint8_t)channel_value(r);
    for (auto& t : p->in.ras) for (auto& c : t) c = (uint8_t)channel_value(r);
    for (auto& t : p->in.konst) for (auto& c : t) c = (uint8_t)channel_value(r);
    for (int i = 0; i < 4; i++) for (int k = 0; k < 4; k++) {
        const int shift = k == 3 ? 2 : 0, cls = raw.reg[i] >> shift & 3, v = channel_value(r);
        if (cls != kRegUnsigned && (s.reg[i] >> shift & 3) == kRegUnsigned) p->in.reg[i][k] = (int16_t)(v + 256 * (r.below(8) - 4));
        else p->in.reg[i][k] = (int16_t)(cls == kRegUnsigned ? v : cls == kRegNegative ? -v : r.chance(50) ? v : -v);
    }
    g_use_few = false;
    for (double& d : p->dst) d = r.below(256);
    p->fog = r.chance(20) ? r.below(2) : r.below(256) / 255.0;
    for (double& d : p->fogc) d = r.below(256) / 255.0;
}
static double factor(int f, bool is_src, int k, const double* src, const double* dst) {
    switch (f) {
        case 0: return 0;
        case 1: return 1;
        case 2: return is_src ? dst[k] : src[k];
        case 3: return 1 - (is_src ? dst[k] : src[k]);
        case 4: return src[3];
        case 5: return 1 - src[3];
        case 6: return dst[3];
        default: return 1 - dst[3];
    }
}
static void blend(int type, int fac, int flags, const double* src255, double* dst255) {
    double s[4], d[4];
    for (int k = 0; k < 4; k++) { s[k] = src255[k] / 255; d[k] = dst255[k] / 255; }
    for (int k = 0; k < 4; k++) {
        if (!(flags & (k == 3 ? kAlphaWrite : kColorWrite))) continue;
        double v = s[k];
        if (type == kBlendBlend) v = s[k] * factor(fac & 15, true, k, s, d) + d[k] * factor(fac >> 4, false, k, s, d);
        if (type == kBlendSubtract) v = d[k] - s[k];
        dst255[k] = std::floor((v < 0 ? 0 : v > 1 ? 1 : v) * 255 + 0.5);
    }
}
static void to_unit(const uint8_t b[4], double out[4]) { for (int k = 0; k < 4; k++) out[k] = b[k] / 255.0; }

static bool draw_pass(const State& s, const Pass& p, const Pixel& px, Rng& junk, double out[4]) {
    NvWords w;
    w.color_icw = p.color_icw; w.color_ocw = p.color_ocw;
    w.alpha_icw = p.alpha_icw; w.alpha_ocw = p.alpha_ocw;
    w.control = p.control; w.cw0 = p.cw0; w.cw1 = p.cw1;
    if (s.flags & kFog) fog_words(p, &w.cw0, &w.cw1);
    for (int i = 0; i < 9; i++) {
        const uint16_t* ref = i < 8 ? p.cref[i] : p.fref;
        for (int c = 0; c < 2; c++) {
            uint8_t b[4] = {77, 77, 77, 77};   // an unset half must not be read
            if (ref[2 * c]) load_const(ref[2 * c], px.in.reg, px.in.konst, b);
            if (ref[2 * c + 1]) load_const(ref[2 * c + 1], px.in.reg, px.in.konst, b);
            to_unit(b, i < 8 ? w.c[i][c] : w.fc[c]);
        }
    }
    NvCombiners nv;
    nv.rounding = g_rounding;
    for (auto& r : nv.r) for (double& c : r) c = junk.below(511) / 255.0 - 1;
    to_unit(px.in.ras[0], nv.r[4]);
    to_unit(px.in.ras[1], nv.r[5]);
    if (!(p.ras_used & 1)) nv.r[4][0] = nv.r[4][3] = -0.3;
    if (!(p.ras_used & 2)) nv.r[5][0] = nv.r[5][3] = -0.3;
    for (int u = 0; u < 4; u++) if (p.unit[u] != kNoTex) to_unit(px.in.tex[p.unit[u]], nv.r[8 + u]);
    for (int k = 0; k < 3; k++) nv.r[3][k] = px.fogc[k];
    nv.r[3][3] = px.fog;
    nv.run(w, out);
    return gx_model::compare(p.afunc, (int)(out[3] + 0.5), p.aref);
}

struct Result { int diff; bool kill_differs; };

static Result compare_pixel(const State& s, const Program& prog, const Pixel& px, Rng& junk) {
    GxOutput g = gx_model::run(s, px.in);
    double gc[4], fb_gx[4], fb_nv[4], out[4];
    for (int k = 0; k < 4; k++) gc[k] = g.color[k];
    if (s.flags & kFog)
        for (int k = 0; k < 3; k++) gc[k] = std::floor(gc[k] * px.fog + 255 * px.fogc[k] * (1 - px.fog) + 0.5);
    memcpy(fb_gx, px.dst, sizeof fb_gx);
    memcpy(fb_nv, px.dst, sizeof fb_nv);
    Result r = {0, false};
    if (prog.npasses == 1) {   // before blending, which one pass leaves to the hardware as GX does
        const Pass& p = prog.pass[0];
        const bool pass = draw_pass(s, p, px, junk, out);
        // near its threshold the alpha test may go either way; then it must at least agree with the alpha it saw
        // (what doesn't pass may have an alpha that only stands for "no", so there it is GX's that has to be near one)
        if (pass != g.pass) {
            bool near = pass && gx_model::alpha_pass(s, (int)(out[3] + 0.5));
            for (int a = g.color[3] - prog.max_error - 1; !pass && a <= g.color[3] + prog.max_error + 1; a++)
                near |= a >= 0 && a <= 255 && !gx_model::alpha_pass(s, a);
            if (!near) { r.diff = 255; return r; }
        }
        r.kill_differs = pass != g.pass;
        if (!pass) return r;
        const bool alpha = p.afunc != 7 || (s.flags & kAlphaWrite) || (s.blend == kBlendBlend &&
            ((s.blend_fac & 14) == 4 || (s.blend_fac >> 4 & 14) == 4));
        for (int k = 0; k < 4; k++)
            if (k == 3 ? alpha : (s.flags & kColorWrite) != 0)
                r.diff = std::max(r.diff, (int)std::fabs(out[k] - gc[k]));
        return r;
    }
    if (g.pass) blend(s.blend, s.blend_fac, s.flags, gc, fb_gx);
    bool z_ours = false, any = false, first_pass = false;
    for (int i = 0; i < prog.npasses; i++) {
        const Pass& p = prog.pass[i];
        if (i && p.zfunc == 2 && !(p.flags & kZWrite) && (s.flags & kZWrite) && !z_ours) continue;   // depth EQUAL
        const bool pass = draw_pass(s, p, px, junk, out);
        if (!i) first_pass = pass;
        else if (pass != any && prog.pass[0].afunc != 7 && p.afunc != 7 && pass != first_pass) r.kill_differs = true;
        if (!pass) continue;
        any = true;
        if (p.flags & kZWrite) z_ours = true;
        blend(p.blend, p.blend_fac, p.flags, out, fb_nv);
    }
    if (any != g.pass) { r.kill_differs = true; return r; }
    for (int k = 0; k < 4; k++) r.diff = std::max(r.diff, (int)std::fabs(fb_nv[k] - fb_gx[k]));
    return r;
}

// ---- counting ----
struct Tally {
    long states = 0, exact = 0, approx = 0, fallback = 0, bad = 0, pixels = 0, flips = 0;
    long only[8] = {}, why[8] = {}, err[8] = {}, split[8] = {}, passes[5] = {}, overlap = 0;
    long exact_diff[4] = {}, only_ok[8] = {};
    long combiners = 0, rounding_worst[8] = {};
};
static const char* const kWhyName[8] = {"rounding adds up", "leaves -1..1", "8-bit wrap", "compare on computed",
                                        "alpha test pair", "clamp across passes", "fog across passes", "indirect"};
static const char* const kErrName[8] = {"", "stages", "textures", "registers", "too complex", "bad state", "", ""};
static const char* const kSplitName[8] = {"", "blend mode", "not linear", "pass limit", "", "", "", ""};

static void print_state(FILE* f, const State& s) {
    const uint8_t* b = (const uint8_t*)&s;
    for (size_t i = 0; i < state_size(s); i++) fprintf(f, "%02x", b[i]);
}
static bool parse_state(const char* hex, State* s) {
    memset(s, 0, sizeof *s);
    size_t n = 0;
    for (; hex[0] && hex[1] && hex[0] > ' ' && hex[1] > ' '; hex += 2) {
        unsigned v;
        if (n >= sizeof *s || sscanf(hex, "%2x", &v) != 1) return false;
        ((uint8_t*)s)[n++] = (uint8_t)v;
    }
    return n >= 16 && s->nstages && s->nstages <= kMaxStages && n == state_size(*s) && hex[0] <= ' ';
}

static int g_shown = 0;
static void check(const State& raw, long weight, int pixels, Rng& r, Tally* t, bool verbose, const char* name) {
    State s = raw;
    canonicalize(&s);
    State again = s;
    canonicalize(&again);
    Program p;
    compile(s, &p);
    bool bad = !equal(s, again);
    int worst = 0;
    // Compares and wraps depend on a few exact values; ordinary pixels rarely hit them, edge values do.
    for (int i = 0; i < pixels && p.status != kFallback; i++) {
        Pixel px;
        random_pixel(r, raw, s, &px);
        const Result d = compare_pixel(raw, p, px, r);
        worst = std::max(worst, d.diff);
        t->flips += d.kill_differs;
        t->pixels++;
    }
    if (p.status == kExact && worst > 2) bad = true;
    // the stated bound must hold whenever nothing but rounding is wrong
    if (!(p.why & ~kWhyPrecision) && p.status != kFallback && worst > p.max_error) bad = true;
    t->states += weight;
    t->bad += bad;
    if (p.status == kExact) { t->exact += weight; t->exact_diff[std::min(worst, 3)] += weight; }
    if (p.status == kApprox) {
        t->approx += weight;
        for (int i = 0; i < 8; i++) {
            if (p.why >> i & 1) t->why[i] += weight;
            if (p.why == 1 && !i) t->rounding_worst[std::min(worst, 7)] += weight;
            if (p.why == 1 << i) { t->only[i] += weight; if (worst <= 2) t->only_ok[i] += weight; }
        }
    }
    if (p.status == kFallback) { t->fallback += weight; t->err[p.error & 7] += weight; t->split[p.split_error & 7] += weight; }
    else { t->passes[p.npasses] += weight; t->overlap += p.overlap ? weight : 0; }
    for (int i = 0; i < p.npasses; i++) t->combiners += p.pass[i].ncombiners * weight;
    if (verbose || (bad && g_shown++ < 5)) {
        printf("  %s%-28s passes %d, combiner stages", bad ? "BAD " : "", name, p.npasses);
        for (int i = 0; i < p.npasses; i++) printf(" %d", p.pass[i].ncombiners);
        printf(", %s, off by %d (bound %d)", p.status == kExact ? "exact" : p.status == kApprox ? "approximate" : "FALLBACK",
               worst, p.max_error);
        for (int i = 0; i < 8; i++) if (p.why >> i & 1) printf(", %s", kWhyName[i]);
        if (p.status == kFallback) printf(", over: %s, split: %s", kErrName[p.error & 7], kSplitName[p.split_error & 7]);
        printf("\n");
        if (bad) { printf("    "); print_state(stdout, s); printf("\n"); }
    }
}

static State past_255(bool always);
// An alpha that isn't clamped passes 255, GX takes the low 8 bits, and the alpha test asks for 128 or more (eyelids).
static bool check_past_255(Rng& r, bool always) {
    State s = past_255(always);
    canonicalize(&s);
    Program p;
    compile(s, &p);
    const int count = 50000;
    int wrong = 0, past = 0;
    for (int i = 0; i < count; i++) {
        Pixel px;
        random_pixel(r, s, s, &px);
        const Result d = compare_pixel(s, p, px, r);
        wrong += d.diff > 3 || d.kill_differs;
        past += always || px.in.tex[0][3] / 4 + px.in.ras[0][3] + 128 > 255;
    }
    printf("\nan alpha past 255 (in %d of %d pixels): %d wrong, combiner stages %d\n", past, count, wrong, p.pass[0].ncombiners);
    if (p.npasses == 1 && wrong * 100 < count * 2 && past * 4 > count) return true;
    printf("  FAILED: 2%% at most, near 128 and 255\n");
    return false;
}

static double pct(long a, long b) { return b ? 100.0 * a / b : 0; }
static void report(const char* name, const Tally& t) {
    printf("\n%s: %ld states, %ld pixels\n", name, t.states, t.pixels);
    printf("  exact        %8ld  %5.1f%%   (off by 0: %ld, 1: %ld, 2: %ld)\n", t.exact, pct(t.exact, t.states),
           t.exact_diff[0], t.exact_diff[1], t.exact_diff[2]);
    printf("  approximate  %8ld  %5.1f%%\n", t.approx, pct(t.approx, t.states));
    for (int i = 0; i < 8; i++)
        if (t.why[i]) printf("    %-20s %8ld   alone %8ld, of those measured within 2/255 %8ld\n", kWhyName[i], t.why[i],
                             t.only[i], t.only_ok[i]);
    if (t.only[0]) {
        printf("    rounding alone, states by worst pixel: ");
        for (int i = 0; i < 8; i++) if (t.rounding_worst[i]) printf(" %d%s: %ld", i, i == 7 ? "+" : "", t.rounding_worst[i]);
        printf("\n");
    }
    printf("  fallback     %8ld  %5.1f%%\n", t.fallback, pct(t.fallback, t.states));
    for (int i = 1; i < 6; i++) if (t.err[i]) printf("    over: %-15s %8ld\n", kErrName[i], t.err[i]);
    for (int i = 1; i < 4; i++) if (t.split[i]) printf("    not split: %-10s %8ld\n", kSplitName[i], t.split[i]);
    printf("  passes       1: %ld, 2: %ld, 3: %ld, 4: %ld; of the split ones %ld go wrong where a draw overlaps itself\n",
           t.passes[1], t.passes[2], t.passes[3], t.passes[4], t.overlap);
    printf("  combiner stages per state %.2f; alpha test decided differently on %.4f%% of pixels\n",
           (double)t.combiners / (t.states ? t.states : 1), pct(t.flips, t.pixels));
    if (t.bad) printf("  FAILED: %ld states\n", t.bad);
}

// ---- making states ----
enum { CPREV, APREV, C0, A0, C1, A1, C2, A2, TEXC, TEXA, RASC, RASA, ONE, HALF, KONST, ZERO };
enum { aPREV, aA0, aA1, aA2, aTEX, aRAS, aKONST, aZERO };

static Stage stage(int ca, int cb, int cc, int cd, int aa, int ab, int ac, int ad, int tex = kNoTex, int ras = 4) {
    Stage t;
    memset(&t, 0, sizeof t);
    t.c_ab = (uint8_t)(ca | cb << 4); t.c_cd = (uint8_t)(cc | cd << 4);
    t.a_ab = (uint8_t)(aa | ab << 4); t.a_cd = (uint8_t)(ac | ad << 4);
    t.c_out = t.a_out = 1 << 4;
    t.kcsel = 0x0C; t.kasel = 0x1C;
    t.tex = (uint8_t)tex; t.ras = (uint8_t)ras;
    t.tex_swz = t.ras_swz = kSwapId;
    return t;
}
static Stage with_konst(Stage t, int kc, int ka) { t.kcsel = (uint8_t)kc; t.kasel = (uint8_t)ka; return t; }
static Stage with_ops(Stage t, int cop, int cout, int aop, int aout) {
    t.op = (uint8_t)(cop | aop << 4); t.c_out = (uint8_t)cout; t.a_out = (uint8_t)aout; return t;
}
static State opaque(std::vector<Stage> st) {
    State s;
    memset(&s, 0, sizeof s);
    s.nstages = (uint8_t)st.size();
    s.flags = kZTest | kZWrite | kColorWrite;
    s.acomp = 0x77;
    s.zfunc = 3;
    for (size_t i = 0; i < st.size(); i++) s.st[i] = st[i];
    return s;
}
static State cutout(State s) { s.acomp = 6 | 3 << 4; s.aref0 = 128; s.aref1 = 255; return s; }
static State translucent(State s) { s.flags &= (uint8_t)~kZWrite; s.blend = kBlendBlend; s.blend_fac = 4 | 5 << 4; return s; }

static State past_255(bool always) {   // a quarter of the texture's, the vertex's (or 255) and a half
    State s = cutout(opaque({stage(ZERO, ZERO, ZERO, TEXC, aZERO, aTEX, aKONST, aRAS, 0)}));
    s.st[0].kasel = 6;
    s.st[0].a_out = 1;
    if (!always) return s;
    State two = opaque({stage(ZERO, ZERO, ZERO, ZERO, aZERO, aZERO, aZERO, aKONST), s.st[0]});
    two.st[0].kasel = 0, two.st[1].a_cd = aKONST | aPREV << 4;
    return cutout(two);
}

struct Named { const char* name; State s; int max_passes; bool must_be_exact; };

static std::vector<Named> common_materials() {
    const int Z = ZERO, z = aZERO, T0 = 0x00, T1 = 0x11, T2 = 0x22, T3 = 0x33, T4 = 0x44, T5 = 0x55;
    std::vector<Named> v;
    auto add = [&](const char* n, State s, int passes, bool exact) { v.push_back({n, s, passes, exact}); };
    const Stage modulate = stage(Z, TEXC, RASC, Z, z, aTEX, aRAS, z, T0);
    add("vertex color", opaque({stage(Z, Z, Z, RASC, z, z, z, aRAS)}), 1, true);
    add("replace", opaque({stage(Z, Z, Z, TEXC, z, z, z, aTEX, T0)}), 1, true);
    add("modulate", opaque({modulate}), 1, true);
    add("modulate, cutout", cutout(opaque({modulate})), 1, true);
    add("modulate, translucent", translucent(opaque({modulate})), 1, true);
    add("decal", opaque({stage(RASC, TEXC, TEXA, Z, z, z, z, aRAS, T0)}), 1, true);
    add("lerp of two textures", opaque({stage(Z, Z, Z, TEXC, z, z, z, aTEX, T0),
                                        stage(CPREV, TEXC, RASA, Z, z, z, z, aPREV, T1)}), 1, true);
    add("lerp by konst, lit", opaque({stage(Z, Z, Z, TEXC, z, z, z, aTEX, T0),
                                      with_konst(stage(CPREV, TEXC, KONST, Z, z, z, z, aPREV, T1), 0x1D, 0),
                                      stage(Z, CPREV, RASC, Z, z, aPREV, aRAS, z)}), 1, true);
    add("konst tint", opaque({stage(Z, TEXC, KONST, Z, z, aTEX, aKONST, z, T0)}), 1, true);
    add("register to register ramp", opaque({stage(C0, C1, TEXC, Z, aA0, aA1, aTEX, z, T0)}), 1, true);
    add("ramp, lit", opaque({stage(C0, C1, TEXC, Z, aA0, aA1, aTEX, z, T0), stage(Z, CPREV, RASC, Z, z, z, z, aPREV)}), 1, true);
    add("signed bias ramp", [] {
        State s = opaque({stage(ZERO, TEXC, KONST, C0, aZERO, aZERO, aZERO, aTEX, 0)});
        s.reg[1] = kRegNegative;
        return s;
    }(), 1, true);
    add("a register's low 8 bits, and the same one with its sign", [] {
        State s = opaque({stage(ZERO, TEXC, C0, C0, aZERO, aTEX, aA0, aZERO, 0), stage(C2, CPREV, TEXC, ZERO, aZERO, aPREV, aA2, aZERO, 0)});
        s.reg[1] = kRegNegative | kRegMixed << 2;
        s.reg[3] = kRegMixed | kRegNegative << 2;
        return s;
    }(), 1, false);
    add("the same, never with its sign", [] {
        State s = opaque({stage(C1, C0, TEXC, ZERO, aZERO, aTEX, aA0, aZERO, 0)});
        s.reg[1] = s.reg[2] = kRegMixed | kRegNegative << 2;
        return s;
    }(), 1, true);
    for (int in = 0; in < 2; in++) {
        State s = translucent(opaque({modulate, stage(Z, Z, Z, CPREV, z, aPREV, aTEX, z, T1)}));
        s.acomp = (uint8_t)(in ? 6 | 3 << 4 : 3 | 6 << 4);   // 20..160, or all but 21..159
        s.alogic = !in;
        s.aref0 = 20, s.aref1 = 160;
        add(in ? "alpha within" : "alpha without", s, 1, true);
        s.st[1].tex_swz = 0x24;   // its red for alpha
        add(in ? "alpha within, of red" : "alpha without, of red", s, 1, true);
        s.nstages = 1, s.st[0] = s.st[1], s.st[0].a_ab = aZERO | aZERO << 4, s.st[0].a_cd = aZERO | aTEX << 4;
        add(in ? "red within" : "red without", s, 1, true);
    }
    add("specular add", opaque({modulate, stage(Z, TEXC, KONST, CPREV, z, z, z, aPREV, T1)}), 1, true);
    add("specular in color 1", opaque({modulate, stage(Z, Z, Z, RASC, z, z, z, aPREV, kNoTex, 5)}), 1, false);
    v.back().s.st[1] = stage(RASC, Z, Z, CPREV, z, z, z, aPREV, kNoTex, 5);
    add("rim light", opaque({modulate, stage(Z, TEXC, RASA, CPREV, z, z, z, aPREV, T1, 5),
                             with_konst(stage(Z, KONST, APREV, CPREV, z, z, z, aPREV), 0x0D, 0)}), 1, false);
    add("multi-stage lit", opaque({stage(Z, TEXC, RASC, Z, z, aTEX, aRAS, z, T0),
                                   stage(Z, CPREV, TEXC, Z, z, z, z, aPREV, T1),
                                   stage(Z, TEXC, C1, CPREV, z, z, z, aPREV, T2),
                                   stage(CPREV, C2, RASA, Z, z, z, z, aPREV, kNoTex, 5)}), 1, false);
    add("doubled lightmap", opaque({modulate, with_ops(stage(Z, CPREV, TEXC, Z, z, z, z, aPREV, T1), 0, 1 << 2 | 1 << 4, 0, 1 << 4)}), 1, false);
    add("intensity texture swapped in", [&] {
        Stage t = modulate; t.tex_swz = 0; State s = opaque({t}); return s; }(), 1, true);
    add("threshold compare", opaque({with_ops(stage(TEXC, C0, ONE, Z, z, z, z, aRAS, T0), 8, 1 << 4, 0, 1 << 4)}), 1, true);
    add("fog, lit", [&] { State s = opaque({modulate}); s.flags |= kFog; return s; }(), 1, true);
    std::vector<Stage> five = {stage(Z, TEXC, RASC, Z, z, aTEX, aRAS, z, T0), stage(CPREV, TEXC, TEXA, Z, z, z, z, aPREV, T1),
                               stage(CPREV, TEXC, TEXA, Z, z, z, z, aPREV, T2), stage(Z, TEXC, KONST, CPREV, z, z, z, aPREV, T3),
                               stage(Z, CPREV, TEXC, Z, z, z, z, aPREV, T4)};
    add("five textures", opaque(five), 2, false);
    add("five textures, cutout", cutout(opaque(five)), 2, false);
    five.back() = stage(Z, TEXC, C0, CPREV, z, z, z, aPREV, T4);
    add("five textures, translucent", translucent(opaque(five)), 2, false);
    five.push_back(stage(CPREV, TEXC, TEXC, Z, z, z, z, aPREV, T5));
    add("six textures", opaque(five), 4, false);
    { State s = opaque(five); s.flags |= kFog; add("six textures, fog", s, 3, false); }
    return v;
}

// What J3D materials usually look like: a base, then stages that multiply, add or blend something in.
// The proportions are this file's guess; the census will replace them.
static State realistic(Rng& r, int nst) {
    std::vector<Stage> st;
    int ntex = 0;
    auto texture = [&] { if (!ntex || r.chance(70)) { ntex++; return (ntex - 1) % 8 * 0x11; } return r.below(std::min(ntex, 8)) * 0x11; };
    auto scalar = [&] { static const int c[] = {TEXA, RASA, KONST, A0, TEXA, RASA}; return c[r.below(6)]; };
    int saved = 0;
    for (int i = 0; i < nst; i++) {
        const int tex = r.chance(75) ? texture() : kNoTex;
        const bool t = tex != kNoTex;
        const int src = t ? (r.chance(85) ? TEXC : TEXA) : r.chance(50) ? RASC : r.chance(60) ? KONST : r.chance(50) ? C1 : C2;
        const int other = r.chance(45) ? RASC : r.chance(50) ? KONST : r.chance(50) ? C1 : C0;
        int c[4] = {ZERO, ZERO, ZERO, ZERO}, a[4] = {aZERO, aZERO, aZERO, aPREV};
        if (i == 0) {
            const int k = r.below(100);
            if (k < 45) { c[1] = src; c[2] = other == src ? KONST : other; }
            else if (k < 70) c[3] = src;
            else if (k < 85) { c[0] = C0; c[1] = C1; c[2] = src; }
            else { c[1] = src; c[2] = other; c[3] = C0; }
            const int j = r.below(100);
            if (t && j < 45) { a[1] = aTEX; a[2] = aRAS; a[3] = aZERO; }
            else if (t && j < 75) a[3] = aTEX;
            else a[3] = r.chance(70) ? aRAS : aKONST;
        } else {
            const int k = r.below(100);
            if (k < 35) { c[1] = CPREV; c[2] = src; }
            else if (k < 45) { c[0] = src; c[3] = CPREV; }
            else if (k < 70) { c[1] = src; c[2] = r.chance(40) ? scalar() : other; c[3] = CPREV; }
            else if (k < 92) { c[0] = CPREV; c[1] = src; c[2] = scalar(); }
            else if (saved) { c[0] = CPREV; c[1] = C2; c[2] = scalar(); saved = 0; }
            else { c[1] = src; c[2] = other; saved = 1; }
            const int j = r.below(100);
            if (j < 15 && t) { a[1] = aPREV; a[2] = aTEX; a[3] = aZERO; }
            else if (j < 25) { a[1] = aPREV; a[2] = r.chance(50) ? aRAS : aKONST; a[3] = aZERO; }
        }
        Stage s = stage(c[0], c[1], c[2], c[3], a[0], a[1], a[2], a[3], tex, r.chance(80) ? 4 : 5);
        s.kcsel = (uint8_t)(r.chance(80) ? 0x0C + r.below(4) : r.chance(50) ? r.below(8) : 0x1C + r.below(4));
        s.kasel = (uint8_t)(r.chance(80) ? 0x1C + r.below(4) : r.below(8));
        if (r.chance(6)) s.c_out |= 1 << 2;                  // doubled
        if (r.chance(3)) s.op |= 1;
        if (r.chance(3)) s.c_out |= (uint8_t)(1 + r.below(2));
        if (saved == 1 && i && i < nst - 1) { s.c_out |= 3 << 5; saved = 2; }
        if (r.chance(4)) s.tex_swz = r.chance(50) ? 0xFF : 0xC0;
        st.push_back(s);
    }
    State s = opaque(st);
    const int k = r.below(100);
    if (k < 20) s = cutout(s);
    else if (k < 45) s = translucent(s);
    else if (k < 52) { s = translucent(s); s.blend_fac = 4 | 1 << 4; }
    if (r.chance(8)) s.flags |= kAlphaWrite;
    if (r.chance(15)) s.flags |= kFog;
    if (r.chance(10)) s.reg[1 + r.below(3)] = (uint8_t)r.below(3);
    return s;
}

static State nasty(Rng& r) {
    std::vector<Stage> st;
    const int n = r.chance(70) ? 1 + r.below(6) : 1 + r.below(16);
    for (int i = 0; i < n; i++) {
        Stage s = stage(r.below(16), r.below(16), r.below(16), r.below(16), r.below(8), r.below(8), r.below(8), r.below(8),
                        r.chance(20) ? kNoTex : r.below(8) * 0x11, r.chance(10) ? 6 : 4 + r.below(2));
        for (int k = 0; k < 2; k++) {
            const int op = r.chance(75) ? 0 : r.chance(50) ? 1 : 8 + r.below(8);
            const int out = (r.chance(70) ? 0 : r.below(3)) | (r.chance(70) ? 0 : r.below(4)) << 2 | r.chance(80) << 4 |
                            (r.chance(60) ? 0 : r.below(4)) << 5;
            if (k) { s.op |= (uint8_t)(op << 4); s.a_out = (uint8_t)out; } else { s.op = (uint8_t)op; s.c_out = (uint8_t)out; }
        }
        s.kcsel = (uint8_t)(r.chance(30) ? r.below(8) : 0x0C + r.below(20));
        s.kasel = (uint8_t)(r.chance(30) ? r.below(8) : 0x10 + r.below(16));
        if (r.chance(20)) s.tex_swz = (uint8_t)r.next();
        if (r.chance(20)) s.ras_swz = (uint8_t)r.next();
        st.push_back(s);
    }
    State s = opaque(st);
    s.acomp = (uint8_t)(r.chance(50) ? 0x77 : r.below(8) | r.below(8) << 4);
    s.alogic = (uint8_t)r.below(4);
    if (s.acomp == 0x77) s.alogic = 0;
    s.aref0 = (uint8_t)r.next();
    s.aref1 = (uint8_t)r.next();
    s.flags = (uint8_t)(r.below(32) | (r.chance(90) ? kColorWrite : 0));
    if (r.chance(50)) { s.blend = (uint8_t)(r.chance(85) ? kBlendBlend : kBlendSubtract); s.blend_fac = (uint8_t)(r.below(8) | r.below(8) << 4); }
    for (int i = 0; i < 4; i++) s.reg[i] = (uint8_t)(r.chance(80) ? 0 : r.below(3) | r.below(3) << 2);
    return s;
}

static bool check_alpha_tests() {   // every pair of functions and operators
    Rng r = {99};
    long bad = 0, single = 0, total = 0;
    for (int i = 0; i < 8 * 8 * 4 * 24; i++) {
        State s;
        memset(&s, 0, sizeof s);
        s.acomp = (uint8_t)(i % 8 | i / 8 % 8 << 4);
        s.alogic = (uint8_t)(i / 64 % 4);
        s.aref0 = (uint8_t)channel_value(r);
        s.aref1 = (uint8_t)channel_value(r);
        uint8_t f, ref;
        total++;
        if (!alpha_test(s.acomp, s.alogic, s.aref0, s.aref1, &f, &ref)) continue;
        single++;
        for (int a = 0; a < 256; a++) bad += gx_model::compare(f, a, ref) != gx_model::alpha_pass(s, a);
    }
    printf("alpha compares: %ld pairs, %ld are one test, %ld wrong\n", total, single, bad);
    return !bad;
}

// ---- the same answer every time ----
// The compiler compares its nodes byte by byte, so a bit that nothing sets would make the answer depend on what was on
// the stack before. Fills the stack with different values and compiles each state again.
__attribute__((noinline)) static void fill_stack(int value) {
    volatile char area[60000];
    for (size_t i = 0; i < sizeof area; i++) area[i] = (char)value;
}

static bool check_repeats(long count) {
    std::vector<State> states;
    // the state that showed it: found equal nodes only while the stack held small values
    static const uint8_t kFound[32] = {1, 0x0b, 0x77, 0, 0, 0, 1, 0x55, 1, 0, 0, 0, 0, 0, 0, 0,
                                       0xca, 0xf8, 0x47, 0x75, 0, 0x10, 0x10, 0, 0, 3, 5, 0x52, 9, 0, 0, 0};
    State s;
    memset(&s, 0, sizeof s);
    memcpy(&s, kFound, sizeof kFound);
    states.push_back(s);
    Rng r = {0x9E3779B97F4A7C15ull | 1};
    for (long i = 0; i < count; i++) states.push_back(i % 2 ? nasty(r) : realistic(r, 1 + r.below(6)));
    long differ = 0;
    for (const State& state : states) {
        Program p[2];
        static const int kFill[] = {0, 0x20, 0x55, 0xFF};
        for (int i = 0; i < 4; i++) {
            Program& to = p[i > 0];
            memset(&to, 0, sizeof to);
            fill_stack(kFill[i]);
            compile(state, &to);
            if (i && memcmp(&p[0], &p[1], sizeof(Program))) { differ++; break; }
        }
    }
    printf("%zu states compiled four times over different stacks: %ld differ\n%s\n", states.size(), differ,
           differ ? "FAILED" : "PASSED");
    return !differ;
}

int main(int argc, char** argv) {
    if (argc == 2 && !strcmp(argv[1], "--repeat")) return check_repeats(2000) ? 0 : 1;
    long count = 5000;
    int pixels = 200;
    uint64_t seed = 1;
    const char *file = nullptr, *dump = nullptr;
    bool list = false;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : "";
        if (a == "--count") { count = atol(v); i++; }
        else if (a == "--pixels") { pixels = atoi(v); i++; }
        else if (a == "--seed") { seed = strtoull(v, nullptr, 10); i++; }
        else if (a == "--states") { file = v; i++; }
        else if (a == "--dump") { dump = v; i++; }
        else if (a == "--list") list = true;
        else if (a == "--float") g_rounding = NvRounding::kFloat;
        else { printf("unknown option %s\n", a.c_str()); return 2; }
    }
    Rng r = {seed * 0x9E3779B97F4A7C15ull | 1};
    bool ok = true;
    printf("State %zu bytes, %zu for a 3-stage material; Pass %zu, Program %zu\n", sizeof(State),
           offsetof(State, st) + 3 * sizeof(Stage), sizeof(Pass), sizeof(Program));

    if (file) {   // one state per line: hex, then optionally how often it was seen and a name; # starts a comment
        FILE* f = fopen(file, "r");
        if (!f) { printf("cannot open %s\n", file); return 2; }
        Tally t;
        char line[1024];
        for (int no = 1; fgets(line, sizeof line, f); no++) {
            if (line[0] == '#' || line[0] <= ' ') continue;
            State s;
            long weight = 1;
            char name[128] = "";
            if (!parse_state(line, &s)) { printf("line %d is not a state\n", no); ok = false; continue; }
            sscanf(line, "%*s %ld %127[^\r\n]", &weight, name);
            if (!name[0]) snprintf(name, sizeof name, "line %d", no);
            check(s, weight, pixels, r, &t, list, name);
        }
        fclose(f);
        report(file, t);
        return ok && !t.bad ? 0 : 1;
    }

    ok &= check_alpha_tests();
    ok &= check_past_255(r, false);
    ok &= check_past_255(r, true);
    Tally hand;
    const std::vector<Named> mats = common_materials();
    printf("\nhand-written materials\n");
    FILE* d = dump ? fopen(dump, "w") : nullptr;
    if (d) fprintf(d, "# TEV states for run.py --states: hex of gxb::tev::State, times seen, name\n");
    for (const Named& m : mats) {
        check(m.s, 1, 20000, r, &hand, true, m.name);
        Program p;
        compile(m.s, &p);
        if (p.status == kFallback || p.npasses > m.max_passes || (m.must_be_exact && p.status != kExact)) {
            printf("  BAD %s: expected %s in %d\n", m.name, m.must_be_exact ? "exact" : "no fallback", m.max_passes);
            ok = false;
        }
        if (d) { print_state(d, m.s); fprintf(d, " 1 %s\n", m.name); }
    }
    if (d) fclose(d);
    report("hand-written", hand);
    ok &= !hand.bad;

    struct { const char* name; int kind; } groups[] = {{"realistic, 1 to 5 stages", 0}, {"heavy, 6 to 10 stages", 1}, {"nasty", 2}};
    for (auto& g : groups) {
        Tally t;
        for (long i = 0; i < count; i++) {
            const int k = r.below(100);
            const int n = g.kind ? 6 + r.below(5) : k < 25 ? 1 : k < 55 ? 2 : k < 75 ? 3 : k < 90 ? 4 : 5;
            check(g.kind == 2 ? nasty(r) : realistic(r, n), 1, pixels, r, &t, false, "");
        }
        report(g.name, t);
        ok &= !t.bad;
        if (!g.kind && t.fallback * 100 > t.states) {   // giving up is never wrong, so it needs a limit of its own
            printf("  FAILED: over 1%% of realistic states fall back\n");
            ok = false;
        }
    }
    /* states from a damaged or old list (src/sdk/gx/shader_list.h): any bytes, as long as the stages can be there */
    for (long i = 0; i < count * 4; i++) {
        State s = i & 1 ? realistic(r, 1 + r.below(kMaxStages)) : State{};
        for (int n = i & 1 ? 1 + r.below(6) : (int)sizeof s; n; n--) ((uint8_t*)&s)[i & 1 ? r.below(sizeof s) : n - 1] = (uint8_t)r.next();
        s.nstages = (uint8_t)(s.nstages % (kMaxStages + 1));
        canonicalize(&s);
        Program p;
        compile(s, &p);
        if (p.npasses < 1 || p.npasses > 4) printf("  FAILED: %d passes from a damaged state\n", p.npasses), ok = false;
    }
    printf("\n%s\n", ok ? "PASSED" : "FAILED");
    return ok ? 0 : 1;
}
