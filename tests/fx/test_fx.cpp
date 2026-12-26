/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What the tests share, and main(). run.py builds and runs this. */
#include "scene.h"

extern "C" void gxb_log_stub(const char* text) { printf("without a driver: %s\n", text); }
struct GxbMesh;
namespace gxb { namespace model { void draw(const GxbMesh*, unsigned, unsigned, unsigned) {} } }       /* no meshes here */

namespace fx {

void camera(bool wide) {
    const double aspect = wide ? 16.0 / 9 : 4.0 / 3, n = NEAR_Z, f = FAR_Z;
    const f32 p[4][4] = {{(f32)(1 / (kTan * aspect)), 0, 0, 0}, {0, (f32)(1 / kTan), 0, 0}, {0, 0, (f32)(-n / (f - n)), (f32)(-n * f / (f - n))}, {0, 0, -1, 0}};
    static const f32 view[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    GXSetProjection(p, GX_PERSPECTIVE);
    GXSetViewport(0, 0, W, H, 0, 1), GXSetScissor(0, 0, W, H);
    GXLoadPosMtxImm(view, GX_PNMTX0), GXSetCurrentMtx(GX_PNMTX0);
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT), GXSetVtxDesc(GX_VA_CLR0, GX_DIRECT);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
    GXSetNumTevStages(1), GXSetNumTexGens(0), GXSetNumChans(1), GXSetNumIndStages(0);
    GXSetTevDirect(GX_TEVSTAGE0);
    GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR0A0);
    GXSetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
    GXSetTevSwapMode(GX_TEVSTAGE0, GX_TEV_SWAP0, GX_TEV_SWAP0);
    GXSetChanCtrl(GX_COLOR0A0, GX_FALSE, GX_SRC_REG, GX_SRC_VTX, 0, GX_DF_NONE, GX_AF_NONE);
    GXSetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_COPY);
    GXSetAlphaCompare(GX_ALWAYS, 0, GX_AOP_AND, GX_ALWAYS, 0);
    GXSetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE), GXSetZCompLoc(GX_TRUE);
    GXSetColorUpdate(GX_TRUE), GXSetAlphaUpdate(GX_TRUE), GXSetDstAlpha(GX_FALSE, 0);
    GXSetCullMode(GX_CULL_NONE);
    GXSetFog(GX_FOG_NONE, 0, 1, 1, 100, GXColor{0, 0, 0, 0});
}
void vertex(V3 p, uint32_t c) { GXPosition3f32((f32)p.x, (f32)p.y, (f32)p.z), GXColor4u8((u8)(c >> 24), (u8)(c >> 16), (u8)(c >> 8), (u8)c); }
void plain_quad(V3 a, V3 b, V3 c, V3 d, uint32_t rgba) {
    GXBegin(GX_QUADS, GX_VTXFMT0, 4);
    vertex(a, rgba), vertex(b, rgba), vertex(c, rgba), vertex(d, rgba);
}

void same(const Image& got, const Image& want, double most, double mean, const char* what, int apart) {
    CHECK(got.w == want.w && got.h == want.h);
    double worst = 0, sum = 0;
    int bad = 0, bx = 0, by = 0;
    for (int y = 0; y < got.h; y++)
        for (int x = 0; x < got.w; x++) {
            double d = 0;
            for (int i = 0; i < 3; i++) d = std::max(d, std::fabs(got(x, y).v[i] - want(x, y).v[i]));
            sum += d, bad += d > most;
            if (d > worst) worst = d, bx = x, by = y;
        }
    sum /= got.w * got.h;
    printf("  %s: %.2f apart on average, %.1f at most (%d, %d), %d pixels by more than %.1f\n", what, sum, worst, bx, by, bad, most);
    if (sum > mean || bad > apart) {
        const Color &g = got(bx, by), &w = want(bx, by);
        printf("  got %.0f %.0f %.0f, want %.0f %.0f %.0f\n", g.v[0], g.v[1], g.v[2], w.v[0], w.v[1], w.v[2]);
        fail(what);
    }
}

} /* namespace fx */

int main(int argc, char** argv) {
    std::vector<FxTest> all;
    for (const FxTest* list : {kPostTests, kShadowTests}) for (; list->name; list++) all.push_back(*list);
    std::vector<std::string> only;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--pictures" && i + 1 < argc) fx::pictures = argv[++i];
        else if (a == "--list") {
            for (const FxTest& t : all) printf("%s\n", t.name);
            return 0;
        } else {
            only.push_back(a);
        }
    }
    for (const std::string& o : only)
        if (std::none_of(all.begin(), all.end(), [&](const FxTest& t) { return o == t.name; })) return printf("no test %s\n", o.c_str()), 1;
    for (const FxTest& t : all) {
        if (!only.empty() && std::find(only.begin(), only.end(), t.name) == only.end()) continue;
        printf("%s\n", t.name);
        fflush(stdout);
        t.f();
    }
    return 0;
}
