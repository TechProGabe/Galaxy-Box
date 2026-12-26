/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * G13: what bends, shines, mirrors or has fur, against wii.h. run.py builds and runs this; tests can be named on the command line. */
#include "../model/machine.h"
#include "wii.h"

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
    struct Kind { const char* name; int format, gx; } const kinds[] = {{"ia8", files::A8Y8, GX_TF_IA8}, {"i8", files::AY8, GX_TF_I8}, {"rgba8", files::A8R8G8B8, GX_TF_RGBA8}, {"linear", files::LIN_A8R8G8B8, GX_TF_RGBA8}};
    files::Texture* const under = fresh(m, "under", 64, 64, files::A8R8G8B8, GX_TF_RGBA8, [](int x, int y) { return squares(x, y, 64); });
    Drawing d(m);
    flat();
    int n = 0;
    for (const Kind& k : kinds) {
        const int size = k.format == files::LIN_A8R8G8B8 ? 48 : 32;
        /* S and T, then T and U: which ones are needed decides how texels of three numbers are kept */
        for (int pair = 0; pair < (k.format == files::AY8 ? 1 : 2); pair++, n++) {
            const files::Texture* const map = fresh(m, k.name, size, size, k.format, k.gx, [&](int x, int y) { return offsets(x, y, size); });
            texture(*under, 0), texture(*map, 1, k.format == files::LIN_A8R8G8B8 ? GX_CLAMP : GX_REPEAT);
            const float s_t[2][3] = {{0.03f, 0.01f, 0}, {-0.02f, 0.04f, 0}}, t_u[2][3] = {{0, 0.03f, 0.01f}, {0, -0.02f, 0.04f}};
            GXSetNumIndStages(1), GXSetIndTexOrder(GX_INDTEXSTAGE0, GX_TEXCOORD0, GX_TEXMAP1), GXSetIndTexCoordScale(GX_INDTEXSTAGE0, GX_ITS_1, GX_ITS_1);
            GXSetTevIndWarp(GX_TEVSTAGE0, GX_INDTEXSTAGE0, 1, 0, GX_ITM_0), GXSetIndTexMtx(GX_ITM_0, pair ? t_u : s_t, 1);
            quad((float)(n % 4) * 150 + 20, (float)(n / 4) * 150 + 20, 140, 140);
        }
    }
    d.compare("formats", 6, 20);
    CHECK(real.most_bend > 5);
}

/* ---- anything the registers can say, of what the game uses ---- */
void random() {
    std::mt19937 rng(seed);
    const auto r = [&](int n) { return (int)(rng() % (unsigned)n); };
    const auto f = [&](double lo, double hi) { return (float)(lo + (hi - lo) * (rng() % 10000) / 10000); };
    std::map<std::string, uint32_t> before;
    for (const char* name : {"ind_kind", "ind_format", "ind_shared", "ind_full", "tev_fallback"}) before[name] = gx::gx_note_count(name);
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

struct Test { const char* name; void (*f)(); };
const Test kTests[] = {{"formats", formats}, {"random", random}};
}  /* namespace */

int main(int argc, char** argv) {
    std::vector<std::string> only;
    setvbuf(stdout, nullptr, _IOLBF, 0);
    b_stop = stop;
    start_memory();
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
