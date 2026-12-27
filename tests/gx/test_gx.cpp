/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The GX layer against the reference. run.py builds and runs this; each test can be named on the command line. */
#include "gxb/gpu.h"
#include "generate.h"
#include "sdk/gx/cache.h"
#include "sdk/gx/shader_list.h"

#include <algorithm>
#include <array>
#include <set>

/* what the layer logs while no driver is set */
static std::vector<std::string> logged;
extern "C" void gxb_log_stub(const char* text) { logged.push_back(text); }

using namespace gxb;
using namespace gxb::gx;
using gen::Game;
using gen::Memory;
using gen::Options;

namespace {

uint32_t seed = 1, count_ = 1;

/* how often a note came up since the test began */
std::map<std::string, uint32_t> before_;
uint32_t noted(const char* name) {
    const auto it = before_.find(name);
    return gx_note_count(name) - (it == before_.end() ? 0 : it->second);
}
const char* const kNotes[] = {
#define NOTE(name, text) #name,
#include "sdk/gx/notes.def"
#undef NOTE
    "GDOverflowed", "GXEnableBreakPt", "GXAbortFrame", "GXPeekZ"};

struct Setup {
    rec::Machine m;
    Memory mem{8u << 20};
    ref::Checker check;
    Driver d;
    uint8_t* fifo;
    explicit Setup(uint32_t ring = 256 * 1024, uint32_t s = seed) {
        m.rng.seed(s);
        d = rec::driver(m, ring);
        fifo = (uint8_t*)mem.take(0x28000);      /* the game's */
        m.on_draw = [this](const rec::Nv& nv, const rec::DrawCall& c) { check.on_draw(nv, c); };
        gx_stats = Stats{};
        gx_set_target(Target{0, 0, 1, 1, 640, 480, 16777215.0f, 0});
        gx_set_driver(&d);
    }
    ~Setup() { gx_set_driver(nullptr); }
    void end() {
        GXFlush();
        m.finish();
        if (!check.want.empty()) rec::fail("draws that never came", (long)check.want.size());
    }
};

/* ---- random sequences ---- */

std::vector<uint64_t> sequence(uint32_t s, int draws, int calls, Options o, uint32_t ring = 256 * 1024, Stats* stats = nullptr, uint32_t* joined = nullptr) {
    Setup t(ring, s);
    Game g(s, t.mem, t.check, o);
    g.fifo = t.fifo;
    g.begin();
    for (int i = 0; i < draws; i++) {
        for (unsigned k = g.r((unsigned)calls); k; k--) g.call();
        g.draw();
    }
    t.end();
    if (stats) *stats = gx_stats;
    if (joined) *joined = t.check.joined;
    return t.check.sums;
}

void random_calls() {
    uint64_t checked = 0;
    for (uint32_t i = 0; i < 12 * count_; i++) checked += sequence(seed * 1000 + i, 400, i % 3 ? 12 : 60, {}).size();
    printf("  %llu passes checked\n", (unsigned long long)checked);
}

/* Dirty tracking: the same calls, once sending only what changed and once everything, give the same draws. */
void dirty() {
    uint64_t passes = 0, sent = 0, all = 0;
    for (uint32_t i = 0; i < 5 * count_; i++) {
        Stats a, b;
        Options o;
        const auto once = sequence(seed * 77 + i, 300, 8, o, 256 * 1024, &a);
        o.resend = true;
        const auto full = sequence(seed * 77 + i, 300, 8, o, 256 * 1024, &b);
        CHECK(once == full);
        passes += once.size(), sent += a.words, all += b.words;
    }
    CHECK(sent * 2 < all);
    printf("  %llu passes, %.0f words each instead of %.0f\n", (unsigned long long)passes, (double)sent / (double)passes, (double)all / (double)passes);
}

/* A draw that changes nothing costs next to nothing, and such draws are joined. */
void joining() {
    uint32_t joined = 0;
    Options o;
    o.simple_tev = true;
    for (uint32_t i = 0; i < 4; i++) {
        uint32_t j;
        sequence(seed * 5 + i, 600, 2, o, 256 * 1024, nullptr, &j);
        joined += j;
    }
    CHECK(joined > 20);
    Setup t;
    o.flushes = false;
    Game g(seed, t.mem, t.check, o);
    g.fifo = t.fifo;
    g.begin();
    for (int i = 0; i < 40; i++) g.draw(GX_QUADS, 4);     /* matrices of every slot are sent once */
    GXFlush();
    const uint32_t before = gx_stats.words;
    for (int i = 0; i < 100; i++) g.draw(GX_QUADS, 4);
    GXFlush();
    CHECK(gx_stats.words - before <= 48);            /* one draw of 400 vertices, or a few where the ring makes a cut */
    for (int i = 0; i < 100; i++) g.draw(GX_TRIANGLESTRIP, 4);
    t.end();
    CHECK(gx_stats.words - before < 48 + 100 * 8);
    printf("  %u draws joined\n", joined);
}

/* A ring so small that it wraps every few draws, with a slow GPU */
void ring() {
    Stats a;
    uint32_t waits = 0;
    Options o;
    for (uint32_t i = 0; i < 6; i++) {
        sequence(seed * 31 + i, 400, 3, o, i & 1 ? 224 * 1024 : 256 * 1024, &a);
        waits += a.ring_waits;
    }
    CHECK(waits > 0);
    /* draws of any size up to half the ring, one after the other */
    Setup t(65536);
    Game g(seed, t.mem, t.check);
    g.fifo = t.fifo;
    g.begin();
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
    GXSetVtxAttrFmt(3, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    for (auto& x : g.s.attr) x.mode = 0;
    g.s.nbt = 0;
    g.s.attr[GX_VA_POS] = {1, 1, GX_F32, 0};
    for (int i = 0; i < 300; i++) g.draw(GX_TRIANGLES, 3 * (1 + (int)g.r(900)));
    g.draw(GX_TRIANGLES, 2730);                      /* 32,760 bytes */
    t.end();
    CHECK(!noted("ring_too_small"));
    GXBegin(GX_TRIANGLES, 3, 3000);
    for (int i = 0; i < 3000; i++) GXPosition3f32(1, 2, 3);
    CHECK(noted("ring_too_small") == 1);
    g.draw();
    t.end();
}

/* ---- program caches ---- */

int evictions;
void caches() {
    /* the container by itself, against a plain list of what was put in */
    Memory mem(1 << 20);
    Cache c;
    c.init((uint8_t*)mem.take(8192), 8192, [](Entry*) { evictions++; });
    std::mt19937 rng(seed);
    std::map<uint32_t, std::vector<uint8_t>> all;
    int found = 0, lost = 0;
    for (int i = 0; i < 30000; i++) {
        const uint32_t key = rng() % 200;
        Entry* e = c.find(key % 13, &key, 4, 1);        /* many equal hashes */
        if (e) {
            found++;
            CHECK(all.count(key) && !memcmp(e->data(), all[key].data(), all[key].size()));
            continue;
        }
        lost++;
        std::vector<uint8_t> v(16 + rng() % 400);
        for (auto& b : v) b = (uint8_t)rng();
        e = c.add(key % 13, &key, 4, 1, (uint32_t)v.size(), "x");
        CHECK(e && (uint8_t*)e >= mem.base && !((uintptr_t)e->data() & 3));
        memcpy(e->data(), v.data(), v.size());
        all[key] = v;
    }
    CHECK(found > 1000 && evictions > 1000);
    CHECK(!c.add(1, &rng, 4, 1, 10000, nullptr));
    /* and in use: more materials and lights than fit, checked draw by draw */
    Stats a, sum = {};
    for (uint32_t i = 0; i < 2; i++) {
        sequence(seed * 9 + i, 900, 60, {}, 256 * 1024, &a);
        sum.tev_evicted += a.tev_evicted, sum.vp_evicted += a.vp_evicted, sum.tev_hits += a.tev_hits, sum.vp_hits += a.vp_hits;
    }
    CHECK(sum.tev_evicted > 100 && sum.vp_evicted > 100 && sum.tev_hits > 10);
    printf("  %u TEV and %u vertex programs evicted, %d of %d plain entries\n", sum.tev_evicted, sum.vp_evicted, evictions, lost);
}

/* ---- programs made while a stage loads ---- */

/* The list by itself, against sets of what each stage needed */
void shader_list() {
    std::mt19937 rng(seed);
    std::vector<uint32_t> memory(16 * 1024 / 4), other(memory.size());
    ShaderList l, m;
    CHECK(!l.block());
    l.init((uint8_t*)memory.data(), 16 * 1024);
    m.init((uint8_t*)other.data(), 16 * 1024);
    typedef std::vector<uint8_t> Key;
    std::map<uint32_t, std::set<Key>> stages;
    std::vector<uint32_t> order;                    /* names, the last visited at the end */
    const auto read = [](ShaderList& from) {
        std::set<Key> all;
        while (const ShaderList::Record* r = from.next()) CHECK(all.insert(Key(r->key(), r->key() + r->key_size)).second && r->hash == r->key()[0] % 5u);
        return all;
    };
    uint32_t forgotten = 0, number = 0;
    for (int turn = 0; turn < 3000; turn++) {
        const uint32_t name = 1 + rng() % (turn < 1000 ? 20 : turn < 2000 ? 150 : 5);
        l.stage(name);
        order.erase(std::remove(order.begin(), order.end(), name), order.end());
        order.push_back(name);
        /* what it had is all there, or, once it was dropped, nothing */
        std::set<Key> have = read(l);
        CHECK(have == stages[name] || have.empty());
        forgotten += have != stages[name];
        for (int n = rng() % 12; n; n--) {
            const uint8_t what = (uint8_t)rng();
            Key key(4 + what % 40 * 4, what);
            const bool news = !have.count(key);
            CHECK(l.mark(what % 5, what % 3, key.data(), (uint32_t)key.size()) == news);
            have.insert(key);
        }
        stages[name] = have;
        CHECK(l.used() <= 16 * 1024);
        l.stage(name);
        CHECK(read(l) == have);
        /* through a file */
        if (turn % 10) continue;
        l.seal();
        other = memory;
        const uint32_t now = m.taken();
        CHECK(now == number + 1), number = now;
        m.stage(name);
        CHECK(read(m) == have);
        for (int k = 0; k < 20; k++) {              /* one wrong bit anywhere in it */
            other = memory;
            const uint32_t at = rng() % (l.used() + 700);
            ((uint8_t*)other.data())[at] ^= (uint8_t)(1u << rng() % 8);
            CHECK(!m.taken() && !m.used());
        }
    }
    CHECK(forgotten > 100);
    std::fill(other.begin(), other.end(), 0);
    CHECK(!m.taken() && !m.used());
}

/* A stage, and then again after a restart: nothing is made while it draws, and every word is the same */
void second_visit() {
    std::vector<uint8_t> file;
    uint32_t needed = 0;
    for (int visit = 0; visit < 3; visit++) {
        Setup t(256 * 1024, seed);
        Options o;
        o.simple_tev = true;                         /* as many states as a stage could have, not thousands */
        Game g(seed * 5, t.mem, t.check, o);
        g.fifo = t.fifo;
        g.begin();
        uint32_t bytes = 0;
        void* const block = gx_list(&bytes);
        CHECK(block && bytes == kListSize);
        if (visit) memcpy(block, file.data(), bytes);
        CHECK(gx_list_taken() == (uint32_t)visit);
        CHECK(!gx_list_stage(77));
        /* the loading screen draws meanwhile, and none of it goes wrong */
        int pictures = 0;
        for (bool more = true; more || pictures < 3; pictures++) {
            const uint32_t before = gx_stats.made_early;
            more = gx_list_make(8);
            CHECK(gx_stats.made_early - before <= 8);
            if (pictures < 3) g.draw();
        }
        const Stats start = gx_stats;
        for (int i = 0; i < 260; i++) {
            for (unsigned k = g.r(6); k; k--) g.call();
            g.draw();
        }
        t.end();
        const uint32_t tev = gx_stats.tev_misses - start.tev_misses, vp = gx_stats.vp_misses - start.vp_misses;
        if (!visit) {
            CHECK(tev > 30 && vp > 30 && !start.made_early && gx_list_note());
            needed = tev + vp;
        } else {
            CHECK(!tev && !vp && gx_stats.made_early >= needed && !gx_list_note());
        }
        if (visit < 2) printf("  visit %d: %u TEV and %u vertex programs made in play, %u before, in %d pictures\n", visit + 1, tev, vp, start.made_early, pictures);
        /* what is still in the caches at a stage's start counts as needed there once it is found there, and only then */
        gx_list_stage(78), g.draw(), t.end();
        gx_list_note(), gx_list_seal();
        file.assign((uint8_t*)block, (uint8_t*)block + bytes);
        gx_list_stage(78);
        CHECK(!gx_list_make(1000) && gx_stats.made_early == start.made_early);
    }
    /* a stage that needs more than the caches hold: it stops in time, and everything still draws right */
    Setup t;
    Game g(seed, t.mem, t.check, Options{});
    g.fifo = t.fifo;
    g.begin();
    for (int visit = 0; visit < 2; visit++) {
        gx_list_stage(5);
        while (gx_list_make(8)) {}
        for (int i = 0; i < 1200; i++) {
            for (unsigned k = g.r(60); k; k--) g.call();
            g.draw();
        }
        t.end();
    }
    CHECK(gx_stats.tev_evicted > 100);
}

/* ---- display lists ---- */

/* Every call in a list between GXBeginDisplayList and End, then called twice */
void lists() {
    uint32_t draws = 0;
    for (uint32_t i = 0; i < 30 * count_; i++) {
        Setup t(256 * 1024, seed + i);
        Game g(seed * 3 + i, t.mem, t.check);
        g.fifo = t.fifo;
        g.begin();
        const uint32_t size = 600000;
        uint8_t* const list = (uint8_t*)t.mem.take(size);
        GXBeginDisplayList(list, size);
        g.in_list = true;
        /* state that a list changes for good; arrays and textures go in as physical addresses */
        for (int k = 0; k < 12; k++) {
            for (unsigned c = g.r(10); c; c--) g.call();
            g.draw(-1, 3 + (int)g.r(30));
        }
        g.in_list = false;
        const uint32_t n = (uint32_t)GXEndDisplayList();
        CHECK(n && n % 32 == 0 && n <= size);
        CHECK(gx_stats.draws == 0);
        for (const auto& w : g.listed) t.check.want.push_back(w);
        draws += (uint32_t)g.listed.size();
        GXCallDisplayList(list, n);
        t.end();
        /* the last state again, from the list's own effect */
        GXBeginDisplayList(list, 32);
        for (int k = 0; k < 10; k++) GXSetTevColor(1, GXColor{1, 2, 3, 4});
        CHECK(GXEndDisplayList() == 0);              /* doesn't fit */
    }
    printf("  %u draws from lists\n", draws);
}

/* The SDK's copies of registers survive a list, and the next call puts them back */
void shadows() {
    Setup t;
    Game g(seed, t.mem, t.check, {});
    g.fifo = t.fifo;
    g.begin();
    uint8_t* const list = (uint8_t*)t.mem.take(4096);
    GXSetBlendMode(GX_BM_BLEND, GX_BL_ONE, GX_BL_ONE, 0);
    GXBeginDisplayList(list, 4096);
    GXSetColorUpdate(0);
    GXSetNumTevStages(3);
    const uint32_t n = (uint32_t)GXEndDisplayList();
    CHECK(hw.bp[0x41] >> 3 & 1);
    GXCallDisplayList(list, n);
    CHECK(!(hw.bp[0x41] >> 3 & 1) && (hw.bp[0x41] & 1) && (hw.bp[0] >> 10 & 15) == 2);
    GXSetDither(0);                                  /* the SDK's register still has color writes on */
    CHECK(hw.bp[0x41] >> 3 & 1);
    GXSetCullMode(GX_CULL_NONE);
    CHECK((hw.bp[0] >> 10 & 15) == 2);               /* written with the next draw */
    GXFlush();
    CHECK((hw.bp[0] >> 10 & 15) == 0);
}

/* GD's calls, written to a list and called, leave the registers that GX's calls leave */
void gd() {
    std::mt19937 rng(seed);
    const auto r = [&](unsigned n) { return (int)(rng() % n); };
    Setup t;
    Game g(seed, t.mem, t.check);
    g.fifo = t.fifo;
    alignas(32) static uint8_t buffer[4096];
    uint8_t* const list = (uint8_t*)t.mem.take(4096);
    (void)buffer;
    for (int round = 0; round < 400; round++) {
        g.begin();
        GXFlush();
        const Hw start = hw;
        GDLObj l;
        GDInitGDLObj(&l, list, 4096);
        __GDCurrentDL = &l;
        const int c0 = r(8), c1 = r(8), aop = r(4), r0 = r(256), r1 = r(256), bm = r(4), bs = r(8), bd = r(8), lop = r(16), on = r(2), off = r(2),
                  dith = r(2), chan = r(2), enable = r(2), amb = r(2), mat = r(2), lights = r(256), diff = r(3), attn = r(3), cull = r(4),
                  gens = 1 + r(4), chans = r(3), stages = 1 + r(8), ind = r(3), zf = r(8), stage = r(4) * 2, map0 = r(8), map1 = r(8),
                  ts = r(4), type = r(2), src = r(12), norm = r(2), post = 64 + 3 * r(20), a = r(16), b = r(16), c = r(16), d = r(16), op = r(2),
                  bias = r(3), scale = r(4), out = r(4), op2 = 8 + r(8), ras = r(4), tx = r(4), fog = r(2) ? 2 + r(2) * 2 : 10, w = 1 + r(1024), h = 1 + r(1024),
                  fmt = r(7), ws = r(3), wt = r(3), min = r(6), mag = r(2), m = r(8), pn = r(10) * 3, t0 = 30 + 3 * r(10), da = r(256);
        const GXColor col = {(u8)r(256), (u8)r(256), (u8)r(256), (u8)r(256)};
        const float lo = (float)r(40) / 8, hi = (float)r(80) / 8, lb = (float)(r(256) - 128) / 32, near = 1 + (float)r(9), far = 100 + (float)r(9000), fs = (float)r(100), fe = fs + 1 + (float)r(900);
        void* const image = t.mem.base + 32 * r(1000);
        static const GXVtxDescList desc[] = {{GX_VA_PNMTXIDX, GX_DIRECT}, {GX_VA_POS, GX_INDEX16}, {GX_VA_NRM, GX_INDEX8}, {GX_VA_CLR0, GX_DIRECT},
                                             {GX_VA_TEX0, GX_INDEX16}, {GX_VA_TEX0 + 3, GX_DIRECT}, {GX_VA_NULL, 0}};
        GDSetAlphaCompare(c0, (u8)r0, aop, c1, (u8)r1);
        const bool etc = r(2);
        if (etc) GDSetBlendModeEtc(bm, bs, bd, lop, (GXBool)on, (GXBool)off, (GXBool)dith);
        else GDSetBlendMode(bm, bs, bd, lop);
        GDSetChanCtrl(GX_COLOR0A0 + chan, (GXBool)enable, amb, mat, (u32)lights, diff, attn);
        GDSetChanAmbColor(GX_COLOR0A0 + chan, col), GDSetChanMatColor(GX_COLOR0A0 + chan, col);
        if (r(2)) GDSetGenMode2((u8)gens, (u8)chans, (u8)stages, (u8)ind, cull);
        else GDSetGenMode((u8)gens, (u8)chans, (u8)stages), GDSetCullMode(cull), GDSetGenMode2((u8)gens, (u8)chans, (u8)stages, (u8)ind, cull);
        GDSetZMode((GXBool)on, zf, (GXBool)off);
        GDSetDstAlpha((GXBool)on, (u8)da);
        GDSetTevOrder(stage, 1, map0, GX_COLOR0A0, 2, map1, GX_COLOR_NULL);
        GDSetTexCoordGen(ts, type, src, (GXBool)norm, (u32)post);
        GDSetTevColorCalc(stage, a, b, c, d, op, bias, scale, 1, out);
        GDSetTevAlphaCalcAndSwap(stage, a & 7, b & 7, c & 7, d & 7, op2, 0, 0, 0, out, ras, tx);
        GDSetTevColor(1 + r(3), col);
        GDSetTevDirect(stage);
        GDSetFog(fog, fs, fe, near, far, col);
        GDSetTexLookupMode(m, ws, wt, min, mag, lo, hi, lb, 0, 1, 0);
        GDSetTexImgAttr(m, (u16)w, (u16)h, fmt);
        GDSetTexImgPtr(m, image);
        GDSetVtxDescv(desc);
        GDSetArray(GX_VA_POS, image, 12), GDSetArray(GX_VA_NBT, image, 9);
        GDSetCurrentMtx((u32)pn, (u32)t0, 60, 60, 60, 60, 60, 60, 60);
        GDPadCurr32();
        const size_t n = (size_t)(l.ptr - l.start);
        CHECK(n % 32 == 0 && !noted("GDOverflowed"));
        /* the color register's number was drawn inside; find it again */
        Hw want, got;
        GXCallDisplayList(list, (u32)n);
        got = hw;
        hw = start;
        GXSetAlphaCompare(c0, (u8)r0, aop, c1, (u8)r1);
        GXSetBlendMode(bm, bs, bd, lop);
        if (etc) GXSetColorUpdate((GXBool)on), GXSetAlphaUpdate((GXBool)off), GXSetDither((GXBool)dith);
        GXSetChanCtrl(GX_COLOR0A0 + chan, (GXBool)enable, amb, mat, (u32)lights, diff, attn);
        GXSetChanAmbColor(GX_COLOR0A0 + chan, col), GXSetChanMatColor(GX_COLOR0A0 + chan, col);
        GXSetNumTexGens((u8)gens), GXSetNumChans((u8)chans), GXSetNumTevStages((u8)stages), GXSetNumIndStages((u8)ind), GXSetCullMode(cull);
        GXSetZMode((GXBool)on, zf, (GXBool)off);
        GXSetDstAlpha((GXBool)on, (u8)da);
        GXSetTevOrder(stage, 1, map0, GX_COLOR0A0), GXSetTevOrder(stage + 1, 2, map1, GX_COLOR_NULL);
        GXSetTevColorIn(stage, a, b, c, d), GXSetTevColorOp(stage, op, bias, scale, 1, out);
        GXSetTevAlphaIn(stage, a & 7, b & 7, c & 7, d & 7), GXSetTevAlphaOp(stage, op2, 0, 0, 0, out), GXSetTevSwapMode(stage, ras, tx);
        GXSetTevDirect(stage);
        GXSetFog(fog, fs, fe, near, far, col);
        GXTexObj o;
        GXInitTexObj(&o, image, (u16)w, (u16)h, fmt, ws, wt, 1), GXInitTexObjLOD(&o, min, mag, lo, hi, lb, 0, 1, 0), GXLoadTexObj(&o, m);
        for (int i = 0; i < 8; i++) GXSetTexCoordScaleManually(i, 1, 32, 32);
        GXClearVtxDesc();
        for (const GXVtxDescList* p = desc; p->attr != GX_VA_NULL; p++) GXSetVtxDesc(p->attr, p->type);
        GXSetArray(GX_VA_POS, image, 12), GXSetArray(GX_VA_NBT, image, 9);
        for (int i = 0; i < 8; i++) GXSetTexCoordGen2(i, 1, GX_TG_TEX0 + i, i ? 60 : (u32)t0, 0, 125);
        GXSetTexCoordGen2(ts, type, src, ts ? 60 : (u32)t0, (GXBool)norm, (u32)post);
        GXSetCurrentMtx((u32)pn);
        GXFlush();
        want = hw;
        for (int i = 0; i < 256; i++) if (want.bp[i] != got.bp[i]) rec::fail("GD and GX leave different BP registers", i, (long)(want.bp[i] ^ got.bp[i]));
        for (int i = 0; i < 0x58; i++) {
            /* GD fills in an emboss source, which nothing reads outside emboss */
            const uint32_t mask = i >= 0x40 && i < 0x48 ? ~(7u << 12) : ~0u;
            if ((want.xf[i] ^ got.xf[i]) & mask) rec::fail("GD and GX leave different XF registers", i, (long)(want.xf[i] ^ got.xf[i]));
        }
        CHECK(!memcmp(want.vcd, got.vcd, 8) && !memcmp(want.mtx_index, got.mtx_index, 8) && want.stride[0] == got.stride[0]);
        CHECK(want.array[0] == got.array[0] && want.image[m] == got.image[m]);
        int same = 0;
        for (int i = 1; i < 4; i++) same += got.reg[i][0] == col.r && got.reg[i][1] == col.g && got.reg[i][2] == col.b && got.reg[i][3] == col.a;
        CHECK(same >= 1);
        /* the chip's fog, as close as its registers allow */
        const Fog f = [&] { Hw keep = hw; hw = got; hw.fog.exact = false; float p[4][4] = {}; p[0][0] = p[1][1] = 1; p[2][2] = -near / (far - near); p[2][3] = -far * near / (far - near); p[3][2] = -1;
                            GXSetProjection(p, GX_PERSPECTIVE), GXFlush(); const Fog x = hw_fog_now(); hw = keep; return x; }();
        if (fog < 8) {
            CHECK(f.type == fog);
            if (fabsf(f.start - fs) > 0.02f * (fe - fs) + 0.01f * fe || fabsf(f.end - fe) > 0.02f * fe) rec::fail("fog from registers", (long)f.start, (long)f.end);
        }
    }
    /* no room: nothing is written past the end, and it is said */
    GDLObj l;
    memset(list, 0x55, 64);
    GDInitGDLObj(&l, list, 32);
    __GDCurrentDL = &l;
    for (int i = 0; i < 9; i++) GDSetZMode(1, 3, 1);
    CHECK(list[32] == 0x55 && noted("GDOverflowed") > 0);
}

/* Lists of garbage: anything may be logged, nothing may be read or written outside */
void broken_lists() {
    std::mt19937 rng(seed);
    Setup t;
    t.m.on_draw = nullptr;
    Game g(seed, t.mem, t.check);
    g.fifo = t.fifo;
    g.begin();
    static const uint8_t ops[] = {0x61, 0x61, 0x61, 0x08, 0x10, 0x10, 0x80, 0x90, 0x98, 0xA0, 0xB8, 0x93, 0x40, 0x20, 0x28, 0x30, 0x48, 0};
    for (int i = 0; i < 20000 * (int)count_; i++) {
        const size_t n = 1 + rng() % 120;
        std::vector<uint8_t> v(n);           /* exactly sized, for the address sanitizer */
        for (auto& b : v) b = (uint8_t)(rng() % 3 ? rng() % 8 : rng());
        for (size_t k = 0; k < n; k += 1 + rng() % 9) v[k] = ops[rng() % sizeof ops];
        /* keep addresses out - arrays, images, nested lists: those are the game's to get right */
        for (size_t k = 0; k + 1 < n; k++) {
            if ((v[k] & 0xF8) == 0x08) v[k + 1] = (uint8_t)(v[k + 1] % 0xA0);
            if (v[k] == 0x61 && ((v[k + 1] & 0xDC) == 0x94)) v[k + 1] = 0x80;
            if (v[k] == 0x40) v[k] = 0x48;
        }
        for (auto& a : hw.array) if (rng() % 2 == 0) a = nullptr;
        for (unsigned a = 0; a < 16; a++) if (hw.array[a]) hw.array[a] = t.mem.base, hw.stride[a] = 32;
        for (auto& m : hw.image) m = g.textures[rng() % g.textures.size()];
        for (auto& p : hw.palettes) p = Palette{};
        GXCallDisplayList(v.data(), (u32)n);
        if (rng() % 4 == 0) for (uint8_t b : v) GXCmd1u8(b);
        for (int k = 0; k < 80; k++) GXCmd1u8(0);
    }
    GXFlush();
    t.m.finish();
    /* a list inside a list: refused, as the chip does */
    const uint32_t nested = noted("list_nested");
    uint8_t* const a = (uint8_t*)t.mem.take(64);
    GXBeginDisplayList(a, 64);
    GXCallDisplayList(a, 32);
    const u32 n = GXEndDisplayList();
    CHECK(n == 32);
    GXCallDisplayList(a, n);
    CHECK(noted("list_nested") == nested + 1);
    const uint32_t missing = noted("vertex_missing");
    g.begin();
    GXBegin(GX_QUADS, 3, 4);
    GXFlush();
    GXBegin(GX_QUADS, 3, 4);
    CHECK(noted("vertex_missing") == missing + 1);
}

/* ---- textures ---- */

void textures() {
    Setup t;
    t.m.lag = false;
    Game g(seed, t.mem, t.check);
    g.fifo = t.fifo;
    int compared = 0;
    for (int round = 0; round < 300; round++) {
        g.begin();
        GXSetTevOp(0, GX_REPLACE);
        g.s.pixel = 0;
        GxbTexture k = *g.textures[g.r(24)];
        /* the words the converter writes (prep/core/src/conv/tex/record.rs) for the sampler in the record */
        k.wrap_s = (uint8_t)g.r(3), k.wrap_t = (uint8_t)g.r(3), k.mag_filter = (uint8_t)g.r(2);
        const bool mip = k.levels > 1 && !(k.flags & GXB_TEX_MIPS_MADE);
        k.min_filter = (uint8_t)(mip ? 2 + g.r(4) : g.r(2)), k.min_lod = (uint8_t)(mip ? g.r(16) : 0), k.max_lod = (uint8_t)(mip ? 16 + g.r(24) : 0);
        const int bias = (int)g.r(256) - 128;
        static const uint32_t wrap[3] = {3, 1, 2};
        /* but for this one: the converter lets neither side of a padded texture repeat, and the GX layer the side that isn't padded */
        const bool linear = k.flags & GXB_TEX_LINEAR, padded = k.flags & GXB_TEX_PADDED;
        const bool odd_s = linear || (padded && k.src_width != k.width), odd_t = linear || (padded && k.src_height != k.height);
        const auto lod = [&](int v) { return (uint32_t)(v > k.dropped * 8 ? v - k.dropped * 8 : 0) * 32; };
        k.nv_address = (odd_s ? 3 : wrap[k.wrap_s]) | (odd_t ? 3 : wrap[k.wrap_t]) << 8 | 3u << 16;
        k.nv_filter = ((uint32_t)(bias * 8) & 0x1FFF) | 0x2000 | (k.flags & GXB_TEX_MIPS_MADE ? 4u : k.min_filter + 1u) << 16 | (k.mag_filter + 1u) << 24;
        k.nv_control0 = 1u << 30 | lod(k.min_lod) << 18 | (k.flags & GXB_TEX_MIPS_MADE ? 0xFFFu : lod(k.max_lod)) << 6;
        GxbTexture* const r = (GxbTexture*)t.mem.take(64);
        *r = k;
        GXTexObj o;
        GXInitTexObj(&o, r, k.src_width, k.src_height, GX_TF_RGBA8, k.wrap_s, k.wrap_t, mip);
        GXInitTexObjLOD(&o, k.min_filter, k.mag_filter, k.min_lod / 8.0f, k.max_lod / 8.0f, (float)bias / 32, 0, 0, 0);
        GXLoadTexObj(&o, 0);
        g.s.tex[0] = ref::Tex{r, k.src_width, k.src_height, {k.wrap_s, k.wrap_t, k.min_filter, k.mag_filter, k.min_lod / 8.0f, k.max_lod / 8.0f, (float)bias / 32}};
        g.s.scale_on[0] = 0;
        GXSetTexCoordScaleManually(0, 0, 0, 0);      /* the SDK gives the coordinate its texture's size again */
        g.draw(GX_QUADS, 4);
        t.end();
        CHECK(t.m.nv.at(0x1B08) == k.nv_address && t.m.nv.at(0x1B14) == k.nv_filter && t.m.nv.at(0x1B0C) == k.nv_control0);
        CHECK(t.m.nv.at(0x1B04) == k.nv_format && t.m.nv.at(0x1B00) == k.rt_gpu_address);
        compared++;
    }
    CHECK(!noted("tex_scale"));
    /* loaded but without pixels, and unknown: left out and said */
    GxbTexture* const r = (GxbTexture*)t.mem.take(64);
    *r = *g.textures[0], r->rt_gpu_address = 0;
    GXTexObj o;
    GXInitTexObj(&o, r, 8, 8, GX_TF_RGBA8, 0, 0, 0), GXLoadTexObj(&o, 0);
    g.s.tex[0] = ref::Tex{r, 8, 8, {}};
    g.draw(GX_QUADS, 4);
    t.end();
    CHECK(noted("tex_no_pixels") == 1);
    GXInitTexObj(&o, g.plain[0], 8, 8, GX_TF_RGBA8, 0, 0, 0), GXLoadTexObj(&o, 0);
    g.s.tex[0].image = g.plain[0];
    g.draw(GX_QUADS, 4);
    t.end();
    CHECK(noted("tex_unknown") >= 1);
    /* a palette reaches the driver, and another one under the same name is noticed */
    const void* seen = nullptr;
    unsigned entries = 0;
    int asked = 0;
    t.m.on_texture = [&](const TexQuery& q) -> const GxbTexture* {
        if (q.width) seen = q.palette, entries = q.palette_entries, asked++;      /* the reference asks without a size */
        return g.textures[0];
    };
    GXTlutObj lut;
    void *const pa = t.mem.take(512), *const pb = t.mem.take(512);
    GXInitTlutObj(&lut, pa, 1, 256), GXLoadTlut(&lut, 3);
    GXInitTexObjCI(&o, g.plain[1], 8, 8, GX_TF_C8, 0, 0, 0, 3), GXLoadTexObj(&o, 0);
    CHECK(GXGetTexObjTlut(&o) == 3);
    g.s.tex[0] = ref::Tex{g.plain[1], 8, 8, {0, 0, 1, 1, 0, 0, 0}};
    g.draw(GX_QUADS, 4), t.end();
    CHECK(seen == pa && entries == 256 && asked >= 1);
    GXInitTlutObj(&lut, pb, 1, 16), GXLoadTlut(&lut, 3);
    g.draw(GX_QUADS, 4), t.end();
    CHECK(seen == pb && entries == 16);
    /* sizes, from the SDK's own rules */
    CHECK(GXGetTexBufferSize(8, 8, GX_TF_I4, 0, 0) == 32 && GXGetTexBufferSize(9, 8, GX_TF_CMPR, 0, 0) == 64);
    CHECK(GXGetTexBufferSize(8, 4, GX_TF_I8, 0, 0) == 32 && GXGetTexBufferSize(4, 4, GX_TF_RGBA8, 0, 0) == 64);
    CHECK(GXGetTexBufferSize(640, 456, GX_TF_RGB565, 0, 0) == 640 * 456 * 2 && GXGetTexBufferSize(16, 16, GX_TF_RGB5A3, 1, 3) == 512 + 128 + 32);
    printf("  %d records\n", compared);
}

/* ---- the rest ---- */

std::vector<std::string> census_lines;
void census() {
    census_lines.clear();
    gx_set_census([](const char* l) { census_lines.push_back(l); });
    gx_name("CensusTest");
    sequence(seed, 300, 20, {});
    {
        Setup t;
        Game g(seed, t.mem, t.check);
        g.fifo = t.fifo;
        g.begin();
        for (int i = 0; i < 50; i++) g.tev_call(), g.draw();
        t.end();
        gx_census_flush();
    }
    gx_set_census(nullptr);
    gx_name(nullptr);
    CHECK(census_lines.size() > 20);
    if (const char* path = getenv("GX_CENSUS")) {
        FILE* const f = fopen(path, "wb");
        CHECK(f);
        for (const auto& l : census_lines) fprintf(f, "%s\n", l.c_str());
        fclose(f);
    }
    printf("  %zu lines\n", census_lines.size());
}

int dones, last_token;
void sync() {
    Setup t;
    Game g(seed, t.mem, t.check);
    g.fifo = t.fifo;
    g.begin();
    GXSetDrawDoneCallback([] { dones++; });
    GXSetDrawSyncCallback([](u16 token) { CHECK(token == last_token + 1); last_token = token; });
    t.m.lag = true;
    for (int i = 1; i <= 100; i++) {
        g.draw(GX_QUADS, 4);
        GXSetDrawSync((u16)i);
        if (i % 7 == 0) gx_poll();
        if (i % 50 == 0) {
            GXDrawDone();
            CHECK(last_token == i && dones == i / 50);
            CHECK(t.m.run_chunks == t.m.pushed_chunks);
        }
    }
    GXSetDrawDone();
    GXWaitDrawDone();
    CHECK(dones == 3);
    GXSetDrawDoneCallback(nullptr);
    CHECK(GXSetDrawSyncCallback(nullptr) != nullptr);
    /* the FIFO that isn't there */
    GXFifoObj f;
    void *rd, *wr;
    GXBool a, b, c, d, e;
    GXGetCPUFifo(&f), GXGetFifoPtrs(&f, &rd, &wr), GXGetGPStatus(&a, &b, &c, &d, &e);
    CHECK(rd == wr && !a && !b && c && d && !e);
    GXEnableBreakPt(wr), GXDisableBreakPt(), GXAbortFrame();
    CHECK(noted("GXEnableBreakPt") == 1 && noted("GXAbortFrame") == 1);
    t.end();
}

void copies() {
    Setup t;
    Game g(seed, t.mem, t.check);
    g.fifo = t.fifo;
    g.target = Target{40, 8, 0.5f, 2, 640, 960, 16777215.0f, 1};
    gx_set_target(g.target);
    g.begin();
    uint32_t cleared = 0, color = 0, depth = 0, x = 0, y = 0;
    t.m.on_clear = [&](const rec::Nv& nv) { cleared = nv.at(0x1D94), color = nv.at(0x1D90), depth = nv.at(0x1D8C), x = nv.at(0x1D98), y = nv.at(0x1D9C); };
    g.draw();
    void* const dest = t.mem.take(64);
    GXSetTexCopySrc(10, 20, 100, 50);
    GXSetTexCopyDst(50, 25, GX_TF_RGB565, 1);
    GXSetCopyClear(GXColor{1, 2, 3, 4}, 0xABCDEF);
    GXCopyTex(dest, 0);
    CHECK(t.m.copies.size() == 1 && !cleared);
    const Copy c = t.m.copies[0];
    CHECK(c.dest == dest && c.x == 45 && c.y == 48 && c.w == 50 && c.h == 100 && c.tex_w == 50 && c.tex_h == 25 && c.half && c.format == GX_TF_RGB565 && !c.display);
    GXSetAlphaUpdate(1), GXSetColorUpdate(1), GXSetZMode(1, 3, 1);
    GXSetDispCopySrc(0, 0, 640, 456);
    GXSetDispCopyDst(640, 456);
    GXCopyDisp(dest, 1);
    t.m.finish();
    CHECK(cleared == 0xF3 && color == 0x04010203 && depth == 0xABCDEF00u && x == (40 | 359u << 16) && y == (8 | 919u << 16));
    CHECK(t.m.copies[1].display && t.m.copies[1].tex_h == 456);
    GXSetZMode(1, 3, 0), GXSetColorUpdate(0), cleared = 0;
    GXCopyDisp(dest, 1), t.m.finish();
    CHECK(cleared == 0x80);
    /* a texture that was just written is asked for again */
    int asked = 0;
    t.m.on_texture = [&](const TexQuery& q) -> const GxbTexture* { asked += q.image == dest && q.width; return g.textures[0]; };
    GXSetColorUpdate(1), GXSetZMode(1, 3, 1);
    GXTexObj o;
    GXInitTexObj(&o, dest, 50, 25, GX_TF_RGB565, 0, 0, 0), GXLoadTexObj(&o, 0);
    g.s.tex[0] = ref::Tex{dest, 50, 25, {0, 0, 1, 1, 0, 0, 0}};
    GXSetTevOp(0, GX_REPLACE);
    g.draw(GX_QUADS, 4), g.draw(GX_QUADS, 4), t.end();
    const int once = asked;
    GXCopyTex(dest, 0);
    CHECK(once >= 1);
    asked = 0;
    g.draw(GX_QUADS, 4), g.draw(GX_QUADS, 4), t.end();
    CHECK(asked >= 1);
    /* line counts */
    CHECK(GXGetNumXfbLines(456, 1) == 456 && GXGetNumXfbLines(480, 1) == 480 && GXSetDispCopyYScale(1) == 456);
    for (u16 efb = 200; efb < 520; efb += 8)
        for (u16 xfb = efb; xfb < 570; xfb += 6) {
            const float s = GXGetYScaleFactor(efb, xfb);
            const int got = GXGetNumXfbLines(efb, s);
            CHECK(got <= xfb && xfb - got <= 8);      /* the SDK's own search stops one step below */
        }
    /* reading back */
    u32 z = 1;
    GXPeekZ(3, 4, &z);
    CHECK(z == 0xFFFFFF && noted("GXPeekZ") == 1);
    t.m.on_peek = [](uint16_t px, uint16_t, uint32_t* pz, uint32_t*) { if (pz) *pz = px * 100u; return true; };
    GXPeekZ(3, 4, &z);
    CHECK(z == 300);
}

/* clearEfb's quad: depth from a 4x4 texture of one value */
void constant_depth() {
    Setup t;
    Game g(seed, t.mem, t.check);
    g.fifo = t.fifo;
    g.begin();
    uint32_t* const z = (uint32_t*)t.mem.take(64);
    for (int i = 0; i < 8; i++) z[i] = 0x00FF00FF, z[8 + i] = 0xFFFFFFFF;
    GXTexObj o;
    GXInitTexObj(&o, z, 4, 4, GX_TF_Z24X8, 0, 0, 0), GXLoadTexObj(&o, 0);
    GXSetZTexture(GX_ZT_REPLACE, GX_TF_Z24X8, 0);
    GXSetZMode(1, GX_ALWAYS, 1);
    bool seen = false;
    t.m.on_draw = [&](const rec::Nv& nv, const rec::DrawCall&) {
        seen = true;
        for (int i = 0; i < 4; i++) ref::near_enough(nv.c[VPC_PROJ + 3][i] * 16777215.0f, nv.c[VPC_PROJ + 2][i], 16777215.0f, "constant depth", i);
    };
    g.draw(GX_QUADS, 4);
    GXFlush(), t.m.finish();
    CHECK(seen && !noted("ztexture"));
    t.check.want.clear();
    /* off again: the reference takes over */
    t.m.on_draw = [&](const rec::Nv& nv, const rec::DrawCall& c) { t.check.on_draw(nv, c); };
    GXSetZTexture(GX_ZT_DISABLE, GX_TF_Z8, 0);
    g.s.ztest = 1, g.s.zfunc = 7, g.s.zwrite = 1;
    g.s.tex[0].image = z, g.s.tex[0].w = g.s.tex[0].h = 4;
    g.draw(GX_QUADS, 4);
    t.end();
    z[3] = 5;                                        /* not constant any more: said, and the depth left alone */
    GXInvalidateTexAll();
    GXSetZTexture(GX_ZT_REPLACE, GX_TF_Z24X8, 0);
    g.draw(GX_QUADS, 4), t.end();
    CHECK(noted("ztexture") == 1);
}

/* Converted meshes: ready-made vertices and words, slots 10 to 15 */
void meshes() {
    Setup t;
    Game g(seed, t.mem, t.check);
    g.fifo = t.fifo;
    g.begin();
    GXSetNumTevStages(1), GXSetTevOp(0, GX_PASSCLR), GXSetNumChans(1);
    alignas(16) static uint8_t vertices[4096];
    t.m.regions.push_back(rec::Region{0x05000000, vertices, sizeof vertices});
    GxbMeshLayout l;
    memset(&l, 0, sizeof l);
    memset(l.nv_format, GXB_NV_OFF, sizeof l.nv_format);
    l.nv_format[GXB_SLOT_POS] = GXB_NV_S16X4, l.nv_format[GXB_SLOT_COL0] = GXB_NV_RGBA8, l.offset[GXB_SLOT_COL0] = 8, l.stride = 12;
    l.pos_frac = 4;
    /* two draws in one stream of words; the second is longer than a chunk, so it comes in pieces that show the same triangles */
    std::vector<uint32_t> words = {1u << 18 | 0x17FC, 5, 0x40000000u | 2u << 18 | 0x1800, 0 | 1 << 16, 2 | 3 << 16, 1u << 18 | 0x17FC, 0, 1u << 18 | 0x17FC, 5};
    words.push_back(0x40000000u | 1500u << 18 | 0x1800);
    for (uint32_t i = 0; i < 1500; i++) words.push_back((i * 2 % 300) | (i * 2 + 1) % 300 << 16);
    words.push_back(1u << 18 | 0x17FC), words.push_back(0);
    float m[3][4], n[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    g.matrix(m);
    Mesh mesh = {&l, GXB_GX_POS | GXB_GX_CLR(0) | GXB_GX_PNMTXIDX, 0x05000000, 1 << 2 | 1 << 12, words.data(), (uint32_t)words.size()};
    std::vector<size_t> sizes;
    t.m.on_draw = [&](const rec::Nv& nv, const rec::DrawCall& c) {
        sizes.push_back(c.index.size());
        CHECK(nv.at(0x1760) == (GXB_NV_S16X4 | 12u << 8) && nv.at(0x1720) == 0x05000000 && nv.at(0x172C) == 0x05000008);
        CHECK(nv.c[VPC_K][3] == 1 / 16.0f);
        for (int i = 0; i < 3; i++) CHECK(!memcmp(nv.c[VPC_POS + 36 + i], m[i], 16) && !memcmp(nv.c[VPC_POS + 6 + i], g.s.pos[2][i], 16));
        for (size_t i = 0; i < c.index.size() && c.index.size() > 4; i++) CHECK(c.index[i] == (i + (sizes.size() - 2) % 4 * 1008) % 300);
    };
    gx_load_slot(12, m, n);
    gx_draw_mesh(mesh);
    GXFlush(), t.m.finish();
    CHECK(sizes == std::vector<size_t>({4, 1008, 1008, 984}));
    g.matrix(m);
    gx_load_slot(12, m, n);
    gx_draw_mesh(mesh);
    GXFlush(), t.m.finish();
    CHECK(sizes.size() == 8);
    /* GX's own slots are GX's own matrices */
    gx_load_slot(2, m, n);
    memcpy(g.s.pos[2], m, 48);
    gx_draw_mesh(mesh);
    GXFlush(), t.m.finish();
    CHECK(sizes.size() == 12);
}

/* Strips and lists of any length arrive as the same triangles, turned the same way, however they are cut */
void long_meshes() {
    Setup t;
    Game g(seed, t.mem, t.check);
    g.fifo = t.fifo;
    g.begin();
    std::mt19937 rng(seed);
    GXSetNumTevStages(1), GXSetTevOp(0, GX_PASSCLR), GXSetNumChans(1);
    alignas(16) static uint8_t vertices[4096];
    t.m.regions.push_back(rec::Region{0x05000000, vertices, sizeof vertices});
    GxbMeshLayout l;
    memset(&l, 0, sizeof l);
    memset(l.nv_format, GXB_NV_OFF, sizeof l.nv_format);
    l.nv_format[GXB_SLOT_POS] = GXB_NV_F32X3, l.stride = 12;
    const auto triangles = [](std::vector<std::array<uint32_t, 3>>& to, uint32_t prim, const std::vector<uint32_t>& x) {
        if (prim == 5) CHECK(x.size() % 3 == 0);
        for (size_t i = 0; i + 2 < x.size(); i += prim == 5 ? 3 : 1) {
            const size_t odd = prim == 6 ? i & 1 : 0;
            to.push_back({x[i + odd], x[i + !odd], x[i + 2]});
        }
    };
    float m[3][4], n[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    g.matrix(m), gx_load_slot(12, m, n);
    std::vector<std::array<uint32_t, 3>> want, got;
    t.m.on_draw = [&](const rec::Nv&, const rec::DrawCall& c) { triangles(got, c.prim, c.index); };
    for (int turn = 0; turn < 400; turn++) {
        std::vector<uint32_t> words;
        want.clear(), got.clear();
        for (uint32_t draw = rng() % 3 + 1; draw; draw--) {
            const uint32_t prim = 5 + rng() % 2;
            /* around the places where it is cut, and anywhere */
            uint32_t count = turn & 1 ? 3 + rng() % 9000 : 1008 * (1 + rng() % 3) - 12 + rng() % 24;
            if (prim == 5) count -= count % 3;
            std::vector<uint32_t> index(count);
            for (uint32_t& x : index) x = rng() % 300;
            triangles(want, prim, index);
            words.push_back(1u << 18 | 0x17FC), words.push_back(prim);
            for (uint32_t i = 0; i + 1 < count;) {
                const uint32_t n = std::min<uint32_t>(count / 2 - i / 2, turn % 4 == 3 ? 1 + rng() % 700 : 2047u);
                words.push_back(0x40000000u | n << 18 | 0x1800);
                for (const uint32_t to = i + n * 2; i < to; i += 2) words.push_back(index[i] | index[i + 1] << 16);
            }
            if (count & 1) words.push_back(1u << 18 | 0x1808), words.push_back(index.back());
            words.push_back(1u << 18 | 0x17FC), words.push_back(0);
        }
        Mesh mesh = {&l, GXB_GX_POS, 0x05000000, 1, words.data(), (uint32_t)words.size()};
        gx_draw_mesh(mesh);
        GXFlush(), t.m.finish();
        CHECK(got == want);
    }
}

/* A mesh outside the picture isn't sent, and only then: against the corners of what the camera sees, whatever the matrix does */
void outside() {
    Setup t;
    std::mt19937 rng(seed);
    const auto f = [&](float lo, float hi) { return lo + (hi - lo) * (float)(rng() >> 8) / 16777216.0f; };
    GxbMeshLayout l;
    memset(&l, 0, sizeof l);
    memset(l.nv_format, GXB_NV_OFF, sizeof l.nv_format);
    l.nv_format[GXB_SLOT_POS] = GXB_NV_F32X3, l.stride = 12;
    const uint32_t words[] = {1u << 18 | 0x17FC, 5, 1u << 18 | 0x1810, 2u << 24, 1u << 18 | 0x17FC, 0};
    t.m.on_draw = [](const rec::Nv&, const rec::DrawCall&) {};
    alignas(16) static uint8_t vertices[64];
    t.m.regions.push_back(rec::Region{0x05000000, vertices, sizeof vertices});
    int gone = 0, stayed = 0, tight = 0;
    for (int turn = 0; turn < 20000; turn++) {
        const bool ortho = turn % 4 == 3;
        float p[4][4] = {};
        p[0][0] = f(0.5f, 3), p[1][1] = f(0.5f, 3), p[2][2] = -0.01f, p[2][3] = -1;
        p[0][ortho ? 3 : 2] = f(-0.5f, 0.5f), p[1][ortho ? 3 : 2] = f(-0.5f, 0.5f), p[3][ortho ? 3 : 2] = ortho ? 1.0f : -1.0f;
        if (ortho) p[0][0] *= 0.1f, p[1][1] *= 0.1f;
        GXSetProjection(p, ortho ? GX_ORTHOGRAPHIC : GX_PERSPECTIVE);
        /* turned, stretched, sheared and mirrored */
        float m[3][4], n[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        const float size = f(0.1f, 3);
        for (auto& row : m) for (int k = 0; k < 4; k++) row[k] = k < 3 ? f(-1, 1) * size : f(-20, 20);
        const float c[3] = {f(-3, 3), f(-3, 3), f(-3, 3)}, radius = turn % 50 ? f(0, 4) : 0;
        const bool slot = turn & 1;
        if (slot) gx_load_slot(0, m, n), GXSetCurrentMtx(3);
        else gx_load_slot(2, m, n), GXSetCurrentMtx(6);
        Mesh mesh = {&l, GXB_GX_POS | (slot ? (uint32_t)GXB_GX_PNMTXIDX : 0), 0x05000000, 1, words, 6};
        mesh.center = c, mesh.radius = radius;
        const uint32_t culled = gx_stats.culled, draws = gx_stats.draws;
        gx_draw_mesh(mesh);
        const bool out = gx_stats.culled != culled;
        CHECK(out == (gx_stats.draws == draws));
        /* the same planes in clip space, of the sphere's own farthest point */
        double far = 1e30;                          /* over the planes: how far inside the best point is, at the worst one */
        for (int plane = 0; plane < (ortho ? 4 : 5); plane++) {
            const int axis = plane >> 1;
            const double sign = plane & 1 ? -1 : 1;
            double k[3], d = 0;
            for (int i = 0; i < 4; i++) {
                const double w = ortho ? i == 3 : -(double)m[2][i];
                const double v = plane == 4 ? w : w + sign * ((double)p[axis][axis] * m[axis][i] + (ortho ? i == 3 ? p[axis][3] : 0.0 : (double)p[axis][2] * m[2][i]));
                (i < 3 ? k[i] : d) = v;
            }
            const double length = sqrt(k[0] * k[0] + k[1] * k[1] + k[2] * k[2]);
            far = std::min(far, (k[0] * c[0] + k[1] * c[1] + k[2] * c[2] + d) / (length + 1e-9) + radius);
        }
        if (out) CHECK(far < 1e-3);
        else CHECK(far > -5e-3 * (1 + radius) - 1e-3);
        gone += out, stayed += !out, tight += fabs(far) < 0.1;
        /* fur moves the vertices, and without clipping GX draws beyond the sides */
        if (out && gone % 16 == 0) {
            GXSetClipMode(GX_CLIP_DISABLE), gx_draw_mesh(mesh), GXSetClipMode(GX_CLIP_ENABLE);
            CHECK(gx_stats.draws == draws + 1);
            mesh.center = nullptr, gx_draw_mesh(mesh);
            CHECK(gx_stats.draws == draws + 2);
        }
        if (turn % 100 == 0) GXFlush(), t.m.finish();
    }
    GXFlush(), t.m.finish();
    CHECK(gone > 3000 && stayed > 3000 && tight > 50);
    printf("  %d outside, %d drawn\n", gone, stayed);
}

/* Somebody else draws in between; and only the first constants are lost */
void lost() {
    Setup t;
    Game g(seed, t.mem, t.check);
    g.fifo = t.fifo;
    g.begin();
    for (int i = 0; i < 200; i++) {
        for (int k = 0; k < 4; k++) g.call();
        g.draw();
        if (i % 5 == 0) GXFlush(), t.m.forget(), gx_state_lost();
        if (i % 5 == 2) {
            GXFlush(), t.m.finish();
            for (int k = 0; k < 8; k++) t.m.nv.c[k / 4][k % 4] = -7;
            gx_constants_lost(0, 2);
        }
    }
    t.end();
    /* and with no driver at all: state is kept, draws are dropped and said */
    gx_set_driver(nullptr);
    const uint32_t before = noted("no_driver");
    GXSetNumTevStages(1);
    GXBegin(GX_QUADS, 3, 4);
    for (int i = 0; i < 4; i++) { uint32_t a, b = 0; g.vertex(&a, &b); }
    GXDrawDone();
    CHECK(noted("no_driver") > before);
    gx_set_driver(&t.d);
    t.m.forget();
    g.s.nstages = 1;
    g.draw();
    t.end();
}

/* No driver from the start, as in the game until G03: nothing crashes or waits, and the log says so once */
void no_driver() {
    Setup t;
    logged.clear();
    gx_set_driver(nullptr);
    static bool found;
    static const char* const of = "Model";
    found = false;
    gxb_draws_with([](const void* a, const void* b, const char* names[2]) { found = true, names[0] = *(const char* const*)a, names[1] = (const char*)b; }, &of, "skin");
    CHECK(!found);      /* only for a line */
    for (int frame = 0; frame < 3; frame++) {
        Game g(seed + (uint32_t)frame, t.mem, t.check, Options{});
        g.fifo = t.fifo;
        g.begin();
        for (int i = 0; i < 200; i++) {
            g.call();
            GXBegin(GX_TRIANGLES, 0, 3);
            for (int k = 0; k < 3; k++) GXPosition3f32(0, 0, 0);
        }
        GXCopyDisp(t.fifo, GX_TRUE);
        GXSetDrawDone();
        GXWaitDrawDone();
        GXDrawDone();
        GXFlush();
        gx_poll();
        u32 z;
        GXPeekZ(1, 1, &z);
    }
    int said = 0;
    gxb_draws(nullptr, nullptr);
    for (const std::string& line : logged) {
        if (line.find("no_driver") == std::string::npos) continue;
        said++;
        CHECK(line.find(" in Model, material skin") != std::string::npos);
    }
    CHECK(said == 1 && found);
    std::set<std::string> each(logged.begin(), logged.end());
    CHECK(each.size() == logged.size());
}

/* Lights: the SDK's formulas, checked for what they promise */
void lights() {
    std::mt19937 rng(seed);
    const auto f = [&](float lo, float hi) { return lo + (hi - lo) * (float)(rng() >> 8) / 16777216.0f; };
    struct L { uint32_t pad[3], color; float a[3], k[3], pos[3], dir[3]; };
    for (int i = 0; i < 2000; i++) {
        GXLightObj o;
        L l;
        const float cut = f(1, 89), c = cosf(cut * 3.14159265f / 180), dist = f(1, 5000), bright = f(0.01f, 0.99f);
        const auto at = [&](float x) { return l.a[0] + l.a[1] * x + l.a[2] * x * x; };
        const auto spot = [&](int fn) { GXInitLightSpot(&o, cut, fn), memcpy(&l, &o, 64); };
        const float e = 4e-3f / (1 - c);
        spot(GX_SP_COS), CHECK(fabsf(at(1) - 1) < e && fabsf(at(c)) < e);
        spot(GX_SP_COS2), CHECK(fabsf(at(1) - 1) < e && fabsf(at(c)) < e);
        spot(GX_SP_SHARP), CHECK(fabsf(at(1) - 1) < e / (1 - c) && fabsf(at(c)) < e / (1 - c));
        spot(GX_SP_RING1), CHECK(fabsf(at(1)) < e / (1 - c) && fabsf(at(c)) < e / (1 - c) && fabsf(at((1 + c) / 2) - 1) < e / (1 - c));
        spot(GX_SP_FLAT), CHECK(fabsf(at(c)) < 0.2f && at(1) > 0);
        GXInitLightSpot(&o, 120, GX_SP_COS), memcpy(&l, &o, 64), CHECK(l.a[0] == 1 && l.a[1] == 0 && l.a[2] == 0);
        for (int fn = GX_DA_GENTLE; fn <= GX_DA_STEEP; fn++) {
            GXInitLightDistAttn(&o, dist, bright, fn), memcpy(&l, &o, 64);
            CHECK(fabsf(1 / (l.k[0] + l.k[1] * dist + l.k[2] * dist * dist) - bright) < 1e-4f);
        }
        GXInitLightDistAttn(&o, dist, 1.5f, GX_DA_STEEP), memcpy(&l, &o, 64), CHECK(l.k[0] == 1 && l.k[1] == 0 && l.k[2] == 0);
        float x = f(-1, 1), y = f(-1, 1), z = f(-1, 1);
        const float len = sqrtf(x * x + y * y + z * z);
        x /= len, y /= len, z /= len;
        GXInitSpecularDir(&o, x, y, z), memcpy(&l, &o, 64);
        CHECK(fabsf(l.dir[0] * l.dir[0] + l.dir[1] * l.dir[1] + l.dir[2] * l.dir[2] - 1) < 1e-3f);
        CHECK(l.pos[0] == -x * 1048576.0f && fabsf(l.dir[0] * (1 - z) + x * l.dir[2]) < 1e-3f);
    }
    /* GXProject against matrices written out */
    for (int i = 0; i < 500; i++) {
        float m[3][4], p[7], v[6] = {f(0, 50), f(0, 50), f(100, 640), f(100, 480), 0, 1}, sx, sy, sz;
        for (int k = 0; k < 12; k++) m[k / 4][k % 4] = f(-1, 1);
        m[2][3] = -10;
        const bool ortho = i & 1;
        p[0] = ortho, p[1] = f(1, 2), p[2] = f(-.1f, .1f), p[3] = f(1, 2), p[4] = f(-.1f, .1f), p[5] = -0.01f, p[6] = -1;
        const float q[3] = {f(-2, 2), f(-2, 2), f(-2, 2)};
        double e[3];
        for (int k = 0; k < 3; k++) e[k] = (double)m[k][0] * q[0] + (double)m[k][1] * q[1] + (double)m[k][2] * q[2] + m[k][3];
        const double w = ortho ? 1 : -e[2], cx = p[1] * e[0] + p[2] * (ortho ? 1 : e[2]), cy = p[3] * e[1] + p[4] * (ortho ? 1 : e[2]), cz = p[5] * e[2] + p[6];
        GXProject(q[0], q[1], q[2], m, p, v, &sx, &sy, &sz);
        CHECK(fabs(sx - (v[0] + v[2] / 2 + cx / w * v[2] / 2)) < 0.05 && fabs(sy - (v[1] + v[3] / 2 - cy / w * v[3] / 2)) < 0.05 && fabs(sz - (cz / w + 1)) < 1e-3);
    }
}

const struct { const char* name; void (*f)(); } kTests[] = {
    {"no_driver", no_driver},   /* first: a note is logged only once in a run */
    {"random", random_calls}, {"dirty", dirty}, {"joining", joining}, {"ring", ring}, {"caches", caches}, {"shader_list", shader_list}, {"second_visit", second_visit}, {"lists", lists}, {"outside", outside},
    {"shadows", shadows}, {"gd", gd}, {"broken", broken_lists}, {"textures", textures}, {"census", census}, {"sync", sync},
    {"copies", copies}, {"depth", constant_depth}, {"meshes", meshes}, {"long_meshes", long_meshes}, {"lost", lost}, {"lights", lights}};

} /* namespace */

int main(int argc, char** argv) {
    std::vector<std::string> only;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--seed" && i + 1 < argc) seed = (uint32_t)atoi(argv[++i]);
        else if (a == "--count" && i + 1 < argc) count_ = (uint32_t)atoi(argv[++i]);
        else only.push_back(a);
    }
    for (const auto& t : kTests) {
        bool run = only.empty();
        for (const auto& o : only) run |= o == t.name;
        if (!run) continue;
        printf("%s\n", t.name);
        fflush(stdout);
        for (const char* n : kNotes) before_[n] = gx_note_count(n);
        t.f();
    }
    printf("all passed\n");
    return 0;
}
