#include "splash_simple.h"

namespace gxb {
namespace {

// Original 5x7 glyphs (row 8 holds descenders), drawn by hand for Galaxy-Box; not taken from any
// existing font file. ASCII 0x20 to 0x7E, one byte per row, bit 4 is the leftmost pixel. Each sits
// in an 8x8 cell, one pixel in from the left.
const uint8_t kFont[95][8] = {
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},  // space
    {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04, 0x00},  // !
    {0x0A, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00},  // "
    {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A, 0x00},  // #
    {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04, 0x00},  // $
    {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03, 0x00},  // %
    {0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D, 0x00},  // &
    {0x04, 0x04, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00},  // '
    {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02, 0x00},  // (
    {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08, 0x00},  // )
    {0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00, 0x00},  // *
    {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00, 0x00},  // +
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x04, 0x08},  // ,
    {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00, 0x00},  // -
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C, 0x00},  // .
    {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00, 0x00},  // /
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E, 0x00},  // 0
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E, 0x00},  // 1
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F, 0x00},  // 2
    {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E, 0x00},  // 3
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02, 0x00},  // 4
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E, 0x00},  // 5
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E, 0x00},  // 6
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08, 0x00},  // 7
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E, 0x00},  // 8
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C, 0x00},  // 9
    {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00, 0x00},  // :
    {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x04, 0x08, 0x00},  // ;
    {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02, 0x00},  // <
    {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00, 0x00},  // =
    {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08, 0x00},  // >
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04, 0x00},  // ?
    {0x0E, 0x11, 0x17, 0x15, 0x17, 0x10, 0x0F, 0x00},  // @
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11, 0x00},  // A
    {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E, 0x00},  // B
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E, 0x00},  // C
    {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C, 0x00},  // D
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F, 0x00},  // E
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10, 0x00},  // F
    {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F, 0x00},  // G
    {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11, 0x00},  // H
    {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E, 0x00},  // I
    {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C, 0x00},  // J
    {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11, 0x00},  // K
    {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F, 0x00},  // L
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11, 0x00},  // M
    {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x00},  // N
    {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E, 0x00},  // O
    {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10, 0x00},  // P
    {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D, 0x00},  // Q
    {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11, 0x00},  // R
    {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E, 0x00},  // S
    {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x00},  // T
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E, 0x00},  // U
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04, 0x00},  // V
    {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A, 0x00},  // W
    {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11, 0x00},  // X
    {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04, 0x00},  // Y
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F, 0x00},  // Z
    {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E, 0x00},  // [
    {0x00, 0x10, 0x08, 0x04, 0x02, 0x01, 0x00, 0x00},  // backslash
    {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E, 0x00},  // ]
    {0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00},  // ^
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F},  // _
    {0x08, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00},  // `
    {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F, 0x00},  // a
    {0x10, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x1E, 0x00},  // b
    {0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E, 0x00},  // c
    {0x01, 0x01, 0x0F, 0x11, 0x11, 0x11, 0x0F, 0x00},  // d
    {0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E, 0x00},  // e
    {0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08, 0x00},  // f
    {0x00, 0x00, 0x0F, 0x11, 0x11, 0x0F, 0x01, 0x0E},  // g
    {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11, 0x00},  // h
    {0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E, 0x00},  // i
    {0x02, 0x00, 0x06, 0x02, 0x02, 0x02, 0x12, 0x0C},  // j
    {0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12, 0x00},  // k
    {0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E, 0x00},  // l
    {0x00, 0x00, 0x1A, 0x15, 0x15, 0x15, 0x15, 0x00},  // m
    {0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11, 0x00},  // n
    {0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E, 0x00},  // o
    {0x00, 0x00, 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10},  // p
    {0x00, 0x00, 0x0F, 0x11, 0x11, 0x0F, 0x01, 0x01},  // q
    {0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10, 0x00},  // r
    {0x00, 0x00, 0x0F, 0x10, 0x0E, 0x01, 0x1E, 0x00},  // s
    {0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06, 0x00},  // t
    {0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D, 0x00},  // u
    {0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04, 0x00},  // v
    {0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A, 0x00},  // w
    {0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x00},  // x
    {0x00, 0x00, 0x11, 0x11, 0x11, 0x0F, 0x01, 0x0E},  // y
    {0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F, 0x00},  // z
    {0x02, 0x04, 0x04, 0x08, 0x04, 0x04, 0x02, 0x00},  // {
    {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x00},  // |
    {0x08, 0x04, 0x04, 0x02, 0x04, 0x04, 0x08, 0x00},  // }
    {0x00, 0x00, 0x08, 0x15, 0x02, 0x00, 0x00, 0x00},  // ~
};

const uint32_t kBack = 0x000000;
const uint32_t kWhite = 0xF0F0F0;
const uint32_t kGrey = 0x8A93A0;
const uint32_t kGreen = 0x4CD964;
const uint32_t kFrame = 0x5A6470;
const uint32_t kTrough = 0x14181C;
const uint32_t kRed = 0xFF5040;

const int32_t kMaxSide = 4096;
const int32_t kMaxText = 1024;  // longer strings are cut, so a missing terminator can't run away

struct Screen {
    uint8_t* base;
    uint32_t pitch;
    int32_t width, height;
};

struct Layout {
    int32_t left, top, safe_w, safe_h, bottom;
    int32_t unit;  // body text scale: 2 at 640x480
    int32_t footer_y, bar_y, bar_h, percent_y;
};

bool open_screen(const SplashTarget& t, Screen& s) {
    if (!t.pixels || (t.pitch & 3u) || (reinterpret_cast<uintptr_t>(t.pixels) & 3u)) return false;
    uint32_t w = t.width, h = t.height;
    if (w > t.pitch / 4) w = t.pitch / 4;
    if (w > kMaxSide) w = kMaxSide;
    if (h > kMaxSide) h = kMaxSide;
    s.base = reinterpret_cast<uint8_t*>(t.pixels);
    s.pitch = t.pitch;
    s.width = static_cast<int32_t>(w);
    s.height = static_cast<int32_t>(h);
    return w != 0 && h != 0;
}

Layout make_layout(const Screen& s) {
    Layout l;
    l.left = (s.width * 8 + 99) / 100;  // TV-safe margin, 8%
    l.top = (s.height * 8 + 99) / 100;
    l.safe_w = s.width - 2 * l.left;
    l.safe_h = s.height - 2 * l.top;
    l.bottom = l.top + l.safe_h;
    int32_t ux = s.width / 320, uy = s.height / 240;
    l.unit = ux < uy ? ux : uy;
    if (l.unit < 1) l.unit = 1;
    l.footer_y = l.bottom - 18 * l.unit;
    l.bar_y = l.top + l.safe_h * 58 / 100;
    l.bar_h = 12 * l.unit;
    l.percent_y = l.bar_y + l.bar_h + 4 * l.unit;
    return l;
}

// The only function that touches the buffer. volatile keeps the compiler from turning the loop into
// a memset call or into narrower or wider stores.
void fill(const Screen& s, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    int32_t x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int32_t x1 = x + w > s.width ? s.width : x + w;
    int32_t y1 = y + h > s.height ? s.height : y + h;
    for (int32_t row = y0; row < y1; ++row) {
        volatile uint32_t* p = reinterpret_cast<volatile uint32_t*>(s.base + static_cast<uintptr_t>(row) * s.pitch);
        for (int32_t col = x0; col < x1; ++col) p[col] = color;
    }
}

// Draws n characters. With opaque set, the cell background is written too, in the same pass.
void draw_chars(const Screen& s, int32_t x, int32_t y, int32_t scale, const char* text, int32_t n,
                uint32_t color, bool opaque) {
    for (int32_t i = 0; i < n; ++i, x += 8 * scale) {
        uint32_t c = static_cast<uint8_t>(text[i]);
        if (c == '\t' || c == '\r' || c == '\n') c = ' ';
        if (c < 0x20 || c > 0x7E) c = '?';
        for (int32_t row = 0; row < 8; ++row) {
            uint32_t bits = static_cast<uint32_t>(kFont[c - 0x20][row]) << 2;
            for (int32_t col = 0; col < 8; ++col) {
                bool on = (bits & (0x80u >> col)) != 0;
                if (on || opaque) fill(s, x + col * scale, y + row * scale, scale, scale, on ? color : kBack);
            }
        }
    }
}

int32_t text_length(const char* text) {
    int32_t n = 0;
    if (text)
        while (n < kMaxText && text[n]) ++n;
    return n;
}

// Takes the next word-wrapped line of at most cols characters from [p, end).
bool next_line(const char*& p, const char* end, int32_t cols, const char*& line, int32_t& n) {
    if (p >= end) return false;
    line = p;
    int32_t left = static_cast<int32_t>(end - p);
    int32_t i = 0;
    while (i < cols && i < left && p[i] != '\n') ++i;
    if (i == left) {
        n = i;
        p = end;
    } else if (p[i] == '\n' || p[i] == ' ') {
        n = i;
        p += i + 1;
    } else {
        int32_t space = i - 1;
        while (space > 0 && p[space] != ' ') --space;
        n = space > 0 ? space : i;  // a word longer than the line is split
        p += space > 0 ? space + 1 : i;
        while (p < end && *p == ' ') ++p;
    }
    while (n > 0 && line[n - 1] == ' ') --n;
    return true;
}

int32_t columns(const Layout& l, int32_t scale) {
    int32_t cols = l.safe_w / (8 * scale);
    return cols < 1 ? 1 : cols;
}

int32_t count_lines(const char* text, int32_t length, int32_t cols) {
    const char* p = text;
    const char* line = nullptr;
    int32_t n = 0, count = 0;
    while (next_line(p, text + length, cols, line, n)) ++count;
    return count;
}

// Centered, wrapped text of at most max_lines lines; "..." marks anything cut off.
void draw_text(const Screen& s, const Layout& l, int32_t y, int32_t scale, const char* text,
               int32_t length, int32_t max_lines, uint32_t color) {
    int32_t cols = columns(l, scale);
    const char* p = text;
    const char* end = text + length;
    const char* line = nullptr;
    int32_t n = 0;
    for (int32_t i = 0; i < max_lines && next_line(p, end, cols, line, n); ++i, y += 10 * scale) {
        bool cut = i == max_lines - 1 && p < end;
        int32_t dots = cut ? (cols < 3 ? cols : 3) : 0;
        if (n > cols - dots) n = cols - dots;
        int32_t x = l.left + (l.safe_w - (n + dots) * 8 * scale) / 2;
        draw_chars(s, x, y, scale, line, n, color, false);
        draw_chars(s, x + n * 8 * scale, y, scale, "...", dots, color, false);
    }
}

int32_t append(char* out, int32_t at, const char* text) {
    while (*text) out[at++] = *text++;
    return at;
}

// Writes value in decimal, or "?" for 0 (not known yet). At most 10 characters.
int32_t append_number(char* out, int32_t at, uint32_t value) {
    if (value == 0) return append(out, at, "?");
    char digits[10];
    int32_t n = 0;
    for (; value; value /= 10) digits[n++] = static_cast<char>('0' + value % 10);
    while (n) out[at++] = digits[--n];
    return at;
}

void draw_footer(const Screen& s, const Layout& l, const SplashState& state) {
    char line[48];
    int32_t n = append(line, 0, "CPU ");
    n = append_number(line, n, state.cpu_mhz);
    n = append(line, n, " MHz   RAM ");
    n = append_number(line, n, state.memory_mb);
    n = append(line, n, " MB");
    draw_text(s, l, l.footer_y, l.unit, line, n, 1, kGrey);
    int32_t version = text_length(state.version);
    if (version) draw_text(s, l, l.footer_y - 11 * l.unit, l.unit, state.version, version, 1, kGrey);
}

void draw_bar(const Screen& s, const Layout& l, int32_t progress) {
    if (progress < 0) progress = 0;
    if (progress > 1000) progress = 1000;

    // Frame, gap, then the track; drawn as separate pieces so no pixel is written twice.
    int32_t b = l.unit;
    int32_t x = l.left, y = l.bar_y, w = l.safe_w, h = l.bar_h;
    if (w > 4 * b) {
        fill(s, x, y, w, b, kFrame);
        fill(s, x, y + h - b, w, b, kFrame);
        fill(s, x, y + b, b, h - 2 * b, kFrame);
        fill(s, x + w - b, y + b, b, h - 2 * b, kFrame);
        fill(s, x + b, y + b, w - 2 * b, b, kBack);
        fill(s, x + b, y + h - 2 * b, w - 2 * b, b, kBack);
        fill(s, x + b, y + 2 * b, b, h - 4 * b, kBack);
        fill(s, x + w - 2 * b, y + 2 * b, b, h - 4 * b, kBack);
        int32_t track = w - 4 * b;
        int32_t done = track * progress / 1000;
        fill(s, x + 2 * b, y + 2 * b, done, h - 4 * b, kGreen);
        fill(s, x + 2 * b + done, y + 2 * b, track - done, h - 4 * b, kTrough);
    }

    // Right-aligned in four cells so shorter numbers erase longer ones. Rounds down: 100% means done.
    int32_t percent = progress / 10;
    char text[4];
    text[0] = percent >= 100 ? '1' : ' ';
    text[1] = percent >= 10 ? static_cast<char>('0' + percent / 10 % 10) : ' ';
    text[2] = static_cast<char>('0' + percent % 10);
    text[3] = '%';
    draw_chars(s, l.left + (l.safe_w - 32 * l.unit) / 2, l.percent_y, l.unit, text, 4, kWhite, true);
}

}  // namespace

void splash_draw(const SplashTarget& target, const SplashState& state) {
    Screen s;
    if (!open_screen(target, s)) return;
    Layout l = make_layout(s);
    fill(s, 0, 0, s.width, s.height, kBack);

    int32_t title_scale = 3 * l.unit;
    while (title_scale > 1 && 80 * title_scale > l.safe_w) --title_scale;
    int32_t title_y = l.top + l.safe_h / 16;
    draw_text(s, l, title_y, title_scale, "GALAXY-BOX", 10, 1, kWhite);
    draw_footer(s, l, state);

    int32_t step = text_length(state.step);
    int32_t error = text_length(state.error);
    if (!error) {
        // Two lines ending just above the bar.
        int32_t lines = step ? count_lines(state.step, step, columns(l, l.unit)) : 0;
        if (lines > 2) lines = 2;
        draw_text(s, l, l.bar_y - (10 * lines + 4) * l.unit, l.unit, state.step, step, lines, kWhite);
        draw_bar(s, l, state.progress);
        return;
    }

    int32_t head_y = title_y + 8 * title_scale + 8 * l.unit;
    int32_t rule_y = head_y + 18 * l.unit;
    draw_text(s, l, head_y, 2 * l.unit, "ERROR", 5, 1, kRed);
    fill(s, l.left, rule_y, l.safe_w, l.unit, kRed);

    int32_t step_y = l.footer_y - 25 * l.unit;
    if (step) draw_text(s, l, step_y, l.unit, state.step, step, 1, kGrey);

    // The largest size that shows the whole message.
    int32_t area_y = rule_y + 6 * l.unit;
    int32_t area_h = step_y - 4 * l.unit - area_y;
    int32_t scale = l.unit + l.unit / 2;
    int32_t lines = count_lines(state.error, error, columns(l, scale));
    while (scale > 1 && lines * 10 * scale > area_h) {
        --scale;
        lines = count_lines(state.error, error, columns(l, scale));
    }
    int32_t fit = area_h / (10 * scale);
    if (lines > fit) lines = fit;
    if (lines > 0) draw_text(s, l, area_y + (area_h - lines * 10 * scale) / 2, scale, state.error, error, lines, kWhite);
}

void splash_line(const SplashTarget& target, int32_t y, int32_t scale, const char* text) {
    Screen s;
    if (!open_screen(target, s)) return;
    const int32_t n = text_length(text);
    draw_chars(s, (s.width - n * 8 * scale) / 2, y, scale, text, n, kWhite, true);
}

void splash_draw_progress(const SplashTarget& target, const SplashState& state) {
    Screen s;
    if (text_length(state.error) || !open_screen(target, s)) return;
    draw_bar(s, make_layout(s), state.progress);
}

}  // namespace gxb
