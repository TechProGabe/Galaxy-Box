/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * GXInit, copies out of the frame buffer, waiting for the GPU, and the calls about a FIFO that isn't there. */
#include "gx_calls.h"
#include "gxb/gpu.h"
#include "hw.h"

using namespace gxb::gx;

namespace {

struct Rect { uint16_t x, y, w, h; };
struct {
    Rect disp, tex;
    uint16_t disp_w, disp_h, tex_w, tex_h;
    uint8_t tex_format, tex_half, gamma;
    uint32_t clear_color, clear_z;
} frame;

/* ---- fences the game waits for ---- */

enum { DONE = 0x10000, WAITS = 32 };
struct Wait { uint32_t fence, token; };
Wait waits[WAITS];
/* Written by the drawing thread and by whoever polls, one each, so they need no lock */
volatile uint8_t wait_put, wait_get;
volatile uint8_t polling;
GXDrawSyncCallback sync_callback;
GXDrawDoneCallback done_callback;
uint32_t done_fence;
/* The last count that was asked for, that done_fence comes after, and that the GPU is known to have passed */
uint32_t counts_asked, counts_marked, counts_passed;

uint32_t fence_now() {
    draw_flush();
    return hw.drv ? draw_fence() : 0;
}
void wait_for(uint32_t f) {
    if (!hw.drv || hw.drv->passed(f)) return;
    hw.inside = true;
    hw.drv->wait(f);
    hw.inside = false;
}
void add_wait(uint32_t token) {
    const uint8_t next = (uint8_t)((wait_put + 1) % WAITS);
    if (next == wait_get) {
        note(N_sync_full, token);
        wait_for(waits[wait_get].fence);
        gx_poll();
        if (next == wait_get) return;     /* somebody else is polling right now */
    }
    waits[wait_put] = Wait{fence_now(), token};
    __asm__ volatile("" ::: "memory");    /* the entry before the index that shows it */
    wait_put = next;
}

/* target pixels of a source rectangle */
Copy source(const Rect& r, uint32_t tex_w, uint32_t tex_h) {
    const Target& t = hw.target;
    const auto at = [](float v, int limit) { return v <= 0 ? 0 : v >= (float)limit ? limit : (int)(v + 0.5f); };
    const int l = at(t.x + r.x * t.sx, t.width), right = at(t.x + (float)(r.x + r.w) * t.sx, t.width);
    const int top = at(t.y + r.y * t.sy, t.height), bottom = at(t.y + (float)(r.y + r.h) * t.sy, t.height);
    Copy c = {};
    c.tex_w = (uint16_t)tex_w, c.tex_h = (uint16_t)tex_h;
    c.full_w = (uint16_t)((float)tex_w * t.sx + 0.5f), c.full_h = (uint16_t)((float)tex_h * t.sy + 0.5f);
    c.x = (uint16_t)l, c.y = (uint16_t)top, c.w = (uint16_t)(right - l), c.h = (uint16_t)(bottom - top);
    return c;
}
void ask_again() {
    hw.tex_dirty |= hw.tex_asked;
    if (hw.tex_asked) hw.dirty |= D_TEX;
}
void forget_texels(const void* dest) {
    /* A copy never reaches the game's memory. What was there before must not pass for a converted texture */
    uint32_t* const magic = (uint32_t*)const_cast<void*>(dest);
    if (!((uintptr_t)magic & 3) && *magic == GXB_TEX_MAGIC) *magic = 0;
    /* whoever reads this texture has to ask for it again */
    for (unsigned m = 0; m < 8; m++)
        if (hw.image[m] == dest) hw.tex_dirty |= (uint8_t)(1u << m), hw.dirty |= D_TEX;
}
void copy(const Copy& c, bool clear) {
    draw_flush();
    if (!hw.drv) return note(N_no_driver);
    hw.inside = true;                     /* the one that shows the picture waits */
    if (hw.drv->copy) hw.drv->copy(c);
    hw.inside = false;
    if (c.display) draw_shown();
    if (clear) draw_clear(c, frame.clear_color, frame.clear_z);
    /* The driver's textures move when a copy needs room, and asking for one is what keeps it: so once a frame at least */
    ask_again();
    if (c.display) return;
    forget_texels(c.dest);
}

uint32_t xfb_lines(uint32_t height, uint32_t scale) {      /* scale: 1/256 source lines per line */
    if (!scale) return 1024;
    uint32_t n = (height - 1) * 256 / scale + 1, odd = scale;
    if (scale > 0x80 && scale < 0x100) {
        while (!(odd & 1)) odd >>= 1;
        if (height % odd == 0) n++;
    }
    return n > 1024 ? 1024 : n;
}
uint32_t line_scale(float y) { return (uint32_t)(256.0f / y) & 0x1FF; }

struct __attribute__((may_alias)) Fifo { u8 *base, *top; u32 size, hi, lo; void *read, *write; s32 count; };
GXFifoObj fifo_obj;

void set_defaults(const GXRenderModeObj& mode);

} /* namespace */

namespace gxb {
namespace gx {

void gx_poll() {
    if (__atomic_exchange_n(&polling, 1, __ATOMIC_ACQUIRE)) return;
    while (wait_get != wait_put) {
        const Wait w = waits[wait_get];
        if (hw.drv && !hw.drv->passed(w.fence)) break;
        wait_get = (uint8_t)((wait_get + 1) % WAITS);
        if (w.token == DONE) {
            if (done_callback) done_callback();
        } else if (sync_callback) {
            sync_callback((u16)w.token);
        }
    }
    __atomic_store_n(&polling, 0, __ATOMIC_RELEASE);
}

bool gx_count_begin() {
    if (!hw.drv || !hw.drv->count_begin || rec.on) return false;
    draw_flush();
    hw.drv->count_begin();
    return true;
}
uint32_t gx_count_end() {
    draw_flush();
    if (!++counts_asked) ++counts_asked;
    hw.drv->count_end(counts_asked % kCounts);
    return counts_asked;
}
Counted gx_counted(uint32_t number, uint32_t* pixels) {
    if (!hw.drv || !hw.drv->counted || !number || counts_asked - number >= kCounts) return COUNT_LOST;
    if ((int32_t)(counts_passed - number) < 0) return COUNT_LATER;
    /* The chip writes the count before the fence. Should it ever be seen later than the fence, there is another look in the next step */
    return hw.drv->counted(number % kCounts, pixels) ? COUNT_THERE : COUNT_LATER;
}

void gx_load_slot(unsigned slot, const float pos[3][4], const float nrm[3][3]) {
    if (slot < 10) {
        hw_matrices(slot, pos, nrm);
    } else if (slot < SLOTS) {
        memcpy(hw.extra_pos[slot - 10], pos, 48);
        memcpy(hw.extra_nrm[slot - 10], nrm, 36);
        hw.slot_src[slot] = 0xFF;
    }
}

static uint32_t shell;
static float shell_length;
void gx_set_shell(uint32_t gpu, float length) { shell = gpu, shell_length = length; }

void gx_draw_mesh(const Mesh& m) {
    if (vtx_open()) vtx_abandon();
    sdk_flush();
    if (!draw_ready() || !m.nwords) return;
    /* fur moves the vertices */
    if (m.center && !shell && draw_outside(m.center, m.radius, m.gx_attrs & GXB_GX_PNMTXIDX ? 0 : hw.mtx_index[0] & 63)) {
        gx_stats.culled++;
        return;
    }
    Source s = {};
    s.format = m.layout->nv_format;
    s.offset = m.layout->offset;
    s.stride = m.layout->stride;
    s.attrs = m.gx_attrs;
    s.gpu = m.gpu;
    s.slots = m.slots;
    s.pos_frac = m.layout->pos_frac;
    s.tex_frac = m.layout->tex_frac;
    s.words = m.words;
    s.nwords = m.nwords;
    s.words_gpu = m.words_gpu;
    s.shell = shell, s.shell_length = shell_length;
    draw(s);
}

} /* namespace gx */
} /* namespace gxb */

extern "C" {

GXRenderModeObj GXNtsc480Int = {(decltype(GXRenderModeObj::viTVmode))0, 640, 480, 480, 40, 0, 640, 480,
                                (decltype(GXRenderModeObj::xFBmode))1, 0, 0,
                                {{6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}},
                                {0, 0, 21, 22, 21, 0, 0}};

GXFifoObj* GXInit(void* base, u32 size) {
    hw_reset();
    sdk_reset();
    draw_reset();
    vtx_forget();
    memset(&frame, 0, sizeof frame);
    wait_put = wait_get = 0;              /* fences of a GPU that was started again would never pass */
    if (!hw.memory_set) hw.memory = (uintptr_t)base & ~(uintptr_t)0x1FFFFFFF;
    /* The game's FIFO memory: the chip that read it is gone, so the program caches live there. */
    if (!hw.drv) note(N_no_driver);
    if (!draw_setup((uint8_t*)base, (uint32_t)size)) note(N_fifo_small, (uint32_t)size, kFifoUsed);
    Fifo& f = *(Fifo*)&fifo_obj;
    memset(&fifo_obj, 0, sizeof fifo_obj);
    f.base = (u8*)base;
    f.top = f.base + size - 4;
    f.size = size;
    f.read = f.write = base;
    set_defaults(GXNtsc480Int);
    return &fifo_obj;
}

/* ---- copies ---- */

void GXSetDispCopySrc(u16 x, u16 y, u16 w, u16 h) { frame.disp = Rect{x, y, w, h}; }
void GXSetTexCopySrc(u16 x, u16 y, u16 w, u16 h) { frame.tex = Rect{x, y, w, h}; }
void GXSetDispCopyDst(u16 w, u16 h) { frame.disp_w = w, frame.disp_h = h; }
void GXSetTexCopyDst(u16 w, u16 h, GXTexFmt format, GXBool half) {
    frame.tex_w = w, frame.tex_h = h;
    frame.tex_format = (uint8_t)format;
    frame.tex_half = half != 0;
}
void GXSetDispCopyFrame2Field(GXCopyMode mode) {
    if (mode != GX_COPY_PROGRESSIVE) note(N_field_mode, (uint32_t)mode);
}
void GXSetCopyClamp(GXFBClamp) {}         /* only the copy filter reads past the edge */
u16 GXGetNumXfbLines(u16 height, f32 y) { return (u16)xfb_lines(height, line_scale(y)); }
f32 GXGetYScaleFactor(u16 efb, u16 xfb) {
    uint32_t want = xfb;
    float y = (float)xfb / (float)efb, best;
    uint32_t n = xfb_lines(efb, line_scale(y));
    while (n > xfb) y = (float)--want / (float)efb, n = xfb_lines(efb, line_scale(y));
    best = y;
    while (n < xfb) best = y, y = (float)++want / (float)efb, n = xfb_lines(efb, line_scale(y));
    return best;
}
u32 GXSetDispCopyYScale(f32 y) { return xfb_lines(frame.disp.h, line_scale(y)); }
void GXSetCopyClear(GXColor c, u32 z) {
    frame.clear_color = (uint32_t)c.r << 24 | (uint32_t)c.g << 16 | (uint32_t)c.b << 8 | c.a;
    frame.clear_z = (uint32_t)z & 0xFFFFFF;
}
void GXSetCopyFilter(GXBool, const u8[12][2], GXBool on, const u8 v[7]) {
    /* weights of the lines above and below: a flicker filter for interlaced screens */
    if (on && (v[0] | v[1] | v[5] | v[6]))
        note(N_copy_filter, (uint32_t)v[0] << 24 | (uint32_t)v[1] << 16 | (uint32_t)v[2] << 8 | v[3], (uint32_t)v[4] << 16 | (uint32_t)v[5] << 8 | v[6]);
}
void GXSetDispCopyGamma(GXGamma g) {
    if (g != GX_GM_1_0) note(N_copy_gamma, (uint32_t)g);
    frame.gamma = (uint8_t)g;
}
void GXCopyDisp(void* dest, GXBool clear) {
    Copy c = source(frame.disp, frame.disp_w, frame.disp_h);
    c.dest = dest;
    c.display = 1;
    c.gamma = frame.gamma;
    copy(c, clear);
}
void GXCopyTex(void* dest, GXBool clear) {
    Copy c = source(frame.tex, frame.tex_w, frame.tex_h);
    c.dest = dest;
    c.format = frame.tex_format;
    c.half = frame.tex_half;
    copy(c, clear);
}
void GXClearBoundingBox(void) {}

/* gxb/gpu.h */
void gxb_copy_again(const void* from, void* dest, unsigned width, unsigned height, unsigned format) {
    Copy c = {};
    c.from = from, c.dest = dest;
    c.w = c.tex_w = c.full_w = (uint16_t)width, c.h = c.tex_h = c.full_h = (uint16_t)height;
    c.format = (uint8_t)format;
    copy(c, false);
}
int gxb_copy_held(const void* image) {
    TexQuery q = {};
    q.image = image;
    return hw.drv && hw.drv->texture && hw.drv->texture(q);
}
int gxb_draw_into(void* name, unsigned width, unsigned height, unsigned format) {
    if (!hw.drv || !hw.drv->into) return 0;
    draw_flush();
    Copy c = {};
    c.dest = name;
    c.w = c.tex_w = c.full_w = (uint16_t)width, c.h = c.tex_h = c.full_h = (uint16_t)height;
    c.format = (uint8_t)format;
    if (!hw.drv->into(&c)) return 0;
    forget_texels(name);
    ask_again();
    if (!hw.away) hw.screen = hw.target;
    hw.away = true;
    gx_set_target(Target{0, 0, 1, 1, c.w, c.h, hw.screen.zmax, 0});
    return 1;
}
void gxb_draw_back(void) {
    if (!hw.away) return;
    draw_flush();
    hw.drv->into(nullptr);
    hw.away = false;
    gx_set_target(hw.screen);
}
void gxb_clear_alpha(unsigned char value) {
    if (hw.drv) draw_clear_alpha(value);
}
void gxb_clear_picture(unsigned rgba, unsigned depth) {
    sdk_flush();
    draw_clear(source(Rect{0, 0, 640, 456}, 640, 456), rgba, depth);
}
int gxb_stencil(int use) { return draw_stencil((uint8_t)use); }
void gxb_stencil_clean(void) { draw_stencil_clean(); }
void gxb_copy_bends(const void* image, int yes) {
    if (hw.drv && hw.drv->copy_bends) hw.drv->copy_bends(image, yes);
}
void gxb_copy_done(const void* image) {
    if (!hw.drv || !hw.drv->copy_done) return;
    hw.drv->copy_done(image);
    ask_again();
}

/* ---- waiting ---- */

void GXFlush(void) {
    if (rec.on) return;
    sdk_flush();
    draw_flush();
    if (hw.drv) hw.drv->kick();
}
void GXPixModeSync(void) {}               /* the GPU keeps pixels and state in order itself */
void GXAbortFrame(void) { stub("GXAbortFrame"); }
void GXSetDrawSync(u16 token) { add_wait(token); }
GXDrawSyncCallback GXSetDrawSyncCallback(GXDrawSyncCallback f) {
    const GXDrawSyncCallback old = sync_callback;
    sync_callback = f;
    return old;
}
GXDrawDoneCallback GXSetDrawDoneCallback(GXDrawDoneCallback f) {
    const GXDrawDoneCallback old = done_callback;
    done_callback = f;
    return old;
}
void GXSetDrawDone(void) {
    GXFlush();
    done_fence = fence_now();
    counts_marked = counts_asked;
    add_wait(DONE);
}
void GXWaitDrawDone(void) {
    wait_for(done_fence);
    counts_passed = counts_marked;
    gx_poll();
}
void GXDrawDone(void) {
    GXFlush();
    wait_for(fence_now());
    counts_passed = counts_marked = counts_asked;
    add_wait(DONE);
    if (hw.drv) hw.drv->kick();
    if (wait_get != wait_put) wait_for(waits[(uint8_t)(wait_put + WAITS - 1) % WAITS].fence);
    gx_poll();
}

/* ---- reading the frame buffer ---- */

void GXPokeAlphaRead(GXAlphaReadMode) {}  /* for GXPeekARGB, whose alpha is the driver's to choose */
void GXPeekZ(u16 x, u16 y, u32* z) {
    uint32_t v = 0xFFFFFF;                /* far: nothing there */
    if (!hw.drv || !hw.drv->peek || !hw.drv->peek(x, y, &v, nullptr)) stub("GXPeekZ", x, y);
    *z = v;
}
void GXPeekARGB(u16 x, u16 y, u32* color) {
    uint32_t v = 0;
    if (!hw.drv || !hw.drv->peek || !hw.drv->peek(x, y, nullptr, &v)) stub("GXPeekARGB", x, y);
    *color = v;
}

/* ---- the FIFO that isn't there: always empty, never stuck ---- */

GXBool GXGetCPUFifo(GXFifoObj* out) {
    memcpy(out, &fifo_obj, sizeof fifo_obj);
    return 1;
}
void GXGetFifoPtrs(const GXFifoObj* fifo_, void** read, void** write) {
    const Fifo& f = *(const Fifo*)fifo_;
    *read = f.read;
    *write = f.write;
}
void GXGetGPStatus(GXBool* over, GXBool* under, GXBool* read_idle, GXBool* command_idle, GXBool* break_point) {
    *over = *under = *break_point = 0;
    *read_idle = *command_idle = 1;
}
/* DrawSyncManager stops the chip here when it gets a frame ahead; GXDrawDone and the driver's own frame limit do that */
void GXEnableBreakPt(void*) { stub("GXEnableBreakPt"); }
void GXDisableBreakPt(void) { stub("GXDisableBreakPt"); }
void GXReadXfRasMetric(u32* xf_in, u32* xf_out, u32* ras, u32* clocks) {
    stub("GXReadXfRasMetric");
    *xf_in = *xf_out = *ras = *clocks = 0;
}


} /* extern "C" */

namespace {

template <class T> T as(int v) { return (T)v; }

/* The state the SDK leaves behind GXInit. Textures are not set: the SDK binds a 4x4 dummy to every map. */
void set_defaults(const GXRenderModeObj& mode) {
    const GXColor clear = {64, 64, 64, 255}, black = {0, 0, 0, 0}, white = {255, 255, 255, 255};
    static const float identity[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    static const float projection[7] = {1, 1, 0, 1, 0, -1, 0};
    GXSetCopyClear(clear, 0xFFFFFF);
    for (int i = 0; i < 8; i++)
        GXSetTexCoordGen2(as<GXTexCoordID>(i), as<GXTexGenType>(GX_TG_MTX2x4), as<GXTexGenSrc>(GX_TG_TEX0 + i), GX_IDENTITY, 0, GX_PTIDENTITY);
    GXSetNumTexGens(1);
    GXClearVtxDesc();
    for (int f = 0; f < 8; f++) {
        const GXVtxFmt fmt = as<GXVtxFmt>(f);
        const GXCompType f32_ = as<GXCompType>(GX_F32), rgba8 = as<GXCompType>(GX_RGBA8);
        GXSetVtxAttrFmt(fmt, as<GXAttr>(GX_VA_POS), as<GXCompCnt>(GX_POS_XYZ), f32_, 0);
        GXSetVtxAttrFmt(fmt, as<GXAttr>(GX_VA_NRM), as<GXCompCnt>(GX_NRM_XYZ), f32_, 0);
        GXSetVtxAttrFmt(fmt, as<GXAttr>(GX_VA_CLR0), as<GXCompCnt>(GX_CLR_RGBA), rgba8, 0);
        GXSetVtxAttrFmt(fmt, as<GXAttr>(GX_VA_CLR1), as<GXCompCnt>(GX_CLR_RGBA), rgba8, 0);
        for (int i = 0; i < 8; i++) GXSetVtxAttrFmt(fmt, as<GXAttr>(GX_VA_TEX0 + i), as<GXCompCnt>(GX_TEX_ST), f32_, 0);
    }
    GXSetLineWidth(6, as<GXTexOffset>(GX_TO_ZERO));
    GXSetPointSize(6, as<GXTexOffset>(GX_TO_ZERO));
    GXLoadPosMtxImm(identity, GX_PNMTX0);
    GXLoadNrmMtxImm(identity, GX_PNMTX0);
    GXSetCurrentMtx(GX_PNMTX0);
    GXLoadTexMtxImm(identity, GX_IDENTITY, as<GXTexMtxType>(GX_MTX3x4));
    GXLoadTexMtxImm(identity, GX_PTIDENTITY, as<GXTexMtxType>(GX_MTX3x4));
    GXSetViewport(0, 0, mode.fbWidth, mode.xfbHeight, 0, 1);
    GXSetProjectionv(projection);
    GXSetCullMode(as<GXCullMode>(GX_CULL_BACK));
    GXSetScissor(0, 0, mode.fbWidth, mode.efbHeight);
    GXSetScissorBoxOffset(0, 0);
    GXSetNumChans(0);
    for (int c = GX_COLOR0A0; c <= GX_COLOR1A1; c++) {
        GXSetChanCtrl(as<GXChannelID>(c), 0, as<GXColorSrc>(GX_SRC_REG), as<GXColorSrc>(GX_SRC_VTX), 0, as<GXDiffuseFn>(GX_DF_NONE),
                      as<GXAttnFn>(GX_AF_NONE));
        GXSetChanAmbColor(as<GXChannelID>(c), black);
        GXSetChanMatColor(as<GXChannelID>(c), white);
    }
    for (int i = 0; i < 16; i++) {
        const bool on = i < 8;
        GXSetTevOrder(as<GXTevStageID>(i), as<GXTexCoordID>(on ? i : (int)GX_TEXCOORD_NULL), as<GXTexMapID>(on ? i : (int)GX_TEXMAP_NULL),
                      as<GXChannelID>(on ? (int)GX_COLOR0A0 : (int)GX_COLOR_NULL));
        GXSetTevKColorSel(as<GXTevStageID>(i), as<GXTevKColorSel>(GX_TEV_KCSEL_1_4));
        GXSetTevKAlphaSel(as<GXTevStageID>(i), as<GXTevKAlphaSel>(GX_TEV_KASEL_1));
        GXSetTevSwapMode(as<GXTevStageID>(i), as<GXTevSwapSel>(0), as<GXTevSwapSel>(0));
        GXSetTevDirect(as<GXTevStageID>(i));
    }
    GXSetNumTevStages(1);
    GXSetTevOp(as<GXTevStageID>(0), as<GXTevMode>(GX_REPLACE));
    GXSetAlphaCompare(as<GXCompare>(GX_ALWAYS), 0, as<GXAlphaOp>(GX_AOP_AND), as<GXCompare>(GX_ALWAYS), 0);
    GXSetZTexture(as<GXZTexOp>(GX_ZT_DISABLE), as<GXTexFmt>(GX_TF_Z8), 0);
    GXSetTevSwapModeTable(as<GXTevSwapSel>(0), as<GXTevColorChan>(0), as<GXTevColorChan>(1), as<GXTevColorChan>(2), as<GXTevColorChan>(3));
    for (int t = 1; t < 4; t++)
        GXSetTevSwapModeTable(as<GXTevSwapSel>(t), as<GXTevColorChan>(t - 1), as<GXTevColorChan>(t - 1), as<GXTevColorChan>(t - 1),
                              as<GXTevColorChan>(3));
    GXSetNumIndStages(0);
    GXSetFog(as<GXFogType>(GX_FOG_NONE), 0, 1, 0.1f, 1, black);
    GXSetFogRangeAdj(0, 0, nullptr);
    GXSetBlendMode(as<GXBlendMode>(GX_BM_NONE), as<GXBlendFactor>(GX_BL_SRCALPHA), as<GXBlendFactor>(GX_BL_INVSRCALPHA), as<GXLogicOp>(GX_LO_CLEAR));
    GXSetColorUpdate(1);
    GXSetAlphaUpdate(1);
    GXSetZMode(1, as<GXCompare>(GX_LEQUAL), 1);
    GXSetZCompLoc(1);
    GXSetDither(1);
    GXSetDstAlpha(0, 0);
    GXSetPixelFmt(as<GXPixelFmt>(GX_PF_RGB8_Z24), as<GXZFmt16>(GX_ZC_LINEAR));
    GXSetDispCopySrc(0, 0, mode.fbWidth, mode.efbHeight);
    GXSetDispCopyDst(mode.fbWidth, mode.efbHeight);
}

} /* namespace */
