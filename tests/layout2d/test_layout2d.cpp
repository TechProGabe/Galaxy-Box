/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Draws made-up layouts through the game's classes, the GX layer and the driver on tests/nv2a's chip, and compares the
 * picture with reference.h. run.py builds and runs this; tests can be named on the command line. */
#include <execinfo.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <csetjmp>
#include <csignal>
#include <random>
#include <utility>

#include "../nv2a/chip.h"
#include "../nv2a/picture.h"
#include "bridge.h"
#include "files.h"
#include "gx/tev/tev.h"
#include "nv2a/gfx_test_font.h"
#include "reference.h"
#include "sdk/gx/gx_calls.h"

extern "C" void gxb_log_stub(const char* text) { printf("without a driver: %s\n", text); }

using namespace gxb;
using files::kind;
using files::Layer;
using files::Material;
using files::Pane;

namespace {

uint32_t seed = 1;
std::string pictures;
const uint32_t kPixels = 0x02A00000;

/* ---- broken files ---- */
jmp_buf back_to;
bool may_stop = false;
std::string stopped;
void stop(const char* message) {
    stopped = message;
    if (!may_stop) printf("stopped: %s\n", message), rec::fail("a good file was refused");
    longjmp(back_to, 1);
}

/* ---- the art ---- */
uint32_t argb(int a, int r, int g, int b) { return (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b; }

struct Art {
    files::Pixels pixels{kPixels, 4u << 20};
    std::vector<std::unique_ptr<files::Texture>> textures;
    std::vector<std::unique_ptr<files::Font>> fonts;
    std::vector<BridgeFile> list;

    files::Texture* texture(const char* name, int w, int h, int format, uint32_t (*color)(int x, int y)) {
        textures.push_back(std::make_unique<files::Texture>());
        files::Texture& t = *textures.back();
        t.name = name, t.w = w, t.h = h;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) t.argb.push_back(color(x, y));
        files::convert(pixels, t, format, format == files::AY8 ? 0 : format == files::A8Y8 ? 3 : 6);
        files::write_tpl(t);
        return &t;
    }
    /* The driver's test font, `size` texels to each of its pixels, with soft edges. One texture in two if `mixed` */
    files::Font* font(const char* name, int size, int sheet_w, int sheet_h, bool mixed) {
        fonts.push_back(std::make_unique<files::Font>());
        files::Font& f = *fonts.back();
        f.name = name, f.cell_w = 5 * size + 1, f.cell_h = 8 * size, f.sheet_w = sheet_w, f.sheet_h = sheet_h;
        f.row = sheet_w / (f.cell_w + 1), f.line = sheet_h / (f.cell_h + 1);
        f.height = f.cell_h, f.width = f.cell_w, f.ascent = 7 * size, f.line_feed = 9 * size;
        const int each = f.row * f.line, count = 64;
        for (int s = 0; s * each < count; s++) {
            f.sheets.emplace_back();
            files::Texture& t = f.sheets.back();
            const bool sharp = mixed && s & 1;
            t.w = sheet_w, t.h = sheet_h, t.argb.assign((size_t)(sheet_w * sheet_h), 0);
            for (int g = s * each; g < std::min(count, (s + 1) * each); g++) {
                const int x0 = (g - s * each) % f.row * (f.cell_w + 1) + 1, y0 = (g - s * each) / f.row * (f.cell_h + 1) + 1;
                const auto ink = [&](int x, int y) { return x >= 0 && y >= 0 && x < 5 * size && y < 8 * size && kTestFont[g][y / size] >> (4 - x / size) & 1; };
                for (int y = 0; y < f.cell_h; y++)
                    for (int x = 0; x < f.cell_w; x++) {
                        int v = 0;
                        for (int k = 0; k < 9; k++) v += ink(x + k % 3 - 1, y + k / 3 - 1);
                        const int i = sharp ? (ink(x, y) ? 255 : 0) : v / 3 * 85;
                        t.argb[(size_t)((y0 + y) * sheet_w + x0 + x)] = argb(i, i, i, i);
                    }
            }
            files::convert(pixels, t, sharp ? files::DXT1 : !mixed ? files::AY8 : s & 2 ? files::P8_HIGH : files::P8_LOW, 0);
        }
        for (int g = 0; g < count; g++) {
            int last = 2;
            for (int row = 0; row < 8; row++) for (int x = 0; x < 5; x++) if (kTestFont[g][row] >> (4 - x) & 1) last = std::max(last, x);
            f.glyphs.push_back({g % 3 == 0 ? 1 : 0, (last + 1) * size + 1, (last + 2) * size});
        }
        files::Font::Range all{1, 0x30, 0x4F, {}}, pairs{2, 0x50, 0x3042, {}};
        for (int c = 0x30; c < 0x50; c++) all.glyph.push_back(c == 0x40 ? 0xFFFF : c - 0x20);
        for (int c = 0x50; c < 0x60; c++) pairs.glyph.push_back(c), pairs.glyph.push_back(c - 0x20);
        pairs.glyph.push_back(0x3042), pairs.glyph.push_back('Z' - 0x20);      /* a character that needs both bytes */
        f.ranges = {{0, 0x20, 0x2F, {0}}, all, pairs};
        f.unknown = '?' - 0x20;
        files::write_font(f);
        return &f;
    }
    void archive() {
        list.clear();
        for (auto& t : textures) list.push_back({kind("timg"), t->name.c_str(), t->tpl.data()});
        for (auto& f : fonts) list.push_back({kind("font"), f->name.c_str(), f->file.data()});
        b_archive(list.data(), (int)list.size());
    }
    files::Texture *check, *odd, *line, *ball, *corner, *gray, *photo;
    files::Font *text, *many;
    Art() {
        check = texture("check.tpl", 32, 32, files::A8R8G8B8, [](int x, int y) { return argb(255, x * 8, y * 8, (x / 4 + y / 4) & 1 ? 220 : 40); });
        odd = texture("odd.tpl", 45, 27, files::A8R8G8B8, [](int x, int y) { return argb(255 - y * 5, 255 - x * 5, (x ^ y) * 4 & 255, y * 9); });
        line = texture("linear.tpl", 70, 50, files::LIN_A8R8G8B8, [](int x, int y) { return argb(255, x * 3, 60 + y * 3, (x * y) & 127); });
        ball = texture("ball.tpl", 64, 64, files::A8Y8, [](int x, int y) {
            const double r = hypot(x - 31.5, y - 31.5);
            return argb(r < 30 ? 255 : r > 32 ? 0 : (int)((32 - r) * 127.5), 255 - (int)(r * 3), 255 - (int)(r * 3), 255 - (int)(r * 3));
        });
        corner = texture("corner.tpl", 16, 16, files::A8R8G8B8, [](int x, int y) {
            const bool rim = x < 3 || y < 3;
            return argb(x + y < 3 ? 0 : 255, rim ? 250 : 40 + x * 6, rim ? 200 - x * 8 : 60, rim ? 60 + y * 10 : 120 + y * 8);
        });
        gray = texture("gray.tpl", 32, 32, files::AY8, [](int x, int y) { const int i = std::min(255, x * 5 + y * 3); return argb(i, i, i, i); });
        photo = texture("photo.tpl", 64, 32, files::A8R8G8B8, [](int x, int y) { return argb(255, 128 + (int)(127 * sin(x * 0.2)), 128 + (int)(127 * cos(y * 0.3)), x * 2 + y * 4); });
        text = font("text.brfnt", 2, 128, 128, false);
        many = font("many.brfnt", 3, 64, 64, true);
        archive();
    }
};

/* ---- the machine ---- */
struct Machine {
    Art art;
    chip::Chip c{1024 * 1024 / 4, 256 * 1024};
    picture::Screen screen;
    alignas(32) uint8_t fifo[gx::kFifoUsed + 64];
    std::vector<std::string> notes;
    explicit Machine(bool look = true) {
        c.check_twice = false;
        if (look) screen.attach(c);
        c.m.regions.push_back({kPixels, art.pixels.memory.data(), (uint32_t)art.pixels.memory.size()});
        gx::gx_stats = gx::Stats{};
        nv2a::start(chip::config(c));
        GXInit(fifo, sizeof fifo);
        /* what the game's setup leaves: 640 x 456 of the frame buffer, here in the middle of 480 lines */
        gx::gx_set_target(gx::Target{0, 12, 1, 1, 640, 480, 16777215.0f, 0});
        GXSetViewport(0, 0, 640, 456, 0, 1), GXSetScissor(0, 0, 640, 456);
        GXSetPixelFmt(0, 0), GXSetColorUpdate(1), GXSetAlphaUpdate(0);
        c.on_log = [this](const char* l) { notes.push_back(l); };
    }
    ~Machine() { gx::gx_set_driver(nullptr); }
    void clear(uint32_t v = 0xFF203048) {
        GXFlush(), c.finish();
        for (size_t i = 0; i < 640 * 480; i++) memcpy(&screen.color[c.back - chip::COLOR_A + i * 4], &v, 4);
        screen.pixels = 0;
    }
    void done() { GXFlush(), c.finish(); }
    /* what the GPU was told to draw: small draws with equal state are joined */
    static unsigned draws() { return gx::gx_stats.draws - gx::gx_stats.joined; }
};
const reference::Color kBack = {0x20 / 255.0f, 0x30 / 255.0f, 0x48 / 255.0f, 1};

/* How many pixels differ by more than `allowed`. Those where rounding decides between in and out are left out. */
int compare(Machine& m, const reference::Screen& want, const std::string& name, int allowed = 3, int most_edges = 6) {
    m.done();
    int wrong = 0, worst = 0, edges = 0, changed = 0, first = -1;
    for (int y = 0; y < 480; y++)
        for (int x = 0; x < 640; x++) {
            const size_t i = (size_t)(y * 640 + x);
            const reference::Color& w = want.pixels[i];
            const picture::Rgba8 g = m.screen.look(m.c.back, x, y);
            changed += abs(g.r - 0x20) + abs(g.g - 0x30) + abs(g.b - 0x48) > 6;
            if (want.edge[i]) { edges++; continue; }
            const int off = std::max({abs(g.r - (int)lround(w.r * 255)), abs(g.g - (int)lround(w.g * 255)), abs(g.b - (int)lround(w.b * 255))});
            worst = std::max(worst, off);
            if (off > allowed && !wrong++) first = (int)i;
        }
    if (!pictures.empty()) {
        m.screen.save(m.c.back, pictures + "/" + name + ".ppm");
        FILE* f = fopen((pictures + "/" + name + "_reference.ppm").c_str(), "wb");
        fprintf(f, "P6 640 480 255\n");
        for (const auto& p : want.pixels) for (float v : {p.r, p.g, p.b}) fputc((int)lround(v * 255), f);
        fclose(f);
    }
    printf("  %s: %d pixels drawn, off by %d at most, %d on edges left out\n", name.c_str(), changed, worst, edges);
    if (wrong) {
        const picture::Rgba8 g = m.screen.look(m.c.back, first % 640, first / 640);
        const reference::Color& w = want.pixels[(size_t)first];
        printf("  %d pixels are wrong, the first at %d, %d: %d %d %d, wanted %.0f %.0f %.0f\n", wrong, first % 640, first / 640, g.r, g.g, g.b, w.r * 255,
               w.g * 255, w.b * 255);
        rec::fail("the picture isn't the reference's", wrong);
    }
    if (changed < 200) rec::fail("nothing was drawn", changed);
    if (edges * 100 > 640 * 480 * most_edges) rec::fail("too much was left out", edges);
    return changed;
}

void draw(Machine& m, const files::Layout& l, const std::string& name, bool wide = false, int allowed = 3) {
    const std::vector<uint8_t> file = files::write_layout(l);
    void* const layout = b_layout(file.data());
    b_calculate(layout, wide);
    m.clear();
    b_draw(layout, 456);
    m.done();
    reference::Screen want;
    want.clear(kBack);
    reference::Drawer{want, l, wide}.draw();
    compare(m, want, name, allowed);
    b_free(layout);
}
void both(Machine& m, const files::Layout& l, const std::string& name, int allowed = 3) {
    draw(m, l, name + "_4x3", false, allowed), draw(m, l, name + "_16x9", true, allowed);
}
const char* const kNotes[] = {"tex_unknown", "tex_no_pixels", "tex_repeat", "tev_fallback", "vp_error", "bad_vertex", "vertex_missing"};
uint32_t noted[7];                                   /* before this test; the counts are never set back */
void unknown_nothing() {
    for (int i = 0; i < 7; i++)
        if (gx::gx_note_count(kNotes[i]) != noted[i]) printf("%s\n", kNotes[i]), rec::fail("the GX layer couldn't draw something as told");
}

/* ---- descriptions ---- */
Pane pane(files::Kind k, const char* name, float x, float y, float w, float h, int material = 0) {
    Pane p;
    p.kind = k, p.name = name, p.x = x, p.y = y, p.w = w, p.h = h, p.material = material;
    if (k == files::TEXT) p.uv.clear();
    return p;
}
Pane text(const char* name, float x, float y, float w, float h, int material, std::u16string s, float size_w, float size_h) {
    Pane p = pane(files::TEXT, name, x, y, w, h, material);
    p.text = std::move(s), p.font_w = size_w, p.font_h = size_h;
    return p;
}
Material plain(const char* name, std::vector<Layer> layers = {}) {
    Material m;
    m.name = name, m.layers = std::move(layers);
    return m;
}
files::Layout start(const Art& a) {
    files::Layout l;
    for (const auto& t : a.textures) l.textures.push_back(t.get());
    for (const auto& f : a.fonts) l.fonts.push_back(f.get());
    l.root = pane(files::PANE, "RootPane", 0, 0, 608, 456);
    return l;
}
enum { CHECK_T, ODD, LINEAR, BALL, CORNER, GRAY, PHOTO };
constexpr int REPEAT = 1, MIRROR = 2;

/* ---- tests ---- */
void sizes() {
    static const std::map<std::string, size_t> want = {{"lyt::res::Pane", 76}, {"lyt::res::Picture", 96}, {"lyt::res::TextBox", 116}, {"lyt::res::Window", 104},
        {"lyt::res::Material", 64}, {"nw4r::ut::FontInformation", sizeof(files::FontInfo)}, {"nw4r::ut::FontTextureGlyph", sizeof(files::FontGlyph)},
        {"TPLHeader", sizeof(files::TplHeader)}, {"TPLPalette", sizeof(files::TplHead)}};
    for (const BridgeSize* s = b_sizes; s->name; s++)
        if (!want.count(s->name) || want.at(s->name) != s->size) printf("%s: %u\n", s->name, s->size), rec::fail("a struct has another size here");
}

void panes() {
    Machine m;
    files::Layout l = start(m.art);
    l.materials = {plain("check", {{CHECK_T}}), plain("odd", {{ODD}}), plain("linear", {{LINEAR}}), plain("ball", {{BALL}}), plain("plain"),
                   plain("repeat", {{CHECK_T, REPEAT, MIRROR}}), plain("near", {{CHECK_T, 0, 0, true}}), plain("turned", {{PHOTO, REPEAT, REPEAT, false, 0.2f, -0.1f, 30, 1.5f, 0.75f}})};
    l.materials[4].white = {200, 90, 30, 180};
    for (int i = 0; i < 9; i++) {                   /* the nine places a pane can hang from */
        Pane p = pane(files::PICTURE, ("base" + std::to_string(i)).c_str(), -230 + (float)(i % 3) * 60, 170 - (float)(i / 3) * 50, 40, 33, 0);
        p.base = i;
        l.root.inside.push_back(p);
    }
    Pane a = pane(files::PICTURE, "odd", 0, 160, 90, 54, 1), b = pane(files::PICTURE, "linear", 120, 160, 70, 50, 2), c = pane(files::PICTURE, "ball", 220, 150, 96, 96, 3);
    c.adjusts = true;
    Pane d = pane(files::PICTURE, "plain", -200, -40, 120, 60, 4);
    d.colors = {{{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 128}, {255, 255, 255, 40}}};
    Pane e = pane(files::PICTURE, "repeat", -40, 20, 150, 90, 5);
    e.uv = {{-0.5f, 0, 2.5f, 0, -0.5f, 3, 2.5f, 3}};
    Pane f = pane(files::PICTURE, "near", 120, 40, 97, 103, 6), g = pane(files::PICTURE, "turned", 230, 30, 110, 80, 7);
    Pane group = pane(files::PANE, "group", -100, -150, 10, 10);      /* no picture, but its children turn and fade with it */
    group.rotate = 25, group.sx = 1.25f, group.sy = 0.8f, group.alpha = 160, group.passes_alpha = true;
    Pane h = pane(files::PICTURE, "child", 0, 0, 100, 60, 1);
    h.alpha = 200;
    Pane k = pane(files::PICTURE, "grandchild", 80, 20, 50, 50, 3);
    k.adjusts = true, k.rotate = -40;
    h.inside = {k}, group.inside = {h};
    Pane hidden = pane(files::PICTURE, "hidden", 0, 0, 600, 400, 0);
    hidden.visible = false, hidden.inside = {pane(files::PICTURE, "hidden too", 0, 0, 300, 300, 0)};
    Pane wide = pane(files::PICTURE, "adjusted", 160, -120, 128, 128, 3), same = pane(files::PICTURE, "not", 160, -120, 128, 20, 0);
    wide.adjusts = true;
    for (Pane* p : {&a, &b, &c, &d, &e, &f, &g, &group, &hidden, &wide, &same}) l.root.inside.push_back(*p);
    l.groups = {{"G_All", {"odd", "ball"}}, {"G_One", {"near"}}};
    both(m, l, "panes");
    unknown_nothing();
    CHECK(b_blocks() == 0);
}

void windows() {
    Machine m;
    files::Layout l = start(m.art);
    l.materials = {plain("content", {{GRAY}}), plain("corner", {{CORNER}}), plain("side", {{CORNER, REPEAT, REPEAT}}), plain("none")};
    l.materials[0].black = {20, 40, 90, 255}, l.materials[0].white = {180, 220, 255, 255};
    l.materials[2].white = {200, 255, 180, 255};
    l.materials[3].white = {40, 40, 40, 200};
    const auto window = [&](const char* name, float x, float y, float w, float h, std::vector<files::Frame> frames) {
        Pane p = pane(files::WINDOW, name, x, y, w, h, 0);
        p.frames = std::move(frames);
        return p;
    };
    Pane a = window("no frame", -200, 150, 160, 100, {}), b = window("one", 0, 150, 160, 100, {{2, 0}}), c = window("four", 200, 150, 160, 100, {{2, 0}, {2, 1}, {2, 2}, {2, 4}});
    Pane d = window("eight", -150, -20, 240, 130, {{1, 0}, {1, 1}, {1, 2}, {1, 4}, {2, 0}, {2, 1}, {2, 0}, {2, 2}});
    b.inflation = {4, 5, 6, 7};
    b.colors = {{{255, 200, 200, 255}, {200, 255, 200, 255}, {200, 200, 255, 100}, {255, 255, 255, 255}}};
    d.alpha = 140;
    Pane e = window("turned", 140, -30, 200, 130, {{1, 0}, {1, 3}, {1, 5}, {1, 4}, {2, 3}, {2, 5}, {2, 3}, {2, 5}});
    e.rotate = 5, e.adjusts = true;
    Pane f = window("bare", 0, -170, 400, 60, {{1, 0}, {1, 1}, {1, 2}, {1, 4}});
    f.material = 3;
    f.inside = {pane(files::PICTURE, "inside", 0, 0, 40, 40, 2)};
    l.root.inside = {a, b, c, d, e, f};
    both(m, l, "windows");
    unknown_nothing();
    CHECK(b_blocks() == 0);
}

/* The TEV setups that lyt::Material makes when the file has no stages of its own */
void materials() {
    Machine m;
    files::Layout l = start(m.art);
    int n = 0;
    for (int layers = 0; layers <= 4; layers++)
        for (int mode = 0; mode < 4; mode++) {      /* bit 0: the two colors; bit 1: vertex colors */
            Material t = plain(("m" + std::to_string(n)).c_str());
            static const int order[] = {PHOTO, GRAY, CHECK_T, BALL};
            for (int i = 0; i < layers; i++) t.layers.push_back({order[i]});
            if (mode & 1) t.black = {60, 0, 40, 30}, t.white = {255, 200, 90, 220};
            t.konst = {{{255, 255, 255, 255}, {255, 255, 255, 255}, {30, 40, 50, 60}, {40, 60, 90, layers == 2 ? 100 : 60}}};
            Pane p = pane(files::PICTURE, t.name.c_str(), -220 + (float)mode * 140, 170 - (float)layers * 85, 120, 70, n++);
            if (mode & 2) p.colors = {{{255, 128, 128, 255}, {128, 255, 128, 200}, {128, 128, 255, 150}, {255, 255, 255, 255}}};
            p.uv.assign((size_t)std::max(layers, 1), {0, 0, 1, 0, 0, 1, 1, 1});
            if (layers == 0) p.uv.clear();
            l.materials.push_back(t), l.root.inside.push_back(p);
        }
    both(m, l, "materials", 4);
    unknown_nothing();
}

files::Layout text_page(const Art& art) {
    files::Layout l = start(art);
    l.materials = {plain("text"), plain("mapped")};
    l.materials[1].black = {120, 0, 0, 0}, l.materials[1].white = {255, 240, 120, 255};
    /* 1 to 1 is 11 x 16 for the first font and 16 x 24 for the second */
    Pane a = text("sharp", 0, 200, 580, 30, 0, u"THE QUICK BROWN FOX, 0123456789 (1:1)", 11, 16);
    Pane b = text("sheets", 0, 150, 580, 40, 0, u"SIX SHEETS IN TWO FORMATS", 16, 24);
    b.font = 1;
    Pane c = text("lines", -150, 60, 260, 110, 1, u"SEVERAL LINES,\nEACH IN THE\nMIDDLE.", 14, 20);
    c.colors[1] = {90, 255, 90, 255}, c.lines = 3, c.space = 2;
    Pane d = text("wrapped", 150, 60, 240, 110, 0, u"THIS IS TOO LONG FOR ITS BOX AND GOES ON", 11, 16);
    d.place = 0, d.font = 1, d.font_w = 12, d.font_h = 18;
    Pane e = text("right", 150, -60, 240, 90, 0, u"RIGHT\nAND LOW\n\x3042 @ \x00E9", 11, 16);      /* one it has, two it hasn't */
    e.place = 8, e.alpha = 150;
    Pane f = text("mixed", -150, -60, 240, 90, 1, u"BLOCK IN THE MIDDLE,\nLINES LEFT", 11, 16);
    f.place = 4, f.align = 1;
    Pane g = text("turned", -100, -170, 300, 40, 0, u"TURNED AND WIDE", 20, 16);
    g.rotate = 6, g.adjusts = true;
    Pane h = text("empty", 200, -170, 100, 40, 0, u"", 11, 16);
    h.room = 20;
    l.root.inside = {a, b, c, d, e, f, g, h};
    return l;
}

void texts() {
    Machine m;
    const files::Layout l = text_page(m.art);
    /* The GPU gives a glyph's rim 8 bits of a texel's place at most; the picture model has more, so 4 is for rounding twice */
    gx::gx_stats = gx::Stats{};
    draw(m, l, "text_4x3", false, 4);
    unsigned glyphs = 0;
    for (const Pane& p : l.root.inside) for (char16_t c : p.text) glyphs += c != '\n';
    const gx::Stats s = gx::gx_stats;
    printf("  %u glyphs: %u draws\n", glyphs, Machine::draws());
    CHECK(s.vertices == glyphs * 4);
    draw(m, l, "text_16x9", true, 4);
    unknown_nothing();
    CHECK(b_blocks() == 0);

    /* Longer than the buffer that gathers glyphs, on one sheet: still one draw. Each change of sheet is one more */
    files::Layout one = start(m.art);
    one.materials = {plain("text")};
    std::u16string s100;
    for (int i = 0; i < 100; i++) s100 += (char16_t)('A' + i % 26);
    one.root.inside = {text("long", 0, 0, 600, 400, 0, s100, 11, 16)};
    gx::gx_stats = gx::Stats{};
    draw(m, one, "text_long", false, 4);
    printf("  100 glyphs on one sheet: %u GXBegin, %u draws\n", (unsigned)gx::gx_stats.draws, Machine::draws());
    CHECK(gx::gx_stats.draws == 4 && Machine::draws() == 1);
    one.root.inside[0].font = 1;
    one.root.inside[0].text = u"AAAAZZZZAAAA";
    gx::gx_stats = gx::Stats{};
    draw(m, one, "text_sheets", false, 4);
    CHECK(Machine::draws() == 3);

    /* 1 to 1 and at whole pixels, each texel row lands on one line of the screen: no row is a mix of two */
    files::Layout sharp = start(m.art);
    sharp.materials = {plain("text")};
    Pane p = text("sharp", -300, 200, 600, 16, 0, u"HHHHHHHH", 11, 16);
    p.base = 0, p.place = 0;
    sharp.root.inside = {p};
    draw(m, sharp, "text_sharp", false, 4);
    const files::Font& f = *m.art.text;
    const int cell = 'H' - 0x20, tx = cell % f.row * (f.cell_w + 1) + 1, ty = cell / f.row * (f.cell_h + 1) + 1;
    int mixed = 0;
    for (int row = 0; row < 14; row++) {
        /* Column 5 is 1.225 texels into the cell: the width is stretched by 640 / 608, so columns do mix */
        const auto ink = [&](int x) { return (double)(f.sheets[0].argb[(size_t)((ty + row) * f.sheet_w + tx + x)] & 255); };
        const double x = 5.5 * 608 / 640 - 4 - 0.5, v = ink(0) * (1 - x) + ink(1) * x;
        mixed += abs(m.screen.look(m.c.back, 5, 12 + 28 + row).r - (0x20 + (255 - 0x20) * v / 255)) > 3;
    }
    printf("  %d of 14 rows of a stem are mixed with their neighbors\n", mixed);
    CHECK(mixed == 0);
}

std::u16string tag(int group, int number, std::vector<int> words) {
    std::u16string s = {0x1A, (char16_t)((6 + words.size() * 2) | (size_t)group << 8), (char16_t)number};
    for (int w : words) s += (char16_t)w;
    return s;
}
/* Text with the game's tags gives the picture of the same text without them */
void tags() {
    Machine m;
    std::vector<uint8_t> icons = m.art.many->file;
    b_picture_font(icons.data());
    const auto shot = [&](const files::Layout& l, bool with, int number) {
        const std::vector<uint8_t> file = files::write_layout(l);
        void* const layout = b_layout(file.data());
        if (with) for (const Pane& p : l.root.inside) b_tags(layout, p.name.c_str(), 1, number);
        b_calculate(layout, 0);
        m.clear();
        b_draw(layout, 456);
        m.done();
        b_free(layout);
    };
    files::Layout with = start(m.art), without = with;
    with.materials = without.materials = {plain("text"), plain("red"), plain("again")};
    without.materials[1].black = {220, 130, 130, 0}, without.materials[1].white = {220, 130, 130, 255};
    const auto add = [](files::Layout& l, const char* name, float y, int material, std::u16string s, int c = 255, int d = 255) {
        Pane p = text(name, -290, y, 580, 40, material, std::move(s), 11, 16);
        p.base = 0, p.place = 0, p.room = 80;
        for (auto& k : p.colors) k = {c, d, d, 255};
        l.root.inside.push_back(p);
    };
    /* group 6: a number the game puts in, 4 bytes, and which one it is. In a file the number is 0 */
    add(with, "number", 200, 0, u"YOU HAVE " + tag(6, 0, {0, 0, 1, 0}) + u" STARS"), add(without, "number", 200, 0, u"YOU HAVE 1234567 STARS");
    /* group 255: colors */
    add(with, "color", 150, 0, tag(255, 0, {1}) + u"ALL OF IT IN RED"), add(without, "color", 150, 1, u"ALL OF IT IN RED", 220, 130);
    shot(with, true, 1234567);
    reference::Screen want;
    want.clear(kBack);
    reference::Drawer{want, without, false}.draw();
    compare(m, want, "tags", 4);

    /* Every tag that draws, in the middle of a line, with other fonts and sizes: nothing is lost and the order stays */
    files::Layout all = start(m.art);
    all.materials = {plain("text")};
    add(all, "all", 200, 0, u"A" + tag(3, 5, {}) + u"B" + tag(4, 2, {}) + u"C" + tag(4, 0, {}) + u"D" + tag(4, 1, {}) + tag(255, 0, {2}) + u"E" +
                               tag(9, 0, {'F', 'G'}) + u"H" + tag(255, 0, {0}) + u"I" + tag(1, 0, {3}) + u"J" + tag(0x77, 1, {9, 9}) + u"K");
    gx::gx_stats = gx::Stats{};
    shot(all, true, 0);
    printf("  every tag: %u quads, %u draws\n", (unsigned)gx::gx_stats.vertices / 4, Machine::draws());
    CHECK(gx::gx_stats.vertices / 4 == 9 + 1);       /* the letters outside of tags, and the picture; groups 9 and 0x77 are skipped */
    unknown_nothing();
}

/* ---- animation ---- */
double curve(const std::vector<files::Key>& k, double t) {
    if (t <= k[0].frame) return k[0].value;
    if (t >= k.back().frame) return k.back().value;
    size_t i = 0;
    while (k[i + 1].frame <= t) i++;
    const double d = k[i + 1].frame - k[i].frame, s = (t - k[i].frame) / d, s2 = s * s, s3 = s2 * s;
    return k[i].value * (2 * s3 - 3 * s2 + 1) + k[i + 1].value * (3 * s2 - 2 * s3) + d * (k[i].slope * (s3 - 2 * s2 + s) + k[i + 1].slope * (s3 - s2));
}
double step(const std::vector<files::Key>& k, double t) {
    double v = k[0].value;
    for (const files::Key& i : k) if (i.frame <= t) v = i.value;
    return v;
}

void moves() {
    Machine m;
    files::Layout l = start(m.art);
    l.materials = {plain("Mat_Slide", {{CHECK_T, REPEAT, REPEAT}}), plain("Mat_Swap", {{PHOTO}}), plain("Mat_Text"), plain("Mat_Still", {{CHECK_T, REPEAT, REPEAT}})};
    Pane slide = pane(files::PICTURE, "Slide", -150, 60, 160, 120, 0), swap = pane(files::PICTURE, "Swap", 120, 60, 128, 96, 1);
    Pane blink = pane(files::PICTURE, "Blink", 0, -120, 80, 80, 3);
    Pane words = text("Words", 0, -190, 400, 40, 2, u"MOVING TEXT", 16, 22);
    l.root.inside = {slide, swap, blink, words};
    files::Moves v;
    v.frames = 60, v.loop = true, v.textures = {"ball.tpl", "odd.tpl"};
    const std::vector<files::Key> smooth = {{0, 0, 1}, {20, 60, -1}, {60, -40, 0}}, turn = {{0, 0, 0}, {60, 90, 3}}, grow = {{0, 1, 0}, {30, 1.6f, 0}, {60, 0.7f, 0}};
    const std::vector<files::Key> fade = {{0, 255, 0}, {40, 30, 0}, {60, 200, 0}}, red = {{0, 0, 4}, {60, 255, 4}}, on = {{0, 1, 0}, {10, 0, 0}, {25, 1, 0}};
    const std::vector<files::Key> which = {{0, 0, 0}, {30, 1, 0}}, across = {{0, 0, 0}, {60, 2, 0}}, wider = {{0, 300, 0}, {60, 420, 0}};
    v.moves = {{"Slide", false, {{kind("RLPA"), {{0, 0, smooth}, {0, 5, turn}, {0, 6, grow}}}, {kind("RLVC"), {{0, 16, fade}, {0, 1, red}}}}},
               {"Blink", false, {{kind("RLVI"), {{0, 0, on}}}}},
               {"Words", false, {{kind("RLPA"), {{0, 8, wider}}}, {kind("RLVC"), {{0, 16, fade}}}}},
               {"Mat_Slide", true, {{kind("RLTS"), {{0, 0, across}, {0, 2, turn}}}}},
               {"Mat_Swap", true, {{kind("RLTP"), {{0, 0, which}}}, {kind("RLMC"), {{0, 4, red}, {0, 9, fade}}}}},
               {"Not here", false, {{kind("RLPA"), {{0, 0, smooth}}}}}};
    const std::vector<uint8_t> file = files::write_layout(l), motion = files::write_moves(v);
    void* const layout = b_layout(file.data());
    void* const animation = b_animation(layout, motion.data());
    for (const float t : {0.0f, 7.5f, 20.0f, 33.0f, 60.0f}) {
        b_frame(animation, t);
        b_calculate(layout, 0);
        m.clear();
        b_draw(layout, 456);
        files::Layout now = l;
        const auto byte = [](double x) { return (int)std::min(255.0, std::max(0.0, floor(x + 0.5))); };
        Pane &a = now.root.inside[0], &b = now.root.inside[2], &w = now.root.inside[3];
        a.x = (float)curve(smooth, t), a.rotate = (float)curve(turn, t), a.sx = (float)curve(grow, t), a.alpha = byte(curve(fade, t)), a.colors[0][1] = byte(curve(red, t));
        b.visible = step(on, t) != 0;
        w.w = (float)curve(wider, t), w.alpha = byte(curve(fade, t));
        now.materials[0].layers[0].tx = (float)curve(across, t), now.materials[0].layers[0].rotate = (float)curve(turn, t);
        now.materials[1].layers[0].texture = step(which, t) ? ODD : BALL;
        now.materials[1].black[0] = byte(curve(red, t)), now.materials[1].white[1] = byte(curve(fade, t));
        reference::Screen want;
        want.clear(kBack);
        reference::Drawer{want, now, false}.draw();
        compare(m, want, "moves_" + std::to_string((int)t), 5);
    }
    b_free(layout);
    unknown_nothing();
    CHECK(b_blocks() == 0);
}

/* ---- what the TEV cache makes of the materials' setups ---- */
std::vector<std::string> states;
void setups() {
    using files::stage;
    Machine m(false);
    struct Case { const char* name; Material material; bool colored; };
    std::vector<Case> cases;
    const auto add = [&](const char* name, Material t, bool colored = false) { cases.push_back({name, t, colored}); };
    for (int layers = 0; layers <= 8; layers++) {
        static char names[32][40];
        static int n = 0;
        for (int mode = 0; mode < 3; mode++) {
            Material t = plain("m");
            for (int i = 0; i < layers; i++) t.layers.push_back({i % 7});
            if (mode) t.black = {40, 40, 40, 0}, t.white = {200, 220, 255, 255};
            t.konst = {{{255, 255, 255, 255}, {255, 255, 255, 255}, {30, 30, 30, 30}, {30, 30, 30, 30}}};
            snprintf(names[n], sizeof names[n], "%d textures%s%s", layers, mode ? ", two colors" : "", mode == 2 ? ", vertex colors" : "");
            add(names[n++], t, mode == 2);
        }
    }
    /* Stages of the file's own, as layout tools write them for masks, highlights and outlines */
    constexpr int NO = 255, RAS = 4, ZERO = 15, TEXC = 8, CPREV = 0, C0 = 2, C1 = 4, C2 = 6, RASC = 10, KONST = 14, APREV = 0, A0 = 1, A1 = 2, A2 = 3, TEXA = 4, RASA = 5, KA = 6, AZ = 7;
    const auto two = [](const char* n, int a, int b) { Material t = plain(n, {{a}, {b}}); t.black = {30, 30, 90, 0}; return t; };
    Material mask = two("mask", PHOTO, GRAY);        /* the second texture is only transparency */
    mask.stages = {stage(0, 0, NO, {ZERO, TEXC, C1, ZERO}, {AZ, AZ, AZ, TEXA}), stage(1, 1, NO, {ZERO, ZERO, ZERO, CPREV}, {AZ, APREV, TEXA, AZ}),
                   stage(NO, NO, RAS, {ZERO, CPREV, RASC, ZERO}, {AZ, APREV, RASA, AZ})};
    add("mask", mask, true);
    Material shine = two("shine", PHOTO, GRAY);      /* the second is added, as strong as a constant says */
    shine.stages = {stage(0, 0, RAS, {C0, C1, TEXC, ZERO}, {A0, A1, TEXA, AZ}), stage(1, 1, NO, {ZERO, TEXC, KONST, CPREV}, {AZ, AZ, AZ, APREV}, 12)};
    add("highlight", shine);
    Material half = two("half", PHOTO, GRAY);        /* doubled at the end */
    half.stages = {stage(0, 0, NO, {ZERO, ZERO, ZERO, TEXC}, {AZ, AZ, AZ, TEXA}), stage(1, 1, RAS, {ZERO, CPREV, TEXC, ZERO}, {AZ, APREV, RASA, AZ}, 12, 28, 0, 1)};
    add("detail, doubled", half);
    Material three = plain("three", {{PHOTO}, {GRAY}, {BALL}});
    three.stages = {stage(0, 0, NO, {C0, C1, TEXC, ZERO}, {A0, A1, TEXA, AZ}), stage(1, 1, NO, {CPREV, C2, TEXA, ZERO}, {AZ, AZ, AZ, APREV}),
                    stage(2, 2, NO, {ZERO, ZERO, ZERO, CPREV}, {AZ, APREV, TEXA, AZ}), stage(NO, NO, RAS, {ZERO, CPREV, RASC, ZERO}, {AZ, APREV, RASA, AZ})};
    add("three textures and a mask", three, true);
    Material cut = plain("cut", {{BALL}});
    cut.compare = {4, 7, 0, 128, 0};
    add("alpha test", cut);
    Material sum = plain("sum", {{BALL}});
    sum.blend = {1, 4, 1, 5};
    add("added to the screen", sum);
    Material outline = plain("outline", {{GRAY}});   /* compares the texture with a constant */
    outline.stages = {stage(0, 0, NO, {TEXC, KONST, C1, ZERO}, {TEXA, KA, A2, AZ}, 12, 28, 8)};
    add("compare", outline);
    Material bent = two("bent", PHOTO, GRAY);        /* moves the coordinates of the first by the second */
    bent.indirect = 1;
    bent.stages = {stage(0, 0, NO, {ZERO, ZERO, ZERO, TEXC}, {AZ, AZ, AZ, TEXA})};
    bent.stages[0][13] = 7 | 1 << 3;
    add("indirect", bent);

    gx::gx_set_census([](const char* line) { states.push_back(line); });
    printf("  %-40s %-9s %6s %9s\n", "material", "result", "passes", "max error");
    int worse = 0;
    for (const Case& k : cases) {
        files::Layout l = start(m.art);
        l.materials = {k.material};
        Pane p = pane(files::PICTURE, "p", 0, 0, 100, 100);
        if (k.colored) p.colors[1] = {200, 100, 100, 128};
        p.uv.assign(std::max<size_t>(1, k.material.layers.size()), {0, 0, 1, 0, 0, 1, 1, 1});
        l.root.inside = {p};
        const std::vector<uint8_t> file = files::write_layout(l);
        void* const layout = b_layout(file.data());
        GXInit(m.fifo, sizeof m.fifo);
        GXSetViewport(0, 0, 640, 456, 0, 1), GXSetScissor(0, 0, 640, 456), GXSetPixelFmt(0, 0), GXSetColorUpdate(1), GXSetAlphaUpdate(0);
        states.clear();
        const uint32_t draws = m.c.m.draws;
        b_calculate(layout, 0), b_draw(layout, 456), m.done();
        gx::gx_census_flush();
        b_free(layout);
        CHECK(states.size() == 1);
        tev::State s;
        memset(&s, 0, sizeof s);
        for (size_t i = 0; i < sizeof s && isxdigit((unsigned char)states[0][i * 2]); i++) ((uint8_t*)&s)[i] = (uint8_t)strtoul(states[0].substr(i * 2, 2).c_str(), nullptr, 16);
        tev::Program program;
        tev::compile(s, &program);
        static const char* const results[] = {"exact", "close", "FALLBACK"};
        printf("  %-40s %-9s %6d %9d%s\n", k.name, results[program.status], program.npasses, program.max_error, program.why & tev::kWhyIndirect ? "  not bent" : "");
        CHECK(!(program.why & tev::kWhyIndirect));
        CHECK(m.c.m.draws - draws == program.npasses);
        /* more textures than the NV2A has, in a sum that can't be cut in two because the result is blended */
        if (k.material.layers.size() > 4) CHECK(program.status == tev::kFallback && program.error == tev::kErrTextures);
        else worse += program.status == tev::kFallback;
    }
    gx::gx_set_census(nullptr);
    CHECK(worse == 0);
}

/* ---- J2D: wipes, the pause picture, the console ---- */
void j2d() {
    Machine m;
    m.clear();
    static const unsigned corners[4] = {0xFF0000FF, 0x00FF00C0, 0x0000FF80, 0xFFFFFF40};
    b_fill(40, 30, 200, 120, corners, 608, 456);
    static const unsigned flat[4] = {0x000000A0, 0x000000A0, 0x000000A0, 0x000000A0};
    b_fill(0, 380, 608, 76, flat, 608, 456);
    b_picture(m.art.photo->timg.data(), 300, 40, 192, 96, 255, 608, 456);
    b_picture(m.art.gray->timg.data(), 100, 200, 128, 128, 160, 608, 456);
    b_picture(m.art.odd->timg.data(), 300, 200, 90, 54, 200, 608, 456);
    reference::Screen want;
    want.clear(kBack);
    const reference::Place at = {1, 0, 0, 1, -304, 228};
    const std::vector<std::array<float, 8>> uv = {{0, 0, 1, 0, 0, 1, 1, 1}};
    using Uv = std::vector<std::array<double, 2>>;
    const auto white = [](const Uv&) { return files::Color{1, 1, 1, 1}; };
    const auto all = [](files::Color c) { return std::array<files::Color, 4>{c, c, c, c}; };
    want.quad(at, 40, 30, 200, 120, uv, {reference::of({255, 0, 0, 255}), reference::of({0, 255, 0, 192}), reference::of({0, 0, 255, 128}), reference::of({255, 255, 255, 64})}, white);      /* the third color is left bottom */
    want.quad(at, 0, 380, 608, 76, uv, all({0, 0, 0, 160 / 255.0f}), white);
    const auto picture = [&](const files::Texture& t, double x, double y, double w, double h, int alpha) {
        want.quad(at, x, y, w, h, uv, all({1, 1, 1, alpha / 255.0f}), [&](const Uv& c) { return reference::sample(t, Layer{0}, c[0][0], c[0][1]); });
    };
    picture(*m.art.photo, 300, 40, 192, 96, 255), picture(*m.art.gray, 100, 200, 128, 128, 160), picture(*m.art.odd, 300, 200, 90, 54, 200);
    compare(m, want, "j2d", 3);
    unknown_nothing();
}

/* A driver without the model behind it: commands go nowhere */
const gx::Driver* no_gpu() {
    static uint32_t room[gx::kMaxRoom + 8];
    static std::vector<uint8_t> ring(256 * 1024);
    static gx::Driver none = {};
    none.room = [](uint32_t) { return room; };
    none.pushed = [](uint32_t*) {};
    none.kick = [] {};
    none.fence = [] { return 1u; };
    none.passed = [](uint32_t) { return true; };
    none.wait = [](uint32_t) {};
    none.ring = ring.data(), none.ring_gpu = 0x02000000, none.ring_size = (uint32_t)ring.size();
    none.texture = [](const gx::TexQuery&) { return (const GxbTexture*)nullptr; };
    none.copy = [](const gx::Copy&) {};
    none.log = [](const char*) {};
    return &none;
}

/* ---- broken files ---- */
/* Each byte lies in its own block, so that the address sanitizer sees a read past the end. */
struct Exact {
    uint8_t* p;
    explicit Exact(const std::vector<uint8_t>& v) : p((uint8_t*)malloc(v.size())) { memcpy(p, v.data(), v.size()); }
    ~Exact() { free(p); }
};
void too_long(int) {                                 /* a file that keeps the game busy for ever */
    void* at[40];
    backtrace_symbols_fd(at, backtrace(at, 40), 1);
    printf("FAILED: a broken file takes for ever\n"), fflush(stdout);
    _exit(1);
}
void broken() {
    signal(SIGALRM, too_long);
    Machine m(false);
    m.c.m.on_draw = nullptr;
    files::Layout page = text_page(m.art);
    page.materials.push_back(plain("window", {{CORNER, REPEAT, REPEAT}}));
    page.materials.push_back(plain("own", {{PHOTO}, {GRAY}}));
    page.materials.back().stages = {files::stage(0, 0, 255, {15, 15, 15, 8}, {7, 7, 7, 4}), files::stage(1, 1, 4, {15, 0, 8, 15}, {7, 0, 5, 7})};
    page.materials.back().compare = {4, 7, 0, 10, 0}, page.materials.back().blend = {1, 4, 5, 5};
    Pane w = pane(files::WINDOW, "window", 0, 0, 100, 100, 2), q = pane(files::PICTURE, "own", 0, 0, 100, 100, 3);
    w.frames = {{2, 0}, {2, 1}, {2, 2}, {2, 4}}, q.uv.push_back(q.uv[0]);
    w.inside = {q}, page.root.inside.push_back(w), page.groups = {{"Group", {"window", "own"}}};
    files::Moves v;
    v.frames = 10, v.loop = false, v.textures = {"ball.tpl"};
    v.moves = {{"window", false, {{kind("RLPA"), {{0, 0, {{0, 0, 0}, {10, 5, 0}}}}}, {kind("RLVI"), {{0, 0, {{0, 1, 0}}}}}, {kind("RLVC"), {{0, 16, {{0, 9, 0}}}}}}},
               {"own", true, {{kind("RLTS"), {{0, 1, {{0, 0, 0}, {5, 2, 0}}}}}, {kind("RLTP"), {{0, 0, {{0, 0, 0}}}}}, {kind("RLMC"), {{0, 5, {{0, 9, 0}}}}}}}};
    const std::vector<uint8_t> layout = files::write_layout(page), motion = files::write_moves(v), font = m.art.text->file;
    /* Numbers aren't checked: a position that isn't one gives a wrong picture, which the model would stop at */
    gx::gx_set_driver(no_gpu());
    const auto wait = [] { GXFlush(); };
    may_stop = true;
    struct Count { unsigned opened = 0, refused = 0; } counts[3];
    std::map<std::string, int> reasons;
    /* Opens the three files, moves, draws. False: refused, with a reason */
    const auto run = [&](const std::vector<uint8_t>* files[3]) {
        Exact a(*files[0]), b(*files[1]), c(*files[2]);
        for (BridgeFile& f : m.art.list) if (!strcmp(f.name, "text.brfnt")) f.data = c.p;
        if (setjmp(back_to)) return false;
        void* const l = b_layout(a.p);
        void* const move = b_animation(l, b.p);
        for (float t : {0.0f, 3.0f, 10.0f}) b_frame(move, t), b_calculate(l, t != 0), b_draw(l, 456);
        wait();
        b_free(l);
        return true;
    };
    const std::vector<uint8_t>* good[3] = {&layout, &motion, &font};
    CHECK(run(good));
    std::mt19937 rng(seed);
    const auto attempt = [&](int which, const std::vector<uint8_t>& bad) {
        const std::vector<uint8_t>* f[3] = {good[0], good[1], good[2]};
        f[which] = &bad;
        stopped.clear(), alarm(5);
        if (run(f)) { counts[which].opened++; return; }
        counts[which].refused++;
        CHECK(!stopped.empty());
        reasons[stopped.substr(stopped.find(": ") + 2)]++;
        GXInit(m.fifo, sizeof m.fifo);               /* a draw may have been left half done */
    };
    for (int which = 0; which < 3; which++) {
        const std::vector<uint8_t>& from = *good[which];
        for (size_t n = 16; n < from.size(); n += which == 2 ? 37 : 11) {      /* cut short, and the header says so */
            std::vector<uint8_t> bad(from.begin(), from.begin() + (long)n);
            const uint32_t size = (uint32_t)n;
            memcpy(&bad[8], &size, 4);
            const unsigned before = counts[which].refused;
            attempt(which, bad);
            CHECK(counts[which].refused == before + 1);
        }
        for (int i = 0; i < 2500; i++) {
            std::vector<uint8_t> bad = from;
            for (unsigned k = 1 + rng() % 3; k; k--) {
                size_t at = rng() % bad.size();
                if (at >= 8 && at < 12) at += 4;     /* a wrong length in the header can't be noticed here */
                static const uint8_t likely[] = {0, 1, 0xFF, 0x7F, 0x80};
                bad[at] = rng() % 3 ? (uint8_t)rng() : likely[rng() % 5];
            }
            attempt(which, bad);
        }
    }
    static const char* const names[] = {"layouts", "moves", "fonts"};
    for (int i = 0; i < 3; i++) printf("  %s: %u refused, %u harmless\n", names[i], counts[i].refused, counts[i].opened);
    printf("  %zu reasons\n", reasons.size());
    if (getenv("GX_LOG")) for (const auto& r : reasons) printf("    %5d %s\n", r.second, r.first.c_str());

    /* a texture that is missing, isn't one, or has no record */
    const auto texture = [&](const char* name, void* data) {
        for (BridgeFile& f : m.art.list) if (!strcmp(f.name, "text.brfnt")) f.data = m.art.text->file.data();
        BridgeFile* one = nullptr;
        for (BridgeFile& f : m.art.list) if (!strcmp(f.name, name)) one = &f;
        void* const was = one->data;
        one->data = data, stopped.clear();
        if (!setjmp(back_to)) b_free(b_layout(layout.data()));
        one->data = was;
        printf("  %s\n", stopped.c_str());
        CHECK(!stopped.empty());
    };
    Art fresh;                                       /* its files have not been opened */
    b_archive(m.art.list.data(), (int)m.art.list.size());
    std::vector<uint8_t> other = fresh.corner->tpl, bare = fresh.corner->tpl;
    other[0]++, bare[bare.size() - 64]++;
    texture("corner.tpl", nullptr), texture("corner.tpl", other.data()), texture("corner.tpl", bare.data());
    may_stop = false, alarm(0);
}

/* ---- what a full menu costs ---- */
double now_us() { return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void cost() {
    Machine m(false);
    m.c.m.on_draw = nullptr;
    files::Layout l = start(m.art);
    l.materials = {plain("window", {{CORNER, REPEAT, REPEAT}}), plain("photo", {{PHOTO}}), plain("ball", {{BALL}}), plain("two", {{PHOTO}, {GRAY}}), plain("text"), plain("mapped")};
    l.materials[5].black = {80, 0, 0, 0}, l.materials[5].white = {255, 255, 200, 255};
    /* 100 panes: 10 groups of 1 plain pane, 1 window with four corners, 5 pictures and 3 texts, 170 characters a group's worth of 50 */
    int panes = 0, glyphs = 0;
    for (int i = 0; i < 10; i++) {
        Pane g = pane(files::PANE, ("Group" + std::to_string(i)).c_str(), -240 + (float)(i % 5) * 120, 100 - (float)(i / 5) * 200, 110, 190);
        Pane w = pane(files::WINDOW, ("Win" + std::to_string(i)).c_str(), 0, 0, 110, 190, 1);
        w.frames = {{0, 0}, {0, 1}, {0, 2}, {0, 4}};
        g.inside.push_back(w);
        for (int k = 0; k < 5; k++) g.inside.push_back(pane(files::PICTURE, ("Pic" + std::to_string(i * 5 + k)).c_str(), -40 + (float)k * 20, 60, 18, 18, 1 + k % 3));
        for (auto& p : g.inside) if (p.material == 3) p.uv.push_back(p.uv[0]);
        static const char16_t* const lines[3] = {u"NEW GAME 12", u"STARS: 120\nCOINS: 99", u"PRESS A TO GO ON"};
        for (int k = 0; k < 3; k++) g.inside.push_back(text(("Txt" + std::to_string(i * 3 + k)).c_str(), 0, 20 - (float)k * 40, 108, 36, 4 + k % 2, lines[k], 7, 11));
        for (const auto& p : g.inside) for (char16_t c : p.text) glyphs += c != '\n';
        panes += 1 + (int)g.inside.size();
        l.root.inside.push_back(g);
    }
    while (glyphs < 500) l.root.inside[(size_t)(glyphs % 10)].inside.back().text += u'X', glyphs++;
    const std::vector<uint8_t> file = files::write_layout(l);
    void* const layout = b_layout(file.data());
    printf("  %d panes, %d glyphs, a file of %zu bytes. Opened it takes %u blocks, %u bytes with 8-byte pointers\n", panes, glyphs, file.size(), b_blocks(), b_bytes());
    CHECK(panes == 100 && glyphs == 500);
    b_calculate(layout, 0), b_draw(layout, 456), m.done();
    gx::gx_stats = gx::Stats{};
    const uint64_t words = m.c.words_run;
    b_draw(layout, 456), m.done();
    const gx::Stats s = gx::gx_stats;
    printf("  one frame: %u GXBegin, %u draws, %u vertices, %u bytes of push buffer, %u of ring; %u TEV and %u vertex programs looked up, %u made\n",
           (unsigned)s.draws, Machine::draws(), (unsigned)s.vertices, (unsigned)(m.c.words_run - words) * 4, (unsigned)s.ring_bytes,
           (unsigned)(s.tev_hits + s.tev_misses), (unsigned)(s.vp_hits + s.vp_misses), (unsigned)(s.tev_misses + s.vp_misses));
    CHECK(s.dropped == 0);

    /* Time on this computer: only to compare with each other. The driver without the model behind it */
    gx::gx_set_driver(no_gpu());
    const auto best = [](const std::function<void()>& f) {
        double t = 1e9;
        for (int i = 0; i < 300; i++) { const double a = now_us(); f(), GXFlush(); t = std::min(t, now_us() - a); }
        return t;
    };
    const double calculate = best([&] { b_calculate(layout, 0); }), whole = best([&] { b_draw(layout, 456); });
    printf("  on this computer, best of 300: matrices and animation %.0f us, drawing %.0f us\n", calculate, whole);

    /* The 500 glyphs alone, through GX: as the Wii's code sends them, and gathered */
    const auto vertex = [](float x, float y) { GXPosition3f32(x, y, 0), GXColor4u8(255, 255, 255, 255); };
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT), GXSetVtxDesc(GX_VA_CLR0, GX_DIRECT), GXSetVtxDesc(GX_VA_TEX0, GX_DIRECT);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0), GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
    const auto quads = [&](int each, bool shorts) {
        GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, shorts ? GX_U16 : GX_F32, shorts ? 15 : 0);
        for (int i = 0; i < 500; i += each) {
            const int n = std::min(each, 500 - i);
            GXBegin(GX_QUADS, GX_VTXFMT0, (u16)(n * 4));
            for (int k = 0; k < n * 4; k++) {
                vertex((float)(k & 1), (float)(k >> 1 & 1));
                if (shorts) GXTexCoord2u16((u16)(k * 100), 5);
                else GXTexCoord2f32((float)k * 0.01f, 0.5f);
            }
        }
    };
    const double before = best([&] { quads(1, true); }), floats = best([&] { quads(1, false); }), after = best([&] { quads(32, false); });
    printf("  500 glyphs through GX: %.1f us one by one with 16-bit coordinates, %.1f us with floats, %.1f us in groups of 32\n", before, floats, after);
    CHECK(after < before);
    b_free(layout);
}

const struct { const char* name; void (*f)(); } kTests[] = {
    {"sizes", sizes}, {"panes", panes}, {"windows", windows}, {"materials", materials}, {"texts", texts}, {"tags", tags}, {"moves", moves},
    {"setups", setups}, {"j2d", j2d}, {"broken", broken}, {"cost", cost}};

} /* namespace */

int main(int argc, char** argv) {
    std::vector<std::string> only;
    b_stop = stop;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--seed" && i + 1 < argc) seed = (uint32_t)atoi(argv[++i]);
        else if (a == "--pictures" && i + 1 < argc) pictures = argv[++i];
        else only.push_back(a);
    }
    for (const auto& t : kTests) {
        bool run = only.empty() && strcmp(t.name, "cost");      /* run.py runs that one in a program without sanitizers */
        for (const auto& o : only) run |= o == t.name;
        if (!run) continue;
        printf("%s\n", t.name);
        fflush(stdout);
        for (int i = 0; i < 7; i++) noted[i] = gx::gx_note_count(kNotes[i]);
        t.f();
    }
    printf("all passed\n");
    return 0;
}
