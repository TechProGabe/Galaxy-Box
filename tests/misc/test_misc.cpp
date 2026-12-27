/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * G13: what bends, shines, mirrors or has fur, against wii.h. run.py builds and runs this; tests can be named on the command line. */
#include "../model/machine.h"
#include <algorithm>
#include <stdarg.h>

#include <set>

#include "bridge.h"
#include "gxb/frame.h"
#include "gxb/gpu.h"
#include "gxb/misc.h"
#include "wii.h"

extern "C" {
int gxb_frame_last_steps(void) { return 1; }
void gxb_mem_cpu_wrote(const void*, uint32_t) {}
void gxb_log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vprintf(format, args), printf("\n");
    va_end(args);
}
}

namespace {
/* what gx_sdk.h leaves out, because the layer takes numbers */
enum { GX_INDTEXSTAGE0, GX_ITS_1 = 0, GX_ITS_2, GX_ITS_4, GX_ITM_0 = 1, GX_ITM_1, GX_ITM_2 };
int random_states = 60;
wii::Wii& real = wii::it;

/* Textures that nothing else uses: bending rewrites them */
files::Texture* fresh(Machine& m, const char* name, int w, int h, int format, int gx, const std::function<uint32_t(int, int)>& color) {
    m.art.all.push_back(std::make_unique<files::Texture>());
    files::Texture& t = *m.art.all.back();
    t.name = name, t.w = w, t.h = h;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) t.argb.push_back(color(x, y));
    files::convert(m.art.pixels, t, format, gx);
    return &t;
}
/* A texture for both uses as the converter stores it: the picture, and right behind its record the one that is read for offsets */
files::Texture* twice(Machine& m, files::Texture* t, int format) {
    files::Texture second = *t;
    files::convert(m.art.pixels, second, format, t->record.gx_format);
    t->behind = second.record, t->behind.flags |= GXB_TEX_OFFSETS, t->record.flags |= GXB_TEX_BOTH;
    return t;
}
int wave(double v) { return (int)lround(128 + 120 * sin(v)); }
/* Slow waves, all different in the four channels; intensity formats keep blue and alpha */
uint32_t offsets(int x, int y, int n) {
    const double k = 2 * 3.14159265358979 / n;
    return argb(wave(x * k), wave((x + y) * k), wave(y * k + 1), wave((x - y) * k + 2));
}
uint32_t squares(int x, int y, int n) {               /* soft ones: a bend that is a little off shows a little */
    const double k = 2 * 3.14159265358979 / n * 2;
    return argb(255, wave(x * k), wave(y * k), wave((x + y) * k));
}

struct Drawing {                                      /* starts and ends one picture that is compared */
    Machine& m;
    explicit Drawing(Machine& machine) : m(machine) {
        m.clear();
        real.chip = &m.c, real.on = true, real.shape = nullptr, real.images.clear();
        real.clear({{0x20, 0x30, 0x48, 255}});
    }
    ~Drawing() { real.on = false; }
    void compare(const std::string& name, int allowed, int most_wrong, int most_edges = 6) {
        m.done();
        const wii::Wii::Difference d = real.compare(m.screen, m.c.back, allowed);
        if (!pictures.empty()) m.screen.save(m.c.back, pictures + "/" + name + ".ppm"), real.save(pictures + "/" + name + "_gx.ppm");
        printf("  %s: %llu pixels drawn, moved by up to %.1f texels; %d off by more than %d, %d at most, %.2f on average; %d on edges left out\n", name.c_str(),
               (unsigned long long)real.drawn, real.most_bend, d.wrong, allowed, d.worst, d.mean, d.edges);
        if (d.wrong > most_wrong) {
            const picture::Rgba8 g = m.screen.look(m.c.back, d.first % 640, d.first / 640);
            const wii::Rgba& w = real.color[(size_t)d.first];
            printf("  the first at %d, %d: %d %d %d, wanted %d %d %d\n", d.first % 640, d.first / 640, g.r, g.g, g.b, w[0], w[1], w[2]);
            rec::fail("the picture isn't GX's", d.wrong);
        }
        if (real.drawn < 2000) rec::fail("nothing was drawn", (long)real.drawn);
        if (d.edges * 100 > 640 * 480 * most_edges) rec::fail("too much was left out", d.edges);
    }
};

void texture(const files::Texture& t, unsigned map, int wrap = GX_REPEAT) {
    GXTexObj o;
    GXInitTexObj(&o, const_cast<GxbTexture*>(&t.record), (u16)t.w, (u16)t.h, (GXTexFmt)t.record.gx_format, (GXTexWrapMode)wrap, (GXTexWrapMode)wrap, 0);
    GXInitTexObjLOD(&o, GX_LINEAR, GX_LINEAR, 0, 0, 0, 0, 0, GX_ANISO_1);
    GXLoadTexObj(&o, map);
}
/* A plain start: one stage that shows map 0 at coordinate 0, seen without a projection, corners in pixels */
void flat() {
    const float ortho[4][4] = {{2.0f / 640, 0, 0, -1}, {0, -2.0f / 456, 0, 1}, {0, 0, -0.001f, 0}, {0, 0, 0, 1}}, one[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, -1}};
    GXSetProjection(ortho, GX_ORTHOGRAPHIC), GXLoadPosMtxImm(one, GX_PNMTX0), GXSetCurrentMtx(GX_PNMTX0);
    GXSetCullMode(GX_CULL_NONE), GXSetZMode(0, GX_ALWAYS, 0), GXSetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
    GXSetAlphaCompare(GX_ALWAYS, 0, GX_AOP_AND, GX_ALWAYS, 0), GXSetFog(GX_FOG_NONE, 0, 1, 0.1f, 1, GXColor{0, 0, 0, 0});
    GXClearVtxDesc(), GXSetVtxDesc(GX_VA_POS, GX_DIRECT), GXSetVtxDesc(GX_VA_TEX0, GX_DIRECT);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0), GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
    GXSetNumChans(0), GXSetNumTexGens(1), GXSetNumTevStages(1), GXSetNumIndStages(0);
    GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY, 0, GX_PTIDENTITY);
    GXSetTevDirect(GX_TEVSTAGE0), GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR_NULL), GXSetTevOp(GX_TEVSTAGE0, GX_REPLACE);
    for (int i = 0; i < 8; i++) GXSetTexCoordScaleManually(i, 0, 0, 0);
}
void quad(float x, float y, float w, float h, float s = 1, float t = 1, float z = 0) {
    GXBegin(GX_QUADS, GX_VTXFMT0, 4);
    for (int i = 0; i < 4; i++) {
        const int a = i == 1 || i == 2, b = i > 1;
        GXPosition3f32(x + (a ? w : 0), y + (b ? h : 0), z), GXTexCoord2f32(a ? s : 0, b ? t : 0);
    }
}

/* ---- the texels that can bend, one format at a time ---- */
void formats() {
    Machine m;
    struct Kind { const char* name; int format, gx, behind; } const kinds[] = {{"ia8", files::A8Y8, GX_TF_IA8, 0}, {"i8", files::AY8, GX_TF_I8, 0}, {"rgba8", files::A8R8G8B8, GX_TF_RGBA8, 0},
        {"linear", files::LIN_A8R8G8B8, GX_TF_RGBA8, 0}, {"twice", files::A8R8G8B8, GX_TF_RGBA8, files::A8R8G8B8}, {"twice, two channels", files::A8R8G8B8, GX_TF_RGBA8, files::G8B8}};
    files::Texture* const under = fresh(m, "under", 64, 64, files::A8R8G8B8, GX_TF_RGBA8, [](int x, int y) { return squares(x, y, 64); });
    Drawing d(m);
    flat();
    int n = 0;
    std::vector<std::pair<size_t, std::vector<uint8_t>>> untouched;
    for (const Kind& k : kinds) {
        const bool solid = k.behind == files::G8B8;             /* alpha isn't in it, so S is the same everywhere */
        const int size = k.format == files::LIN_A8R8G8B8 ? 48 : 32;
        /* S and T, then T and U: which ones are needed decides how texels of three numbers are kept */
        for (int pair = 0; pair < (k.format == files::AY8 ? 1 : 2); pair++, n++) {
            files::Texture* const map = fresh(m, k.name, size, size, k.format, k.gx, [&](int x, int y) { return offsets(x, y, size) | (solid ? 0xFF000000 : 0); });
            if (k.behind) {
                twice(m, map, k.behind);
                const size_t at = map->record.rt_gpu_address - m.art.pixels.gpu;
                untouched.emplace_back(at, std::vector<uint8_t>(&m.art.pixels.memory[at], &m.art.pixels.memory[at] + map->record.pixel_size));
            }
            texture(*under, 0), texture(*map, 1, k.format == files::LIN_A8R8G8B8 ? GX_CLAMP : GX_REPEAT);
            const float s_t[2][3] = {{0.03f, 0.01f, 0}, {-0.02f, 0.04f, 0}}, t_u[2][3] = {{0, 0.03f, 0.01f}, {0, -0.02f, 0.04f}};
            GXSetNumIndStages(1), GXSetIndTexOrder(GX_INDTEXSTAGE0, GX_TEXCOORD0, GX_TEXMAP1), GXSetIndTexCoordScale(GX_INDTEXSTAGE0, GX_ITS_1, GX_ITS_1);
            GXSetTevIndWarp(GX_TEVSTAGE0, GX_INDTEXSTAGE0, 1, 0, GX_ITM_0), GXSetIndTexMtx(GX_ITM_0, pair ? t_u : s_t, 1);
            quad((float)(n % 4) * 150 + 20, (float)(n / 4) * 150 + 10, 140, 140);
        }
    }
    d.compare("formats", 6, 20);
    CHECK(real.most_bend > 5);
    for (const auto& [at, was] : untouched) CHECK(!memcmp(was.data(), &m.art.pixels.memory[at], was.size()));      /* not written to */
}

/* ---- a map that archives share, read for offsets though the converter didn't mark it: its texels stay as they are, and the room has the offsets ---- */
void shared() {
    gxb_picture_shared = [](uint32_t) { return 1; };
    for (const int kind : {0, 1, 2}) {                         /* not marked; marked; not marked, and no room */
        const bool marked = kind == 1;
        chip::bends_used = kind == 2 ? 1024 : sizeof chip::bends;
        Machine m;
        files::Texture* const under = fresh(m, "under", 64, 64, files::A8R8G8B8, GX_TF_RGBA8, [](int x, int y) { return squares(x, y, 64); });
        files::Texture* const map = fresh(m, "map", 32, 32, files::A8R8G8B8, GX_TF_RGBA8, [](int x, int y) { return offsets(x, y, 32); });
        if (marked) map->record.flags |= GXB_TEX_OFFSETS;
        const uint32_t before = gx::gx_note_count("ind_not_marked");
        const auto was = m.art.pixels.memory;
        Drawing d(m);
        flat();
        const float s_t[2][3] = {{0.03f, 0.01f, 0}, {-0.02f, 0.04f, 0}};
        for (int i = 0; i < 2; i++) {
            texture(*under, 0), texture(*map, 1);
            GXSetNumIndStages(1), GXSetIndTexOrder(GX_INDTEXSTAGE0, GX_TEXCOORD0, GX_TEXMAP1), GXSetIndTexCoordScale(GX_INDTEXSTAGE0, GX_ITS_1, GX_ITS_1);
            GXSetTevIndWarp(GX_TEVSTAGE0, GX_INDTEXSTAGE0, 1, 0, GX_ITM_0), GXSetIndTexMtx(GX_ITM_0, s_t, 1);
            quad(20, 20, 140, 140);
        }
        if (kind == 2) m.done();
        else d.compare("shared", 6, 60);
        CHECK((m.art.pixels.memory == was) == !marked);
        CHECK((gx::gx_note_count("ind_not_marked") > before) == (kind == 2));
    }
    gxb_picture_shared = nullptr;
    chip::bends_used = sizeof chip::bends;
}

/* ---- offsets that two archives share (GXB_TEX_ONE_WAY): two records of the same texels, which are changed once for both. Opaque ones in
 * 16 bits, without red and alpha, bend like those in 32, whether the matrix reads alpha or not ---- */
void one_way() {
    gxb_picture_shared = [](uint32_t) { return 1; };
    static const int formats[5][2] = {{files::G8B8, GX_TF_CMPR}, {files::A8R8G8B8, GX_TF_CMPR}, {files::AY8, GX_TF_I8}, {files::A8Y8, GX_TF_IA8}, {files::G8B8, GX_TF_RGB565}};
    const uint32_t noted = gx::gx_note_count("ind_not_marked") + gx::gx_note_count("ind_shared") + gx::gx_note_count("ind_drawn") + gx::gx_note_count("ind_three");
    for (const int alpha : {0, 1, 2}) {              /* the matrix reads blue and green; alpha and blue; all three */
        Machine m;
        files::Texture* const under = fresh(m, "under", 64, 64, files::A8R8G8B8, GX_TF_RGBA8, [](int x, int y) { return squares(x, y, 64); });
        std::vector<std::vector<uint8_t>> was;
        std::vector<files::Texture*> maps;
        for (const auto& f : formats) {
            if (alpha == 2 && f[0] == files::A8R8G8B8) continue;                /* 32 bits keep two of three: that's why G8B8 (ind_three) */
            const bool opaque = f[0] != files::AY8 && f[0] != files::A8Y8;
            maps.push_back(fresh(m, "map", 32, 32, f[0], f[1], [&](int x, int y) { return offsets(x, y, 32) | (opaque ? 0xFF000000 : 0); }));
            maps.back()->record.flags |= GXB_TEX_OFFSETS | (f[0] == files::A8R8G8B8 ? 0 : GXB_TEX_ONE_WAY);
        }
        Drawing d(m);
        for (const files::Texture* t : maps) {                  /* GX reads the picture on the disc, where red and alpha are */
            if ((t->record.nv_format >> 8 & 0xFF) != files::G8B8) continue;
            wii::Image& i = real.images[t->record.rt_gpu_address];
            i.w = t->w, i.h = t->h;
            for (const uint32_t c : t->argb) for (const int by : {16, 8, 0, 24}) i.px.push_back((uint8_t)(c >> by));
        }
        const auto at = [&](const files::Texture* t) { return &m.art.pixels.memory[t->record.rt_gpu_address - m.art.pixels.gpu]; };
        const std::vector<uint8_t> packed(at(maps[0]), at(maps[0]) + maps[0]->record.pixel_size);
        const auto bend = [&](const files::Texture& map, float x, float y) {
            flat(), texture(*under, 0), texture(map, 1);
            const float green = alpha == 2 ? 0.02f : 0, s_t[2][3] = {{0.03f, 0.01f, green}, {-0.02f, 0.04f, green}}, t_u[2][3] = {{0, 0.03f, 0.01f}, {0, -0.02f, 0.04f}};
            GXSetNumIndStages(1), GXSetIndTexOrder(GX_INDTEXSTAGE0, GX_TEXCOORD0, GX_TEXMAP1), GXSetIndTexCoordScale(GX_INDTEXSTAGE0, GX_ITS_1, GX_ITS_1);
            GXSetTevIndWarp(GX_TEVSTAGE0, GX_INDTEXSTAGE0, 1, 0, GX_ITM_0), GXSetIndTexMtx(GX_ITM_0, alpha ? s_t : t_u, 1);
            quad(x, y, 95, 95);
        };
        for (int again = 0; again < 2; again++)
            for (size_t i = 0; i < maps.size(); i++) {
                files::Texture other = *maps[i];               /* the second archive's record */
                bend(*maps[i], (float)i * 102 + 6, (float)again * 210 + 5);
                m.done();
                const std::vector<uint8_t> once(at(maps[i]), at(maps[i]) + other.record.pixel_size);
                bend(other, (float)i * 102 + 6, (float)again * 210 + 110);
                m.done();
                CHECK(!memcmp(once.data(), at(maps[i]), once.size()));
                if (!again) was.push_back(once);
                CHECK(was[i] == once);
            }
        d.compare(alpha == 2 ? "one way, all three" : alpha ? "one way, with alpha" : "one way", 6, 60);
        CHECK(real.most_bend > 5);
        /* An archive that only borrowed them goes: they stay as they are. Then the heap with the lender goes, and the file comes back at the same
         * place as it is in the pack: changed once more, for both, and the same picture */
        files::Texture other = *maps[0];
        const uint32_t gpu = other.record.rt_gpu_address, size = other.record.pixel_size;
        uint32_t fence;
        const auto go = [&](uint32_t from, uint32_t bytes) { CHECK(gx::gx_let_go((const void*)(uintptr_t)from, bytes, from, &fence) != gx::LET_GO_BUSY); };
        go(under->record.rt_gpu_address, under->record.pixel_size);
        bend(other, 6, 5), m.done();
        CHECK(!memcmp(was[0].data(), at(maps[0]), size));
        for (int round = 0; round < 3; round++) {
            go(gpu - 128, size + 256);
            memcpy(at(maps[0]), packed.data(), size);
            for (const files::Texture* t : {maps[0], &other}) {
                bend(*t, 6, 5), m.done();
                CHECK(!memcmp(was[0].data(), at(maps[0]), size));
            }
        }
    }
    CHECK(gx::gx_note_count("ind_not_marked") + gx::gx_note_count("ind_shared") + gx::gx_note_count("ind_drawn") + gx::gx_note_count("ind_three") == noted);
    {   /* Drawn all the same: that is said */
        Machine m;
        files::Texture* const map = fresh(m, "map", 32, 32, files::G8B8, GX_TF_CMPR, [](int x, int y) { return offsets(x, y, 32) | 0xFF000000; });
        map->record.flags |= GXB_TEX_OFFSETS | GXB_TEX_ONE_WAY;
        flat(), texture(*map, 0), quad(20, 20, 95, 95);
        m.done();
        CHECK(gx::gx_note_count("ind_drawn") > 0);
    }
    gxb_picture_shared = nullptr;
}

/* ---- a ring that is a picture and bends, as in the bubble that brings Mario back ---- */
uint32_t ring(int x, int y) {
    const double off = (hypot(x - 15.5, y - 15.5) - 9) / 5;
    const int v = std::max(0, (int)lround(230 * (1 - off * off)));
    return argb(v, v, v, v);
}
void ring_alone(const files::Texture& t, float x, float y) {
    flat(), texture(t, 0, GX_CLAMP);
    GXSetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);
    quad(x, y, 75, 75);
}
void ring_bends(const files::Texture& t, const files::Texture& under, float x, float y, int drawn_map = 2) {
    flat(), texture(under, 0), texture(t, 1, GX_CLAMP), texture(t, drawn_map, GX_CLAMP);
    const float matrix[2][3] = {{0.0625f, 0, 0}, {0, 0.0625f, 0}};
    GXSetNumIndStages(1), GXSetIndTexOrder(GX_INDTEXSTAGE0, GX_TEXCOORD0, GX_TEXMAP1), GXSetIndTexCoordScale(GX_INDTEXSTAGE0, GX_ITS_1, GX_ITS_1);
    GXSetTevIndirect(GX_TEVSTAGE0, 0, 0, 7, GX_ITM_0, 0, 0, 0, 0, 0), GXSetIndTexMtx(GX_ITM_0, matrix, 1);
    GXSetNumTevStages(2), GXSetTevDirect(1), GXSetTevOrder(1, GX_TEXCOORD0, drawn_map, GX_COLOR_NULL), GXSetTevOp(1, GX_MODULATE);
    GXSetTevColorIn(1, GX_CC_ZERO, GX_CC_TEXC, GX_CC_CPREV, GX_CC_ZERO), GXSetTevAlphaIn(1, GX_CA_ZERO, GX_CA_TEXA, GX_CA_APREV, GX_CA_ZERO);
    GXSetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_ONE, GX_LO_CLEAR), GXSetAlphaCompare(GX_GREATER, 41, GX_AOP_AND, GX_ALWAYS, 0);
    quad(x, y, 75, 75);
    GXSetNumIndStages(0), GXSetTevDirect(GX_TEVSTAGE0);
}
void both() {
    const unsigned noted = gx::gx_note_count("ind_shared"), full = gx::gx_note_count("ind_full");
    {
        Machine m;
        files::Texture* const under = fresh(m, "under", 64, 64, files::A8R8G8B8, GX_TF_RGBA8, [](int x, int y) { return squares(x, y, 64); });
        files::Texture* rings[8];
        static const int formats[8][2] = {{files::AY8, GX_TF_I8}, {files::AY8, GX_TF_I8}, {files::A8Y8, GX_TF_IA8}, {files::A8Y8, GX_TF_IA8}, {files::A8R8G8B8, GX_TF_RGBA8}, {files::A8R8G8B8, GX_TF_RGBA8}, {files::AY8, GX_TF_I8}, {files::AY8, GX_TF_I8}};
        for (int i = 0; i < 8; i++) rings[i] = fresh(m, "ring", 32, 32, formats[i][0], formats[i][1], ring);
        /* The offsets of the first couldn't be turned back into a picture: only the converter can say it in time */
        twice(m, rings[5], files::A8R8G8B8), twice(m, rings[6], files::AY8), twice(m, rings[7], files::AY8);
        Drawing d(m);                                     /* it reads each texture once, before anything rewrites it */
        for (int again = 0; again < 2; again++)
            for (int i = 0; i < 8; i++) {                 /* every other one bends before it is drawn */
                const float x = (float)i * 79 + 4, y = (float)again * 220 + 10;
                if (i & 1) ring_bends(*rings[i], *under, x, y + 105), ring_alone(*rings[i], x, y);
                else ring_alone(*rings[i], x, y), ring_bends(*rings[i], *under, x, y + 105);
            }
        d.compare("both", 6, 20);
        CHECK(real.most_bend > 5 && gx::gx_note_count("ind_shared") == noted);
    }
    {   /* One map for both in the same draw. Then only the texture changes, and between them map 2, whose number the offsets take, is drawn */
        Machine m;
        files::Texture* const under = fresh(m, "under", 64, 64, files::A8R8G8B8, GX_TF_RGBA8, [](int x, int y) { return squares(x, y, 64); });
        files::Texture* rings[4];
        for (int i = 0; i < 4; i++) {
            const bool gray = i & 1;
            rings[i] = fresh(m, "ring", 32, 32, gray ? files::AY8 : files::A8R8G8B8, gray ? GX_TF_I8 : GX_TF_RGBA8, [&](int x, int y) {
                return gray ? ring(x, y + i * 2) : (ring(x, y) & 0xFF000000) | (offsets(x, y, 32) & 0xFFFFFF);
            });
            if (i < 3) twice(m, rings[i], gray ? files::AY8 : files::A8R8G8B8);
        }
        Drawing d(m);
        for (int again = 0; again < 2; again++)
            for (int i = 0; i < 4; i++) {
                const float x = (float)i * 155 + 5, y = (float)again * 180 + 10;
                ring_bends(*rings[i], *under, x, y, 1);
                GXSetNumIndStages(1), GXSetTevIndirect(GX_TEVSTAGE0, 0, 0, 7, GX_ITM_0, 0, 0, 0, 0, 0);
                texture(*rings[(i + 1) % 4], 1, GX_CLAMP), quad(x + 77, y, 75, 75);
                GXSetNumIndStages(0), GXSetTevDirect(GX_TEVSTAGE0);
                texture(*rings[i], 2, GX_CLAMP), GXSetTevOrder(1, GX_TEXCOORD0, 2, GX_COLOR_NULL), quad(x, y + 80, 75, 75);
            }
        d.compare("one map for both", 6, 20);
        CHECK(real.most_bend > 5 && gx::gx_note_count("ind_shared") == noted);
    }
    {   /* The room is as large as 64 of these rings. Freed ones leave theirs to the next, and one more than fits is said and drawn wrong */
        Machine m;
        files::Texture* const under = fresh(m, "under", 64, 64, files::A8R8G8B8, GX_TF_RGBA8, [](int x, int y) { return squares(x, y, 64); });
        std::vector<const files::Texture*> some;
        for (int i = 0; i < 63; i++) some.push_back(fresh(m, "ring", 32, 32, files::AY8, GX_TF_I8, ring));
        m.clear();
        const auto draw = [&] { for (const files::Texture* t : some) ring_alone(*t, 20, 20), ring_bends(*t, *under, 170, 20); };
        draw(), m.done();
        CHECK(gx::gx_note_count("ind_shared") == noted);
        for (size_t i = 0; i < some.size(); i += 3) {
            uint32_t fence;
            const uint32_t gpu = some[i]->record.rt_gpu_address;
            CHECK(gx::gx_let_go((const void*)(uintptr_t)gpu, some[i]->record.pixel_size, gpu, &fence) != gx::LET_GO_BUSY);
            some[i] = fresh(m, "ring", 32, 32, files::AY8, GX_TF_I8, ring);
        }
        draw(), m.done();
        CHECK(gx::gx_note_count("ind_shared") == noted && gx::gx_note_count("ind_full") == full);
        chip::bends_used = 1024;
    }
    {
        Machine m;
        files::Texture* const under = fresh(m, "under", 64, 64, files::A8R8G8B8, GX_TF_RGBA8, [](int x, int y) { return squares(x, y, 64); });
        for (int i = 0; i < 2; i++) {
            const files::Texture* const t = fresh(m, "ring", 32, 32, files::AY8, GX_TF_I8, ring);
            m.clear();
            for (int again = 0; again < 2; again++) ring_alone(*t, 20, 20), ring_bends(*t, *under, 170, 20);
            m.done();
            CHECK((gx::gx_note_count("ind_shared") > noted) == (i == 1));
        }
        chip::bends_used = sizeof chip::bends;
    }
}

/* ---- anything the registers can say, of what the game uses ---- */
void random() {
    std::mt19937 rng(seed);
    const auto r = [&](int n) { return (int)(rng() % (unsigned)n); };
    const auto f = [&](double lo, double hi) { return (float)(lo + (hi - lo) * (rng() % 10000) / 10000); };
    std::map<std::string, uint32_t> before;
    for (const char* name : {"ind_kind", "ind_format", "ind_not_marked", "ind_shared", "ind_full", "tev_fallback"}) before[name] = gx::gx_note_count(name);
    for (int done = 0; done < random_states;) {
        Machine m;
        Drawing d(m);
        flat();
        for (int n = 0; n < 12; n++, done++) {
            const int size = 16 << r(3), under_size = 64 << r(2);
            static const int formats[4][2] = {{files::A8Y8, GX_TF_IA8}, {files::A8Y8, GX_TF_IA8}, {files::AY8, GX_TF_I8}, {files::A8R8G8B8, GX_TF_RGBA8}};
            const int* const kind = formats[r(4)];
            const files::Texture* const map = fresh(m, "map", size, size, kind[0], kind[1], [&](int x, int y) { return offsets(x, y, size); });
            const files::Texture* const under[2] = {fresh(m, "under", under_size, under_size, files::A8R8G8B8, GX_TF_RGBA8, [&](int x, int y) { return squares(x, y, under_size * 2); }), m.art.waves};
            texture(*under[0], 0), texture(*map, 1), texture(*under[1], 2);

            const int unused = kind[0] == files::A8R8G8B8 ? r(3) : 3, stages = 1 + r(3), scale = r(3);
            const bool plain = r(3) == 0;                       /* a stage between that isn't bent */
            GXSetNumTevStages((u8)stages);
            GXSetNumTexGens(2);
            GXSetTexCoordGen2(GX_TEXCOORD1, GX_TG_MTX2x4, GX_TG_TEX0, GX_TEXMTX0, 0, GX_PTIDENTITY);
            const float turn[2][4] = {{f(0.5, 2), f(-1, 1), 0, f(-1, 1)}, {f(-1, 1), f(0.5, 2), 0, f(-1, 1)}};
            GXLoadTexMtxImm(turn, GX_TEXMTX0, GX_MTX2x4);
            GXSetNumIndStages(1), GXSetIndTexOrder(0, r(2) ? GX_TEXCOORD0 : GX_TEXCOORD1, GX_TEXMAP1), GXSetIndTexCoordScale(0, scale, r(2) ? scale : 0);
            for (int i = 0; i < stages; i++) {
                const int id = GX_ITM_0 + r(3);
                float x[2][3];
                for (auto& row : x) for (int k = 0; k < 3; k++) row[k] = k == unused ? 0 : f(-0.25, 0.25);
                GXSetTevOrder(i, r(2) ? GX_TEXCOORD0 : GX_TEXCOORD1, i == 1 ? 2 : GX_TEXMAP0, GX_COLOR_NULL);
                GXSetTevOp(i, i ? GX_MODULATE : GX_REPLACE);
                if (i) GXSetTevColorIn(i, GX_CC_ZERO, GX_CC_TEXC, GX_CC_CPREV, GX_CC_ZERO), GXSetTevColorOp(i, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_2, 1, GX_TEVPREV);
                if (i == 1 && plain) { GXSetTevDirect(i); continue; }
                const int wrap = r(8) ? 0 : 6, bias = r(3) ? 7 : r(8);
                GXSetTevIndirect(i, 0, 0, bias, id, wrap, wrap, 0, 0, 0);
                if (i == 0) for (int k = 0; k < 3; k++) GXSetIndTexMtx(GX_ITM_0 + k, x, (s8)(r(3) - 3));
            }
            quad((float)(n % 4) * 150 + 20, (float)(n / 4) * 150 + 5, 140, 140, f(0.5, 2), f(0.5, 2));
        }
        GXSetNumIndStages(0);
        d.compare("random" + std::to_string(done / 12), 9, 60);
    }
    for (const auto& [name, count] : before)
        if (gx::gx_note_count(name.c_str()) != count) rec::fail(("the layer left something out: " + name).c_str());
}

/* ---- what bends or mirrors the picture so far ---- */
constexpr unsigned kChanges = 0x4020000 | 0x200;      /* DisplayListMaker's, for "IndDummy" and matrices that depend on the camera */
/* What is seen through the haze or in the mirror */
Model scenery(Machine& m) {
    Model t;
    t.joints = {{"root", -1, {}, {0, 1, 2}}};
    t.textures = {fresh(m, "checks", 64, 64, files::A8R8G8B8, GX_TF_RGBA8, [](int x, int y) { return squares(x, y, 64); }), m.art.waves};
    t.materials = {material("Wall", 0), material("Ball", 1), material("Ball2", 1)};
    t.shapes = {card(500, 380, 0), ball(70, 24, 16, 0), ball(40, 24, 16, 0)};
    for (auto& v : t.shapes[0].v) v.p[2] -= 300;
    for (auto& v : t.shapes[1].v) v.p[0] -= 120, v.p[1] += 90;
    for (auto& v : t.shapes[2].v) v.p[0] += 130, v.p[1] += 60, v.p[2] += 80;
    return t;
}
/* The camera's matrix: what the machine gives to GX */
void projection(bool wide) {
    const reference3d::Screen s;
    const float n = (float)s.near, f = (float)s.far;
    const float p[4][4] = {{(float)(1 / s.wide) * (wide ? 0.75f : 1), 0, 0, 0}, {0, (float)(1 / s.tall), 0, 0}, {0, 0, -n / (f - n), -f * n / (f - n)}, {0, 0, -1, 0}};
    GXSetProjection(p, GX_PERSPECTIVE), g_projection(p);
}

/* Below the camera, cut into n parts along its length */
Shape ground(float w, float d, int n) {
    Shape s = card(w, d, 0);
    const std::vector<Vertex> c = s.v;
    Batch b = s.batches[0];
    b.index.clear(), s.v.clear();
    for (int i = 0; i <= n; i++)
        for (int k = 0; k < 2; k++) {
            const float t = (float)i / (float)n;
            Vertex v = c[(size_t)k];
            v.p = {{c[(size_t)k].p[0], -100, 2 * d * t - d}}, v.n = {{0, 1, 0}}, v.u = (float)k, v.v = t * 4;
            if (i) for (int at : {-2, -1, 0, -1, 1, 0}) if (!k) b.index.push_back((uint16_t)(i * 2 + at));
            s.v.push_back(v);
        }
    s.batches = {b};
    return s;
}
/* A board or a ball that shows the screen's copy where it stands, bent by a map that moves: HeatHazeEffect's ShimmerBoard, and what
 * most things with "IndDummy" are */
void haze() {
    /* First as every build is until a console has drawn into a swizzled surface: the copy stays linear, and a bend is cut at 8 pixels, the
     * end of the chip's matrix. Nothing it refuses is sent, the log says that it is cut, and the picture is NOT GX's */
    for (int way = 0; way < 3; way++)
    for (int kind = 0; kind < 6; kind++) {                /* a board, one that leans, a ball, the board at 16:9, a floor that goes on behind the camera */
        const bool cut = way == 0, soft = way == 2;
        nv2a::bend_copy = cut ? nv2a::BEND_LINEAR : nv2a::BEND_565;
        const unsigned noted = gx::gx_note_count("ind_far");
        Machine m;
        Model behind = scenery(m), front;
        front.joints = {{"root", -1, {}, {0}}};
        front.textures = {fresh(m, "IndDummy", 8, 8, files::A8R8G8B8, GX_TF_RGBA8, [](int, int) { return 0xFFFF00FFu; }),
                          fresh(m, "haze", 32, 32, files::A8Y8, GX_TF_IA8, [](int x, int y) { return offsets(x, y, 32); })};
        front.materials = {material("Haze", 0)};
        Material& x = front.materials[0];
        x.vertex_color = false, x.source = 0, x.mapping = 0x80 | 9, x.projected = true, x.second = 1, x.bend = {{0.1f, 0.03f, 0, -0.03f, 0.1f, 0}}, x.bend_power = 1;
        front.shapes = {kind == 5 ? ground(400, 1000, 10) : kind == 4 ? ground(400, 1000, 1) : kind == 2 ? ball(120, 32, 24, 0) : card(260, 200, 0)};
        Actor b(m, behind), f(m, front, kChanges);
        g_screen(f.data, "IndDummy");
        void* const setter = g_setter(f.made, 0);
        m.camera({{{1, 1, 1}}, {{0, 0, 0}}, {{0, 0, -400}}}), projection(kind == 3);
        Drawing d(m);
        b.place({{{1, 1, 1}}, {{0, 0, 0}}, {{0, 0, 0}}}), b.step(), b.look(), b.draw();
        m.done(), real.take(m.screen, m.c.back, soft);
        g_capture();
        f.place({{{1, 1, 1}}, {{0, kind == 1 ? 9000 : 0, 0}}, {{0, 0, 150}}}), f.step(), g_update(setter), f.look(), f.draw();
        const char* const names[] = {"haze_board", "haze_leaning", "haze_ball", "haze_wide", "haze_floor", "haze_floor_cut"};
        /* our copy has 512 columns for GX's 640: the edges in it are softer, and nothing else is different */
        d.compare(std::string(names[kind]) + (cut ? ", cut at 8 pixels" : soft ? ", both soft" : ""), 8, cut || kind == 4 ? 1000000 : soft ? 400 : (int)real.drawn / 150);
        CHECK(real.most_bend > 5);
        CHECK((gx::gx_note_count("ind_far") > noted) == (cut && real.most_bend > 8));
        nv2a::bend_copy = nv2a::BEND_565;
    }
}

/* GameScene::drawMirror and what follows: things seen from below the mirror, a copy, the screen as good as new, and the picture with
 * the mirror's surface in it */
void mirror() {
    for (int wide = 0; wide < 2; wide++) {
        Machine m;
        Model things = scenery(m), surface;
        things.shapes.erase(things.shapes.begin()), things.materials.erase(things.materials.begin()), things.joints[0].shapes = {0, 1};      /* the balls */
        for (Material& x : things.materials) x.registers = true, x.texture = 0;
        surface.joints = {{"root", -1, {}, {0}}};
        surface.textures = {fresh(m, "MirrorTex", 8, 8, files::A8R8G8B8, GX_TF_RGBA8, [](int, int) { return 0xFFFF00FFu; })};
        surface.materials = {material("Mirror", 0)};
        Material& x = surface.materials[0];
        x.vertex_color = false, x.source = 0, x.mapping = 0x80 | 8, x.projected = true;
        surface.shapes = {ground(300, 400, 8)};
        Actor t(m, things, 0), s(m, surface, kChanges);
        g_screen(s.data, "MirrorTex");
        void* const setter = g_setter(s.made, 1);
        const Pose camera = {{{1, 1, 1}}, {{2500, 1500, 0}}, {{0, -20, -500}}};
        m.camera(camera), projection(wide);
        t.place({{{1, 1, 1}}, {{0, 0, 0}}, {{0, 0, 0}}}), t.step(), s.place({{{1, 1, 1}}, {{0, 0, 0}}, {{0, 0, 0}}}), s.step();
        float view[3][4], normal[3], position[3], own[3][4];
        g_mirror(s.data, view, normal, position);
        CHECK(normal[1] == 1 && !normal[0] && !normal[2] && position[1] == -100);
        Drawing d(m);
        real.on = false;
        b_view(view), projection(wide), t.look(), t.draw();
        m.done(), real.take(m.screen, m.c.back);
        g_capture();
        g_mirror_end();
        m.done();
        uint32_t depth;
        memcpy(&depth, &m.screen.depth[(100 * 640 + 100) * 4], 4);
        CHECK(depth >> 8 == 0xFFFFFF);
        const picture::Rgba8 corner = m.screen.look(m.c.back, 3, 20);
        CHECK(corner.r == 0 && corner.g == 0 && corner.b == 255);
        matrix(camera).floats(own), b_view(own), projection(wide);
        real.on = true, real.clear({{0, 0, 255, 255}});
        for (int y = 0; y < 480; y++) if (y < 12 || y >= 468) for (int i = 0; i < 640; i++) real.color[(size_t)(y * 640 + i)] = {{0x20, 0x30, 0x48, 255}};
        g_update(setter), t.look(), t.draw(), s.look(), s.draw();
        d.compare(wide ? "mirror_wide" : "mirror", 6, 1200, 8);
        /* A ball's middle, mirrored by hand: what the camera sees there is the ball */
        const std::array<double, 3> at = {{-120, -100 - (90 + 100), 0}};
        double eye[3];
        for (int k = 0; k < 3; k++) eye[k] = own[k][0] * at[0] + own[k][1] * at[1] + own[k][2] * at[2] + own[k][3];
        const reference3d::Screen r;
        const int px = (int)(320 + 320 * eye[0] / -eye[2] / r.wide * (wide ? 0.75 : 1)), py = (int)(12 + 228 - 228 * eye[1] / -eye[2] / r.tall);
        const picture::Rgba8 seen = m.screen.look(m.c.back, px, py), beside = m.screen.look(m.c.back, px, std::min(470, py + 90));
        printf("  the ball's image at %d, %d: %d %d %d, below it %d %d %d\n", px, py, seen.r, seen.g, seen.b, beside.r, beside.g, beside.b);
        CHECK(abs(seen.g - beside.g) > 20 && beside.b > beside.g);
    }
}

/* ---- textures that the CPU writes ---- */
void texels() {
    Machine m;
    std::mt19937 rng(seed);
    /* a second copy of a converted one, for a texture that bends itself */
    const GxbTexture& whole = m.art.waves->record;
    CHECK(gxb_texels_copy_bytes(&whole) == whole.pixel_size + GXB_TEXELS_ROOM && !gxb_texels_copy_bytes(nullptr));
    const GxbTexture* const again = (const GxbTexture*)take(gxb_texels_copy_bytes(&whole), 32);
    gxb_texels_copy(const_cast<GxbTexture*>(again), &whole);
    CHECK(again->rt_gpu_address % 128 == 0 && again->rt_gpu_address != whole.rt_gpu_address && again->nv_format == whole.nv_format);
    CHECK(!memcmp(gxb_gpu_cached(again->rt_gpu_address), gxb_gpu_cached(whole.rt_gpu_address), whole.pixel_size));
    for (int turn = 0; turn < 60; turn++) {
        const unsigned w = 8u << rng() % 6, h = 4u << rng() % 7, bytes = 1 + rng() % 2, half = bytes == 2 && rng() % 2;
        uint8_t* const p = (uint8_t*)take(w * h * bytes + GXB_TEXELS_ROOM, 32);
        std::vector<uint16_t> rows;                   /* what the picture should be */
        for (unsigned i = 0; i < w * h; i++) rows.push_back((uint16_t)(rng() & (bytes == 1 ? 0xFF : 0xFFFF)));
        const unsigned tile = 8 / bytes;
        if (bytes == 1) {                             /* as the snow does it */
            for (unsigned i = 0; i < w * h; i++) p[i] = (uint8_t)rows[i];
            g_tiled8(p, w, h);
        } else {
            unsigned at = 0;
            for (unsigned ty = 0; ty < h; ty += 4) for (unsigned tx = 0; tx < w; tx += tile)
                for (unsigned y = 0; y < 4; y++) for (unsigned x = 0; x < tile; x++) ((uint16_t*)p)[at++] = rows[(ty + y) * w + tx + x];
            gxb_texels_tiled(p, w, h, GX_TF_IA8, (int)half);
        }
        const GxbTexture* const t = (const GxbTexture*)p;
        CHECK(t->magic == GXB_TEX_MAGIC && t->rt_gpu_address % 128 == 0 && t->width == w && t->height == h);
        CHECK(t->rt_gpu_address + t->pixel_size <= gxb_gpu_address(p) + w * h * bytes + GXB_TEXELS_ROOM);
        const picture::Screen::Unit u = {&m.c, t->rt_gpu_address, t->nv_format, 0x0303, 0, 0, 0, 0};
        for (unsigned y = 0; y < h; y++)
            for (unsigned x = 0; x < w; x++) {
                const picture::Texel got = u.texel(0, (int)x, (int)y);
                const unsigned v = rows[((y + (half ? h / 2 : 0)) % h) * w + (x + (half ? w / 2 : 0)) % w], alpha = bytes == 1 ? v : v >> 8;
                if (lround(got.c[2] * 255) != (long)(v & 255) || lround(got.c[3] * 255) != (long)alpha) rec::fail("a texel is somewhere else", (long)(y * w + x));
            }
    }
}

/* The dots on a wall near Mario, and those of the dark at a game over. The game changes the same texels again and again, so they have to
 * stay as it wrote them, and what the GPU reads has to follow */
void dots() {
    Machine m;
    g_dots();
    const uint8_t* game = nullptr;
    const GxbTexture* record = nullptr;
    wii::Image image;                                 /* what GX makes of the game's texels: two tiles of 8 x 4, alpha and intensity of 4 bits */
    const auto step = [&](int dark, float distance) {
        game = g_dots_step(dark, distance), record = (const GxbTexture*)(game + 64);
        image.w = image.h = 8, image.px.clear();
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++) {
                const int v = game[y / 4 * 32 + y % 4 * 8 + x], grey = (v & 15) * 17;
                for (const int c : {grey, grey, grey, (v >> 4) * 17}) image.px.push_back((uint8_t)c);
            }
        CHECK(record->magic == GXB_TEX_MAGIC && record->rt_gpu_address % 128 == 0 && record->width == 8 && record->height == 8);
        CHECK(record->rt_gpu_address >= gxb_gpu_address(record) + sizeof *record && record->rt_gpu_address + 128 <= gxb_gpu_address(game) + GXB_TEXELS_BESIDE(8, 8));
        const picture::Screen::Unit u = {&m.c, record->rt_gpu_address, record->nv_format, 0x0303, 0, 0, 0, 0};
        for (int i = 0; i < 64; i++) {
            const picture::Texel t = u.texel(0, i % 8, i / 8);
            for (int k = 0; k < 4; k++) if (lround(t.c[k] * 255) != image.px[(size_t)(i * 4 + k)]) rec::fail("a dot isn't GX's", i * 4 + k);
        }
    };
    const auto lit = [&] { return (int)std::count_if(game, game + 64, [](uint8_t v) { return v != 0; }); };
    for (int i = 1; i <= 40; i++) {                   /* two at a time, each in both masks at the latest one step later */
        step(1, 0);
        CHECK(lit() <= i && lit() >= 1);
        for (int k = 0; k < 64; k++) CHECK(game[k] == 0 || game[k] == 0xF0);
    }
    CHECK(lit() > 15);
    for (int i = 0; i < 40; i++) step(0, 1000);       /* far from the wall: they fade out, one level in each step */
    CHECK(lit() == 0);
    for (int i = 0; i < 12; i++) step(0, 700);
    const std::set<uint8_t> levels(game, game + 64);
    printf("  %d dots of 64 in %zu strengths\n", lit(), levels.size());
    CHECK(lit() > 20 && levels.size() > 5);

    const files::Texture* const wall = fresh(m, "wall", 8, 8, files::A8R8G8B8, GX_TF_RGBA8, [](int, int) { return 0xFFC0E090u; });
    const float at[3] = {5, -3, 0}, normal[3] = {0, 0, 1};
    m.camera({{{1, 1, 1}}, {{0, 0, 0}}, {{0, 0, -110}}}), projection(false);
    Drawing d(m);
    real.images[record->rt_gpu_address] = image;
    /* the wall, which the dots are drawn into the back of: only what is behind something is drawn */
    flat(), projection(false);
    const float view[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, -110}};
    GXLoadPosMtxImm(view, GX_PNMTX0), GXSetZMode(1, GX_LEQUAL, 1), texture(*wall, 0);
    quad(-200, -200, 400, 400);
    g_dots_draw(at, normal);
    d.compare("dots", 8, 200);
    int changed = 0;
    for (const wii::Rgba& c : real.color) changed += c[0] < 0xB0;
    printf("  %d pixels of the wall are darker\n", changed);
    CHECK(changed > 5000);
}

/* ---- normal maps ---- */
void normals() {
    Machine m;
    Model model;
    /* bumps, as steep as 60 degrees, in object space: S=A is x, T=B is y, U=G is z, as swapColorGB would leave them */
    files::Texture* const map = fresh(m, "bodyNormal", 64, 64, files::A8R8G8B8, GX_TF_RGBA8, [](int x, int y) {
        const double u = x * 2 * 3.14159265358979 / 32, v = y * 2 * 3.14159265358979 / 32, a = 0.8 * sin(u), b = 0.8 * cos(v), n = sqrt(1 + a * a + b * b);
        return argb((int)lround(128 + 127 * a / n), 0, (int)lround(128 + 127 / n), (int)lround(128 + 127 * b / n));
    });
    model.joints = {{"root", -1, {}, {0}}, {"side", 0, {{{1, 1, 1}}, {{0, 0, 0}}, {{150, 0, 0}}}, {1}}};
    model.materials = {material("NormalCard", 0), material("NormalCard2", 0)};
    for (Material& x : model.materials) x.registers = true, x.second = 1;
    model.shapes = {card(70, 70, 0), ball(60, 24, 16, 1)};
    model.textures = {m.art.waves, map};
    Actor a(m, model);
    const float at[3] = {-70, 0, 0}, turn[3] = {10, 25, 0}, one[3] = {1, 1, 1}, light_a[3] = {500, 400, 700}, light_b[3] = {-600, 200, 300};
    a.place({{{1, 1, 1}}, {{(int)(10 * 65536 / 360.0), (int)(25 * 65536 / 360.0), 0}}, {{-70, 0, 0}}}), a.step(), a.look();
    for (int back = 0; back < 3; back++) {
        void* const object = g_normal(a.made, at, turn, one, light_a, light_b, back);
        Drawing d(m);
        g_normal_draw(object);
        /* The game puts its ramp into tiles wrongly, so it jumps every few texels. A bend that is a hair off can land on the other side */
        d.compare("normals" + std::to_string(back), 8, 200, 12);
    }

    /* Twelve matrices in one batch, where GX has ten: as many pixels in the same places as when J3D draws it */
    std::vector<bool> covered[2];
    Model bent;
    tube(bent, 7, 40, 30, 16, 12);
    bent.materials = {material("NormalTube", 0)};
    bent.materials[0].registers = true, bent.materials[0].second = 1;
    bent.textures = {m.art.waves, map};
    Actor b(m, bent);
    b.place({{{1, 1, 1}}, {{3000, 2000, 4000}}, {{-60, -100, 0}}}), b.step(), b.look();
    const float low[3] = {-60, -100, 0}, angles[3] = {3000 * 360 / 65536.0f, 2000 * 360 / 65536.0f, 4000 * 360 / 65536.0f};
    void* const tubed = g_normal(b.made, low, angles, one, light_a, light_b, 1);
    for (int k = 0; k < 2; k++) {
        m.clear(0xFFFF00FF);
        if (k) g_normal_draw(tubed);
        else b.draw();
        m.done();
        for (int i = 0; i < 640 * 480; i++) {
            const picture::Rgba8 p = m.screen.look(m.c.back, i % 640, i / 640);
            covered[k].push_back(p.r != 255 || p.g || p.b != 255);
        }
    }
    const long total = std::count(covered[0].begin(), covered[0].end(), true);
    long apart = 0;
    for (size_t i = 0; i < covered[0].size(); i++) apart += covered[0][i] != covered[1][i];
    printf("  a tube of 12 matrices: %ld pixels, %ld elsewhere\n", total, apart);
    CHECK(total > 4000 && apart == 0);
}

/* ---- fur ---- */
struct Fur {                                          /* a ball with fur, a bald cap below, and the numbers that CShader works on */
    Model model;
    std::vector<float> position, normals, coordinates;     /* by source position; by vertex, twice */
    std::vector<uint16_t> normal, coordinate;
    std::vector<uint8_t> tiles;
    int places = 0, units = 0;
    void* map = nullptr;

    Fur(Machine& m, bool floats, int uv_frac, int around = 40, int bands = 28) {
        const float r = 100;
        Shape hair = ball(r, around, bands, 0, true), cap;
        for (Vertex& v : hair.v) v.u *= 0.95f;        /* the seam has two coordinates for one position */
        hair.floats = floats, hair.frac = 2, hair.uv_frac = uv_frac;
        places = floats ? 0 : 2, units = uv_frac < 12 ? uv_frac : 0;
        const int row = around + 1;
        const auto place = [&](int x, int y) { return (uint16_t)(y == 0 ? 0 : y == bands ? (bands - 1) * around + 1 : (y - 1) * around + 1 + x % around); };
        for (int y = 0; y <= bands; y++) for (int x = 0; x <= around; x++) hair.source.push_back(place(x, y));
        cap.floats = floats, cap.frac = 2, cap.batches.resize(1), cap.batches[0].palette = {0};
        for (int y = bands - 6; y <= bands; y++)
            for (int x = 0; x <= around; x++) {
                cap.v.push_back(hair.v[(size_t)(y * row + x)]), cap.source.push_back(place(x, y));
                if (y == bands || x == around) continue;
                const int i = (y - bands + 6) * row + x;
                for (int k : {0, 1, row, 1, row + 1, row}) cap.batches[0].index.push_back((uint16_t)(i + k));
            }
        std::vector<uint16_t> all;                    /* the fur has none of the cap's own triangles, but touches its first row */
        for (int y = 0; y < bands - 6; y++) {
            if (y) all.push_back(all.back()), all.push_back((uint16_t)(y * row));
            for (int x = 0; x <= around; x++) all.push_back((uint16_t)(y * row + x)), all.push_back((uint16_t)((y + 1) * row + x));
        }
        hair.batches[0].index = all;
        const size_t kept = (size_t)((bands - 5) * row);
        hair.v.resize(kept), hair.source.resize(kept);

        model.joints = {{"root", -1, {}, {0, 1}}};
        model.materials = {material("AFur", 0), material("Skin", 1)};
        model.shapes = {hair, cap};
        model.textures = {m.art.waves, m.art.bars};

        const size_t count = (size_t)((bands - 1) * around + 2);
        position.assign(count * 3, 0), normal.assign(count, 0xFFFF), coordinate.assign(count, 0xFFFF);
        for (size_t i = 0; i < hair.v.size(); i++) {
            const Vertex& v = hair.v[i];
            /* as the file has them */
            const uint32_t n = packed(v.n);
            for (float x : {(float)((int32_t)(n << 21) >> 21) / 1023, (float)((int32_t)(n << 10) >> 21) / 1023, (float)((int32_t)n >> 22) / 511}) normals.push_back(x);
            for (float x : {v.u, v.v}) coordinates.push_back((float)lround(x * (float)(1 << uv_frac)) / (float)(1 << uv_frac));
            const uint16_t at = hair.source[i];
            memcpy(&position[at * 3u], v.p.data(), 12), normal[at] = coordinate[at] = (uint16_t)i;
        }
        for (size_t i = 0; i < cap.v.size(); i++) {
            memcpy(&position[cap.source[i] * 3u], cap.v[i].p.data(), 12);
            normal[cap.source[i]] = coordinate[cap.source[i]] = 0xFFFF;
        }
        /* long and short, and none at all: that goes under the skin */
        for (int ty = 0; ty < 8; ty++) for (int tx = 0; tx < 4; tx++) for (int y = 0; y < 4; y++) for (int x = 0; x < 8; x++) {
            const int a = tx * 8 + x, b = ty * 4 + y;
            tiles.push_back((uint8_t)(a < 6 && b < 14 ? 0 : 150 + 100 * sin(a * 0.39) * cos(b * 0.2)));
        }
        map = g_texture(nullptr, 32, 32, GX_TF_I8, tiles.data(), 1024);
    }
    std::vector<float> shell(float length) const {
        std::vector<float> out(position.size());
        g_shell((int)normal.size(), position.data(), places, normals.data(), coordinates.data(), units, normal.data(), coordinate.data(), map, length, out.data());
        return out;
    }
};
void fur() {
    const GameFur full = {6, 12, 0.778809f, 60, 0, 255, 0, 80, 0};
    for (const auto& [name, floats, units] : {std::tuple<const char*, bool, int>{"fur", true, 12}, {"fur_s16", false, 8}}) {
        Machine m;
        Fur f(m, floats, units);
        Actor a(m, f.model);
        const Pose pose = {{{1, 1, 1}}, {{2000, 3000, 1000}}, {{0, 20, 0}}};
        const float at[3] = {0, 20, 0}, scale[3] = {1, 1, 1};
        void* const actor = g_actor(a.made, at, scale);
        void* const body = g_texture(&m.art.waves->record, 64, 64, GX_TF_RGBA8, nullptr, sizeof(GxbTexture));
        g_fovy((float)(2 * atan(reference3d::Screen{}.tall) * 180 / 3.14159265358979));
        a.place(pose), a.step(), a.look();
        const uint32_t vp_errors = gx::gx_note_count("vp_error");
        g_fur(actor, 0, &full, body, f.map);
        Drawing d(m);
        /* what one shell is: the picture's positions against CShader's, vertex by vertex */
        double worst = 0;
        std::map<float, std::vector<float>> shells;
        real.shape = [&](const gx::Source& s, std::vector<wii::Vertex>& v) {
            if (!s.shell) return;
            if (!shells.count(s.shell_length)) shells[s.shell_length] = f.shell(s.shell_length);
            const std::vector<float>& want = shells[s.shell_length];
            for (size_t i = 0; i < v.size(); i++) {
                int16_t way[4];
                memcpy(way, m.c.m.fetch(s.shell + (uint32_t)i * 8, 8), 8);
                for (size_t k = 0; k < 3; k++) {
                    const float x = want[f.model.shapes[0].source[i] * 3u + k];
                    worst = std::max(worst, fabs(v[i].pos[k] + way[k] / 32767.0 * (way[3] ? 1.0 : (double)s.shell_length) - (double)x));
                    v[i].pos[k] = (double)x;
                }
            }
        };
        a.draw(), g_fur_draw();
        CHECK(shells.size() == 6);
        printf("  %s: %zu shells, positions off by %.4f units at most\n", name, shells.size(), worst);
        CHECK(worst < (floats ? 0.004 : 0.255));      /* CShader cuts whole numbers down to quarters of a unit */
        d.compare(name, 6, floats ? 40 : 100000, 12);
        CHECK(gx::gx_note_count("vp_error") == vp_errors);
        g_fur_forget();
    }
}

/* Fewer shells further away, against all of them: a machine for each, and the same hairs on it */
void fewer() {
    const GameFur full = {6, 12, 0.778809f, 60, 0, 255, 0, 80, 0};
    for (const float z : {-300.0f, -1200.0f, -2600.0f}) {
        std::vector<uint8_t> seen[2];
        unsigned draws[2] = {};
        for (int all = 0; all < 2; all++) {
            Machine m;
            g_start();
            Fur f(m, true, 12);
            Actor a(m, f.model);
            const float at[3] = {0, 20, z}, scale[3] = {1, 1, 1};
            void* const actor = g_actor(a.made, at, scale);
            void* const body = g_texture(&m.art.waves->record, 64, 64, GX_TF_RGBA8, nullptr, sizeof(GxbTexture));
            g_fovy((float)(2 * atan(reference3d::Screen{}.tall) * 180 / 3.14159265358979));
            a.place({{{1, 1, 1}}, {{2000, 3000, 1000}}, {{0, 20, z}}}), a.step(), a.look();
            void* const ctrl = g_fur(actor, 0, &full, body, f.map);
            if (all) g_fur_near(ctrl);
            m.clear(), a.draw(), m.done();
            const unsigned before = Machine::draws();
            g_fur_draw(), m.done();
            draws[all] = Machine::draws() - before;
            for (int i = 0; i < 640 * 480; i++) {
                const picture::Rgba8 p = m.screen.look(m.c.back, i % 640, i / 640);
                for (uint8_t v : {p.r, p.g, p.b}) seen[all].push_back(v);
            }
            if (!pictures.empty()) m.screen.save(m.c.back, pictures + "/fewer" + std::to_string((int)-z) + (all ? "_all.ppm" : ".ppm"));
            g_fur_forget();
        }
        double sum = 0, bright = 0;
        int count = 0, worst = 0;
        for (size_t i = 0; i < seen[0].size(); i += 3) {
            if (seen[1][i] == 0x20 && seen[1][i + 1] == 0x30 && seen[1][i + 2] == 0x48) continue;
            count++;
            for (size_t k = 0; k < 3; k++) {
                const int off = seen[0][i + k] - seen[1][i + k];
                sum += abs(off) / 3.0, bright += off / 3.0, worst = std::max(worst, abs(off));
            }
        }
        printf("  %.0f units away: %u shells of %u on %d pixels; %.1f of 255 off on average, %.1f brighter, %d at most\n", 400.0 - (double)z, draws[0], draws[1], count,
               sum / count, bright / count, worst);
        CHECK(draws[1] == 6 && draws[0] >= 2 && draws[0] <= 6);
        CHECK(sum / count < 12 && fabs(bright / count) < 6);
    }
}

/* ---- what it costs ---- */
/* A guess, as tests/fx/scene.h makes it: four pixels a clock with up to two textures, half that with more, at 233 MHz; or the
 * bytes moved at 3.2 GB/s, if that is longer; and 20 us around each change of target. Only a console can say what is true. */
struct Meter {
    Machine& m;
    uint64_t passes = 0, pixels = 0, written = 0, targets = 0, bytes = 0;
    double ms = 0;
    uint32_t target = 0;
    explicit Meter(Machine& machine) : m(machine) {
        const auto draw = m.c.m.on_draw;
        const auto quad = m.c.on_immediate;
        m.c.m.on_draw = [this, draw](const rec::Nv& nv, const rec::DrawCall& d) { count(nv, [&] { draw(nv, d); }); };
        m.c.on_immediate = [this, quad](chip::Chip& k) { count(k.m.nv, [&] { quad(k); }); };
    }
    template <class F> void count(const rec::Nv& nv, F draw) {
        const uint64_t before = m.screen.pixels, wrote = m.screen.written, read = m.screen.reads;
        draw();
        const auto opt = [&](uint32_t at) { return nv.set[at / 4] ? nv.reg[at / 4] : 0; };
        const uint32_t kind = m.c.reg(0x0208) & 15, size = kind == 8 ? 4 : kind == 9 ? 1 : 2;
        const uint64_t p = m.screen.pixels - before, w = m.screen.written - wrote, r = m.screen.reads - read;
        uint64_t moved = w * size * (opt(0x0304) ? 2 : 1) + (opt(0x030C) ? p * 4 : 0) + (opt(0x030C) && opt(0x035C) ? w * 4 : 0);
        for (uint32_t u = 0; u < 4 && p; u++) {
            const uint32_t mode = nv.at(0x1E70) >> u * 5 & 31, f = opt(0x1B04 + u * 64) >> 8 & 0xFF;
            if (!mode || mode == 0x11 || !(opt(0x1B0C + u * 64) >> 30 & 1)) continue;      /* a dot product alone reads nothing */
            moved += f == 0x0C ? p / 2 : p * (f == 0x1B || f == 1 || f == 0x0F ? 1 : f == 0x12 || f == 6 ? 4 : 2);
        }
        passes++, pixels += p, written += w, bytes += moved;
        double took = std::max((double)p / (r > p * 2 ? 2 : 4) / 233e3, (double)moved / 3.2e6);
        const uint32_t to = m.c.reg(0x0210);
        if (target && to != target) targets++, took += 0.02;
        target = to, ms += took;
    }
    double of(const char* what, const std::function<void()>& f) {
        m.done();
        const Meter was = *this;
        const uint32_t words = m.c.put;
        f(), m.done();
        const double t = ms - was.ms;
        printf("  %-44s %3llu passes %7llu pixels, %7llu written, %8llu bytes, %llu changes of target: %5.2f ms; %5u bytes of commands\n", what, (unsigned long long)(passes - was.passes),
               (unsigned long long)(pixels - was.pixels), (unsigned long long)(written - was.written), (unsigned long long)(bytes - was.bytes), (unsigned long long)(targets - was.targets), t,
               (m.c.put - words) * (m.c.put >= words ? 1u : 0u));
        return t;
    }
};

void cost() {
    {   /* fur: the same ball from far to near, with the layers it asks for and with those it gets */
        const GameFur body = {12, 12, 0.778809f, 60, 0, 255, 0, 80, 0};
        for (const float z : {-1200.0f, -300.0f, 100.0f, 250.0f}) {
            Machine m;
            g_start();
            Fur f(m, true, 12);
            Actor a(m, f.model);
            const float at[3] = {0, 20, z}, scale[3] = {1, 1, 1};
            void* const actor = g_actor(a.made, at, scale);
            void* const skin = g_texture(&m.art.waves->record, 64, 64, GX_TF_RGBA8, nullptr, sizeof(GxbTexture));
            g_fovy((float)(2 * atan(reference3d::Screen{}.tall) * 180 / 3.14159265358979));
            a.place({{{1, 1, 1}}, {{2000, 3000, 1000}}, {{0, 20, z}}}), a.step(), a.look();
            Meter meter(m);
            m.clear();
            const double plain = meter.of(("a ball, " + std::to_string((int)(400 - z)) + " away").c_str(), [&] { a.draw(); });
            if (z == -1200) CHECK(meter.of("  fur's manager with no fur in the level", [] { g_fur_draw(); }) == 0);
            g_fur(actor, 0, &body, skin, f.map);
            const double fur = meter.of("  its fur, 12 layers wanted", [] { g_fur_draw(); });
            CHECK(fur < 5 && plain < 3);
            g_fur_forget();
        }
    }
    {   /* the screen taken and bent all over, and the mirror's extra picture */
        Machine m;
        Model behind = scenery(m), front;
        front.joints = {{"root", -1, {}, {0}}};
        front.textures = {fresh(m, "IndDummy", 8, 8, files::A8R8G8B8, GX_TF_RGBA8, [](int, int) { return 0xFFFF00FFu; }),
                          fresh(m, "haze", 32, 32, files::A8Y8, GX_TF_IA8, [](int x, int y) { return offsets(x, y, 32); })};
        front.materials = {material("Haze", 0, 4)};
        Material& x = front.materials[0];
        x.vertex_color = false, x.source = 0, x.mapping = 0x80 | 9, x.projected = true, x.second = 1, x.bend = {{0.1f, 0.03f, 0, -0.03f, 0.1f, 0}}, x.bend_power = 1;
        front.shapes = {card(600, 450, 0)};
        Actor b(m, behind), f(m, front, kChanges);
        g_screen(f.data, "IndDummy");
        void* const setter = g_setter(f.made, 0);
        m.camera({{{1, 1, 1}}, {{0, 0, 0}}, {{0, 0, -400}}}), projection(false);
        b.place({{{1, 1, 1}}, {{0, 0, 0}}, {{0, 0, 0}}}), b.step(), b.look();
        f.place({{{1, 1, 1}}, {{0, 0, 0}}, {{0, 0, 150}}}), f.step(), g_update(setter), f.look();
        Meter meter(m);
        m.clear();
        meter.of("things behind it", [&] { b.draw(); });
        const double copy = meter.of("a copy of the screen", [] { g_capture(); });
        const double bent = meter.of("the whole screen bent", [&] { f.draw(); });
        CHECK(copy < 1.5 && bent < 2.5);
        meter.of("a mirror: the screen as good as new", [] { g_mirror_end(); });
        printf("  the pool: %u bytes at most\n", (unsigned)nv2a::most.copies_bytes);
    }
    {   /* a normal map next to the same surface without one */
        Machine m;
        Model model;
        model.joints = {{"root", -1, {}, {0}}};
        model.materials = {material("NormalBall", 0)};
        model.materials[0].registers = true, model.materials[0].second = 1;
        model.shapes = {ball(150, 32, 24, 0)};
        model.textures = {m.art.waves, fresh(m, "bodyNormal", 64, 64, files::A8R8G8B8, GX_TF_RGBA8, [](int, int) { return argb(128, 0, 255, 128); })};
        Actor a(m, model);
        const float at[3] = {0, 0, 0}, one[3] = {1, 1, 1}, none[3] = {0, 0, 0}, light_a[3] = {500, 400, 700}, light_b[3] = {-600, 200, 300};
        a.place({{{1, 1, 1}}, {{0, 0, 0}}, {{0, 0, 0}}}), a.step(), a.look();
        void* const object = g_normal(a.made, at, none, one, light_a, light_b, 1);
        Meter meter(m);
        m.clear();
        meter.of("a ball", [&] { a.draw(); });
        meter.of("the same with a normal map", [&] { g_normal_draw(object); });
    }
}

struct Test { const char* name; void (*f)(); };
const Test kTests[] = {{"formats", formats}, {"shared", shared}, {"one way", one_way}, {"both", both}, {"random", random}, {"haze", haze}, {"mirror", mirror}, {"texels", texels}, {"dots", dots}, {"normals", normals}, {"fur", fur}, {"fewer", fewer}, {"cost", cost}};
}  /* namespace */

int main(int argc, char** argv) {
    std::vector<std::string> only;
    setvbuf(stdout, nullptr, _IOLBF, 0);
    b_stop = stop;
    nv2a::bend_copy = nv2a::BEND_565;                     /* what builds have. haze() has the other too */
    start_memory();
    g_start();
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--seed" && i + 1 < argc) seed = (uint32_t)atoi(argv[++i]);
        else if (a == "--random" && i + 1 < argc) random_states = atoi(argv[++i]);
        else if (a == "--pictures" && i + 1 < argc) pictures = argv[++i];
        else only.push_back(a);
    }
    for (const auto& t : kTests) {
        bool run = only.empty() && strcmp(t.name, "cost");
        for (const auto& o : only) run |= o == t.name;
        if (!run) continue;
        printf("%s\n", t.name);
        t.f();
    }
    printf("all passed\n");
    return 0;
}
