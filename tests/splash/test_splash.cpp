// Host harness for src/port/splash_simple.cpp. Run through test_splash.py.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "splash_simple.h"

using gxb::SplashState;
using gxb::SplashTarget;

static int failures = 0;
#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            ++failures;                                   \
            printf("FAIL line %d: " #cond " ", __LINE__); \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
        }                                                 \
    } while (0)

static const uint32_t kPoison = 0xA5A5A5A5u;
static const size_t kGuard = 4096;  // words on each side

// A heap block of exactly guard + image + guard, so ASan sees anything further out.
struct Buffer {
    uint32_t width, height, pitch_words;
    std::vector<uint32_t> words;
    Buffer(uint32_t w, uint32_t h, uint32_t pad)
        : width(w), height(h), pitch_words(w + pad), words(2 * kGuard + size_t(w + pad) * h, kPoison) {}
    SplashTarget target() { return {words.data() + kGuard, width, height, pitch_words * 4}; }
    uint32_t at(uint32_t x, uint32_t y) const { return words[kGuard + size_t(y) * pitch_words + x]; }
    bool guards_ok() const {
        for (size_t i = 0; i < kGuard; ++i)
            if (words[i] != kPoison || words[words.size() - 1 - i] != kPoison) return false;
        for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = width; x < pitch_words; ++x)
                if (at(x, y) != kPoison) return false;
        return true;
    }
    // Every visible pixel was written.
    bool covered() const {
        for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x)
                if (at(x, y) == kPoison) return false;
        return true;
    }
};

// Pixels of one color inside a band of rows.
static size_t count(const Buffer& b, uint32_t color, uint32_t y0 = 0, uint32_t y1 = 0xFFFFFFFFu) {
    size_t n = 0;
    for (uint32_t y = y0; y < b.height && y < y1; ++y)
        for (uint32_t x = 0; x < b.width; ++x) n += b.at(x, y) == color;
    return n;
}

static bool in_safe_area(const Buffer& b) {
    uint32_t mx = b.width * 8 / 100, my = b.height * 8 / 100;
    for (uint32_t y = 0; y < b.height; ++y)
        for (uint32_t x = 0; x < b.width; ++x)
            if (b.at(x, y) != 0 && (x < mx || x >= b.width - mx || y < my || y >= b.height - my)) return false;
    return true;
}

static void save(const Buffer& b, const std::string& dir, const char* name) {
    FILE* f = fopen((dir + "/" + name + ".raw").c_str(), "wb");
    if (!f) {
        CHECK(false, "cannot write %s", name);
        return;
    }
    fwrite(&b.width, 4, 1, f);
    fwrite(&b.height, 4, 1, f);
    for (uint32_t y = 0; y < b.height; ++y)
        fwrite(&b.words[kGuard + size_t(y) * b.pitch_words], 4, b.width, f);
    fclose(f);
}

static void exercise(uint32_t w, uint32_t h, uint32_t pad, const SplashState& state, const char* tag) {
    Buffer full(w, h, pad);
    gxb::splash_draw(full.target(), state);
    CHECK(full.guards_ok(), "%s %ux%u", tag, w, h);
    CHECK(full.covered(), "%s %ux%u", tag, w, h);
    const int32_t steps[] = {INT32_MIN, -1, 0, 1, 99, 100, 500, 999, 1000, 1001, INT32_MAX};
    Buffer partial(w, h, pad);
    gxb::splash_draw(partial.target(), state);
    for (int32_t p : steps) {
        SplashState s = state;
        s.progress = p;
        gxb::splash_draw_progress(partial.target(), s);
        Buffer fresh(w, h, pad);
        gxb::splash_draw(fresh.target(), s);
        CHECK(partial.words == fresh.words, "%s %ux%u progress %d", tag, w, h, p);
    }
    CHECK(partial.guards_ok(), "%s %ux%u partial", tag, w, h);
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string out = argv[1];

    const SplashState normal = {"Checking files: part 2 of 3", 427, "Galaxy-Box 0.1.0-dev", 733, 64, nullptr};
    const SplashState error = {"Finding the pack", 250, "Galaxy-Box 0.1.0-dev", 1400, 128,
                               "Part galaxy.gxp.2 is missing or short.\nCopy it to the game folder again."};
    std::string long_text;
    for (int i = 0; i < 300; ++i) long_text += "very long message ";
    const std::string one_word(5000, 'W');
    std::string bytes;
    for (int c = 1; c < 256; ++c) bytes += char(c);

    struct Case {
        const char* tag;
        SplashState state;
    };
    const Case cases[] = {
        {"normal", normal},
        {"error", error},
        {"nulls", {nullptr, 0, nullptr, 0, 0, nullptr}},
        {"empty", {"", 1, "", 1, 1, ""}},
        {"long", {long_text.c_str(), 5000, long_text.c_str(), 0xFFFFFFFFu, 0xFFFFFFFFu, nullptr}},
        {"long-error", {one_word.c_str(), -5, one_word.c_str(), 0, 0, long_text.c_str()}},
        {"one-word", {one_word.c_str(), 3, "v", 1, 1, one_word.c_str()}},
        {"bytes", {bytes.c_str(), 3, bytes.c_str(), 1, 1, bytes.c_str()}},
        {"newlines", {"\n\n\n", 3, "\n", 1, 1, "\n\n   \n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\nx"}},
    };
    const uint32_t sizes[][3] = {{640, 480, 0}, {720, 480, 16}, {641, 479, 3}, {320, 240, 1}, {1280, 720, 0},
                                 {1, 1, 0},     {1, 480, 2},    {640, 1, 0},   {17, 13, 5},   {97, 33, 0},
                                 {200, 600, 0}, {640, 100, 0}};
    for (const Case& c : cases)
        for (const auto& s : sizes) exercise(s[0], s[1], s[2], c.state, c.tag);

    // Inputs that must draw nothing.
    Buffer none(64, 64, 0);
    const std::vector<uint32_t> before = none.words;
    SplashTarget good = none.target();
    const SplashTarget bad[] = {{nullptr, 64, 64, 256},
                                {good.pixels, 0, 64, 256},
                                {good.pixels, 64, 0, 256},
                                {good.pixels, 64, 64, 0},
                                {good.pixels, 64, 64, 255},
                                {reinterpret_cast<uint32_t*>(reinterpret_cast<char*>(good.pixels) + 1), 32, 32, 256}};
    for (const SplashTarget& t : bad) {
        gxb::splash_draw(t, normal);
        gxb::splash_draw_progress(t, normal);
    }
    CHECK(none.words == before, "bad target wrote");

    // Width larger than the pitch is cut to the pitch.
    Buffer narrow(64, 64, 0);
    SplashTarget wide = narrow.target();
    wide.width = 0xFFFFFFFFu;
    gxb::splash_draw(wide, normal);
    CHECK(narrow.guards_ok() && narrow.covered(), "width over pitch");

    // Huge sizes are capped at 4096.
    Buffer tall(16, 4096, 0);
    SplashTarget huge = tall.target();
    huge.height = 0xFFFFFFFFu;
    gxb::splash_draw(huge, error);
    CHECK(tall.guards_ok() && tall.covered(), "height cap");

    // The partial redraw leaves everything but the bar and percentage alone.
    Buffer only(640, 480, 0);
    gxb::splash_draw_progress(only.target(), normal);
    size_t written = 640 * 480 - count(only, kPoison);
    CHECK(written > 1000 && written < 640 * 480 / 10, "partial wrote %zu", written);
    Buffer untouched(640, 480, 0);
    gxb::splash_draw_progress(untouched.target(), error);
    CHECK(count(untouched, kPoison) == 640 * 480, "partial drew on error screen");

    // What ends up on screen at 640x480 and 720x480.
    for (uint32_t w : {640u, 720u}) {
        for (const Case& c : cases) {
            Buffer b(w, 480, 7);
            gxb::splash_draw(b.target(), c.state);
            CHECK(in_safe_area(b), "%s at %u leaves the safe area", c.tag, w);
            CHECK(count(b, 0xF0F0F0, 38, 130) > 500, "%s: title missing", c.tag);
            CHECK(count(b, 0x8A93A0, 360, 442) > 100, "%s: footer missing", c.tag);
        }
    }
    Buffer n(640, 480, 0), e(640, 480, 0);
    gxb::splash_draw(n.target(), normal);
    gxb::splash_draw(e.target(), error);
    CHECK(count(n, 0x4CD964) > 500 && count(n, 0xFF5040) == 0, "normal colors");
    CHECK(count(n, 0xF0F0F0, 200, 300) > 500, "step text missing");
    CHECK(count(e, 0x4CD964) == 0 && count(e, 0xFF5040) > 500, "error colors");
    CHECK(count(e, 0xF0F0F0, 170, 350) > 2000, "error message missing");
    save(n, out, "normal");
    save(e, out, "error");

    SplashState s = {"Starting", 1000, "Galaxy-Box 0.1.0-dev", 0, 0, nullptr};
    gxb::splash_draw(n.target(), s);
    save(n, out, "unknown-full");
    s.error = long_text.c_str();
    gxb::splash_draw(e.target(), s);
    save(e, out, "long-error");

    // Font sheet for looking at the glyphs: every printable character through the public interface.
    std::string sheet;
    for (int c = 0x20; c <= 0x7E; ++c) {
        sheet += char(c);
        if ((c - 0x20) % 16 == 15) sheet += '\n';
    }
    sheet += "\nThe quick brown fox jumps\nover the lazy dog. 0123456789";
    s.error = sheet.c_str();
    gxb::splash_draw(e.target(), s);
    save(e, out, "font");

    printf("%s\n", failures ? "harness: FAILED" : "harness: all checks passed");
    return failures != 0;
}
