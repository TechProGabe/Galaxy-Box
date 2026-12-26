// SPDX-License-Identifier: GPL-3.0-or-later
//
// Xbox controls in the game's own prompts (U07), see gxb/prompts.h. The art is ours (tools/make_art.py, make_game_prompts()). Each
// picture takes the room of the game's own: nothing is allocated, and a character keeps its width, so no line of text gets longer.
//
// Who calls: src/sdk/layout/prompts.cpp, for the font, the layouts and the messages, when each has been loaded.
#include "gxb/prompts.h"

#include "../assets/game_prompts.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/texture.h"
#include "sdk/dvd/archive.h"  // unpack()

namespace {

// --- the art ---

enum Art {
#define P(name, width, height, bytes) ART_##name,
    GXB_GAME_PROMPT_LIST(P)
#undef P
    ART_COUNT
};
struct Packed {
    uint8_t width, height;
    uint16_t bytes;
};
constexpr Packed kArt[] = {
#define P(name, width, height, bytes) {width, height, bytes},
    GXB_GAME_PROMPT_LIST(P)
#undef P
};
constexpr uint8_t kBytes[] = {GXB_GAME_PROMPT_BYTES};
constexpr uint16_t kColors[] = {GXB_GAME_PROMPT_COLORS};
constexpr unsigned kColorCount = sizeof(kColors) / sizeof(kColors[0]);

// put(x, y, color as A4R4G4B4) for each texel. The unpacked pieces are on the stack, 2 KB.
template <typename Put>
bool each(Art art, Put put) {
    const uint8_t* from = kBytes;
    for (unsigned i = 0; i < art; ++i) from += kArt[i].bytes;
    const unsigned width = kArt[art].width, height = kArt[art].height, rows = GXB_GAME_PROMPT_PIECE / width;
    uint8_t piece[GXB_GAME_PROMPT_PIECE];
    for (unsigned y = 0; y < height; y += rows) {
        const unsigned here = height - y < rows ? height - y : rows, size = from[0] | from[1] << 8;
        if (gxb::arc::unpack(from + 2, size, piece, here * width) != here * width) return false;
        from += 2 + size;
        for (unsigned i = 0; i < here * width; ++i) put(i % width, y + i / width, kColors[piece[i] < kColorCount ? piece[i] : 0]);
    }
    return true;
}

// --- the texture that is drawn over ---

enum { kR5G6B5 = 0x05, kA4R4G4B4 = 0x04, kA8Y8 = 0x1A, kA4R4G4B4Linear = 0x1D, kA8Y8Linear = 0x20 };  // SET_TEXTURE_FORMAT_COLOR

struct Target {
    uint8_t* texels;
    unsigned width, height, pitch;  // pitch 0: in the NV2A's order

    uint16_t& at(unsigned x, unsigned y) const {
        unsigned i = 0;
        if (pitch) {
            i = y * (pitch / 2) + x;
        } else {
            for (unsigned bit = 1, to = 1; bit < width || bit < height; bit <<= 1) {
                if (bit < width) i |= x & bit ? to : 0, to <<= 1;
                if (bit < height) i |= y & bit ? to : 0, to <<= 1;
            }
        }
        return reinterpret_cast<uint16_t*>(texels)[i];
    }
};

unsigned format_of(const GxbTexture* t) { return t->nv_format >> 8 & 0xFF; }

bool open(const GxbTexture* t, Target* to) {
    if (!t || t->magic != GXB_TEX_MAGIC || !t->rt_gpu_address || t->width < t->src_width || t->height < t->src_height || t->levels != 1) return false;
    to->texels = static_cast<uint8_t*>(gxb_gpu_cached(t->rt_gpu_address));
    to->width = t->width, to->height = t->height;
    to->pitch = t->flags & GXB_TEX_LINEAR ? t->nv_control1 >> 16 : 0;
    const unsigned bytes = to->pitch ? to->pitch * to->height : to->width * to->height * 2;
    if (!to->pitch && (to->width & (to->width - 1) || to->height & (to->height - 1))) return false;
    return bytes <= t->pixel_size && (!to->pitch || to->pitch >= to->width * 2);
}

void close(const GxbTexture* t) { gxb_mem_cpu_wrote(gxb_gpu_cached(t->rt_gpu_address), t->pixel_size); }

// --- the hands with a Remote: a pad, with what is used beside it ---

enum Picture { kIconUp, kIconDown, kBallRest, kBallLeft, kBallRight, kBallForward, kBallPress, kTiltRest, kTiltLeft, kTiltRight, kSpinUp, kSpinDown };

struct Known {
    uint32_t name;  // gxb_prompts_name() of the file's
    Picture picture;
};
// The order of the pictures in an animation, and their times, stay the game's.
//
// One of the ball's is both "held upright" in the lesson about rolling and "the thumb is on A" in the one about jumping. Ours has A up
// there, and the other one of that pair, the thumb beside it, has A down: it is the same back and forth.
constexpr Known kKnown[] = {
    {0x048F4783, kIconUp},    {0x991A6ED4, kIconDown},                                 // A, that ends a page of text
    {0xD297A8B5, kBallLeft},  {0x5CD36FD6, kBallRight}, {0xE09E86B3, kBallForward},    // the ball: rolling
    {0x6BC4EEDC, kBallRest},  {0x08BA00B9, kBallRest},  {0xD5F5109A, kBallPress},      //   upright twice, the thumb beside A
    {0xC9F088D7, kBallRest},  {0xE0D7FBB0, kBallRest},                                 //   "raise it", which happens by itself here
    {0x00DC1DF6, kSpinUp},    {0x65828431, kSpinDown},  {0x3B4FF134, kSpinUp},         // shaking
    {0xC7DD1993, kTiltRest},  {0x487B5B78, kTiltRest},  {0xF5E8E915, kTiltLeft}, {0xFCA0BE7A, kTiltRight},  // the ray
};

uint16_t over(uint16_t below, uint16_t color) {  // A4R4G4B4 on R5G6B5
    const unsigned a = color >> 12, b = 15 - a;
    const unsigned red = ((color >> 8 & 15) * 31 + 7) / 15, green = ((color >> 4 & 15) * 63 + 7) / 15, blue = ((color & 15) * 31 + 7) / 15;
    return static_cast<uint16_t>(((below >> 11) * b + red * a + 7) / 15 << 11 | ((below >> 5 & 63) * b + green * a + 7) / 15 << 5 |
                                 ((below & 31) * b + blue * a + 7) / 15);
}

enum Turn { kLeft, kRight, kUp };  // the arrow points left in the art

bool stamp(const Target& to, Art art, unsigned left, unsigned top, Turn turn = kLeft) {
    const unsigned last = kArt[art].width - 1u;
    return each(art, [&](unsigned x, unsigned y, uint16_t color) {
        if (!(color >> 12)) return;
        if (turn == kRight) x = last - x;
        if (turn == kUp) { const unsigned kept = x; x = y, y = kept; }
        uint16_t& texel = to.at(left + x, top + y);
        texel = over(texel, color);
    });
}

constexpr unsigned kGuide = 128;  // both sides

bool guide(const Target& to, Picture picture) {
    // The game's picture is one color but for the hand, up to its edges, and stands in a window of that color.
    const uint16_t ground = to.at(0, 0);
    for (unsigned y = 0; y < kGuide; ++y)
        for (unsigned x = 0; x < kGuide; ++x) to.at(x, y) = ground;

    constexpr unsigned kPadX = 14, kPadY = 60;
    bool good = stamp(to, ART_BIG_PAD, kPadX, kPadY);
    if (picture == kSpinUp || picture == kSpinDown) {
        if (picture == kSpinUp) return stamp(to, ART_BIG_X, 40, 10) && good;
        return stamp(to, ART_BIG_X_DOWN, 44, 14) && stamp(to, ART_RING_SMALL, kPadX + 61, kPadY + 13) && good;
    }
    const bool ball = picture <= kBallPress;
    const unsigned well = ball ? 16 : 40;
    int x = 0, y = 0;
    if (picture == kBallLeft || picture == kTiltLeft) x = -1;
    if (picture == kBallRight || picture == kTiltRight) x = 1;
    if (picture == kBallForward) y = -1;
    good &= stamp(to, ART_WELL, well, 14);
    good &= stamp(to, ART_CAP, well + 8 + static_cast<unsigned>(x * 8), 22 + static_cast<unsigned>(y * 8));
    if (x || y) good &= stamp(to, ART_RING, kPadX + 9, kPadY + 8);
    if (x < 0) good &= stamp(to, ART_ARROW, well - 16, 30, kLeft);
    if (x > 0) good &= stamp(to, ART_ARROW, well + 48, 30, kRight);
    if (y < 0) good &= stamp(to, ART_ARROW, well + 16, 0, kUp);
    if (picture == kBallPress) good &= stamp(to, ART_BIG_A_DOWN, 84, 18) && stamp(to, ART_RING_SMALL, kPadX + 70, kPadY + 21);
    else if (ball) good &= stamp(to, ART_BIG_A, 80, 14);
    return good;
}

// The button is gray in the game, which is all that its format can hold. Ours has colors in as many bits.
bool icon(GxbTexture* t, const Target& to, Art art) {
    const Packed size = kArt[art];
    if (t->src_width != size.width || t->src_height != size.height) return false;
    for (unsigned y = 0; y < to.height; ++y)
        for (unsigned x = 0; x < to.width; ++x) to.at(x, y) = 0;
    if (!each(art, [&](unsigned x, unsigned y, uint16_t color) { to.at(x, y) = color; })) return false;
    t->nv_format = (t->nv_format & ~0xFF00u) | static_cast<unsigned>(to.pitch ? kA4R4G4B4Linear : kA4R4G4B4) << 8;
    return true;
}

// --- the font ---

struct Character {
    uint8_t number;
    Art art;
};
constexpr Character kCharacters[] = {
    {GXB_PROMPT_CHAR_A, ART_A},           {GXB_PROMPT_CHAR_B, ART_RTRIGGER}, {GXB_PROMPT_CHAR_C, ART_B},         {GXB_PROMPT_CHAR_REMOTE, ART_X},
    {GXB_PROMPT_CHAR_NUNCHUK, ART_PAD},   {GXB_PROMPT_CHAR_ONE, ART_RSTICK}, {GXB_PROMPT_CHAR_STICK, ART_LSTICK}, {GXB_PROMPT_CHAR_MINUS, ART_START},
    {GXB_PROMPT_CHAR_PLUS, ART_START},    {GXB_PROMPT_CHAR_Z, ART_LTRIGGER},
};
constexpr unsigned kInset = 1, kTop = 3;  // where the game's own buttons begin in their cells of 34x35

// --- the messages ---

// Which picture of a message becomes which. If it has several of the kind, the last one gets `last` and those before it `others`: that
// is how the texts go in all of the disc's languages, though not all have as many. Read from the disc by the names' owner (U07).
struct Rule {
    const char* message;
    uint8_t from, others, last;
};
enum : uint8_t { kDevice = GXB_PROMPT_CHAR_NUNCHUK, kPoint = GXB_PROMPT_CHAR_ONE, kTilt = GXB_PROMPT_CHAR_STICK, kBack = GXB_PROMPT_CHAR_C };
constexpr uint8_t kRemote = GXB_PROMPT_CHAR_REMOTE;
constexpr Rule kRules[] = {
    {"2PGuidance001", kRemote, kDevice, kPoint},
    {"2PGuidance005", kRemote, kDevice, kDevice},
    {"AstroDome_Butler012", kRemote, kPoint, kPoint},
    {"DiskGardenZone_Tico001", kRemote, kPoint, kPoint},
    {"PeachCastleGardenGalaxy_Kinopio013", kRemote, kPoint, kPoint},
    {"Common_SurfingTutorial001", kRemote, kPoint, kPoint},
    {"Layout_PointerGuidanceFrame1", kRemote, kPoint, kPoint},
    {"Layout_PointerGuidanceFrame2", kRemote, kPoint, kPoint},
    {"Common_SurfingTutorial003", kRemote, kTilt, kTilt},
    {"Common_SurfingTutorial005", kRemote, kTilt, kTilt},
    {"SurfingLv2Galaxy_Penguin007", kRemote, kTilt, kTilt},
    {"Common_TamakoroTutorial006", kRemote, kTilt, kTilt},
    {"Common_TamakoroTutorial004", kRemote, kDevice, kDevice},
    {"HellBallZone_SignBoard001", kRemote, kDevice, kTilt},
    {"HellBallZone_SignBoard002", kRemote, kDevice, kTilt},
    {"TamakoroExBZone_SignBoard001", kRemote, kDevice, kTilt},
    {"TamakoroExBZone_SignBoard002", kRemote, kDevice, kTilt},
    {"CONT_01", kRemote, kDevice, kDevice},
    {"CONT_10", kRemote, kDevice, kDevice},
    {"CONT_10_2", kRemote, kDevice, kDevice},
    {"Layout_BackButtonBack", GXB_PROMPT_CHAR_B, kBack, kBack},
    {"Layout_PressStartPressAB", GXB_PROMPT_CHAR_B, kBack, kBack},
};
constexpr unsigned kRuleCount = sizeof(kRules) / sizeof(kRules[0]);

}  // namespace

extern "C" {

unsigned gxb_prompts_char(unsigned i) { return i < sizeof(kCharacters) / sizeof(kCharacters[0]) ? kCharacters[i].number : 0; }

int gxb_prompts_glyph(void* sheet, unsigned x, unsigned y, unsigned width, unsigned height, unsigned character) {
    const GxbTexture* const t = static_cast<const GxbTexture*>(sheet);
    const Character* c = kCharacters;
    while (c != kCharacters + sizeof(kCharacters) / sizeof(kCharacters[0]) && c->number != character) ++c;
    if (c == kCharacters + sizeof(kCharacters) / sizeof(kCharacters[0])) return 0;
    Target to;
    const Packed size = kArt[c->art];
    if (!open(t, &to) || format_of(t) != (to.pitch ? kA4R4G4B4Linear : kA4R4G4B4) || width < size.width + kInset || height < size.height + kTop ||
        x + width > to.width || y + height > to.height) {
        gxb_log("prompts: the picture font's character %u isn't as expected and stays", character);
        return 0;
    }
    for (unsigned j = 0; j < height; ++j)
        for (unsigned i = 0; i < width; ++i) to.at(x + i, y + j) = 0;
    const bool good = each(c->art, [&](unsigned i, unsigned j, uint16_t color) { to.at(x + kInset + i, y + kTop + j) = color; });
    close(t);
    return good;
}

uint32_t gxb_prompts_name(const char* file) {  // FNV-1a, small letters
    uint32_t hash = 0x811C9DC5;
    for (; *file; ++file) hash = (hash ^ static_cast<uint8_t>(*file >= 'A' && *file <= 'Z' ? *file + 32 : *file)) * 0x01000193;
    return hash;
}

int gxb_prompts_picture(uint32_t name, void* record) {
    for (const Known& known : kKnown) {
        if (known.name != name) continue;
        GxbTexture* const t = static_cast<GxbTexture*>(record);
        Target to;
        bool good = open(t, &to);
        if (good && known.picture <= kIconDown) {
            const unsigned format = format_of(t);
            if (format == (to.pitch ? kA4R4G4B4Linear : kA4R4G4B4)) return 1;  // the archive is still there from before
            good = format == (to.pitch ? kA8Y8Linear : kA8Y8) && icon(t, to, known.picture == kIconUp ? ART_BIG_A : ART_BIG_A_DOWN);
        } else if (good) {
            good = format_of(t) == kR5G6B5 && !to.pitch && to.width == kGuide && to.height == kGuide && guide(to, known.picture);
        }
        if (!good) {
            gxb_log("prompts: a layout's picture %08x isn't as expected and stays", static_cast<unsigned>(name));
            return 0;
        }
        close(t);
        return 1;
    }
    return 0;
}

const char* gxb_prompts_message(unsigned i) { return i < kRuleCount ? kRules[i].message : nullptr; }

unsigned gxb_prompts_text(unsigned i, uint16_t* text) {
    // A tag: 0x1A, its bytes and its group in one unit, its number. Group 3 are pictures, 48 below their character.
    constexpr uint16_t kTag = 0x1A;
    constexpr unsigned kPictures = 3, kFirst = 48;
    if (i >= kRuleCount || !text) return 0;
    const Rule& rule = kRules[i];
    uint16_t* before = nullptr;
    unsigned changed = 0;
    while (*text) {
        if (*text != kTag) {
            ++text;
            continue;
        }
        const unsigned bytes = text[1] & 0xFF;
        if (bytes < 6 || bytes % 2) break;  // the PC tool has refused those
        if (text[1] >> 8 == kPictures && text[2] == rule.from - kFirst) {
            if (before) *before = static_cast<uint16_t>(rule.others - kFirst);
            before = text + 2, ++changed;
        }
        text += bytes / 2;
    }
    if (before) *before = static_cast<uint16_t>(rule.last - kFirst);
    return changed;
}

}  // extern "C"
