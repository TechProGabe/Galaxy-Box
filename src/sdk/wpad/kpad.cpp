// The Remote library as the game sees it (I02): KPAD and WPAD, on top of the Xbox pads. No radio, no library of Nintendo's.
//
// The game asks for all four channels once per step, 0 first. That call is where everything happens: the pads are read, plugs and
// unplugs reach the game's callbacks, and the step's samples are made. A Remote sends 200 a second, so a step of the 60 gets
// 3, 3 and 4 in turn, whatever the clock says: a slow picture must not change what Mario does. Newest first, as in KPADRead.
//
// The smoothing, the button repeat and the fields are KPAD's own, checked against Petari's KPAD.c in tests/input/.
//
// Memory: 1.6 KB of statics (`xbe`), no heap.
#include <revolution/kpad.h>
#include <revolution/sc.h>

#include "gxb/camera_mode.h"
#include "gxb/log.h"
#include "gxb/pad.h"
#include "gxb/skip.h"
#include "gxb/tilt.h"
#include "sdk/wpad/remote.h"

// src/sdk/wpad/game.cpp; the host build has no game to ask.
#ifndef GXB_HOST
void gxbRemoteQuit();
bool gxbRemoteInPlay();
bool gxbRemoteGrabs();
bool gxbRemoteInMenu();
#endif

namespace {

constexpr int kPlayers = 2;  // of the four channels; the game uses no more
constexpr int kMostSamples = (gxb::kSamplesPerSecond + gxb::kStepsPerSecond - 1) / gxb::kStepsPerSecond;
constexpr f32 kRemoteLimit = 3.4f, kNunchukLimit = 2.1f;  // KPAD cuts each axis there
constexpr f32 kDistance = 1.0f;                           // meters to the screen, KPAD's resting value
// The game pauses when + was held for exactly 12 steps. A tap on Start is shorter, so it is made longer.
constexpr int kPauseSteps = 14;
constexpr int kLettingGo = 2;  // steps after an unplug that still have samples, with nothing pressed

struct Channel {
    // What the game sets
    f32 acc_radius = 0.0f, acc_sensitivity = 1.0f;
    u16 repeat_delay = KPAD_BTN_NO_RPT_DELAY, repeat_pulse = 0;
    WPADConnectCallback on_connect = nullptr;
    WPADExtensionCallback on_extension = nullptr;

    // What it reads
    KPADStatus now = {};  // the newest sample; the next ones start from it
    KPADStatus samples[kMostSamples] = {};
    s32 count = 0;
    u16 repeat_time = 0, repeat_next = KPAD_BTN_NO_RPT_DELAY;

    // The player
    int port = -1;
    unsigned times = 0;         // the pad's, to notice a swap
    bool lost = false;          // had a pad that was pulled
    bool told = false;          // the game knows it as connected
    bool speaker = false;       // on
    int letting_go = 0;
    unsigned held = 0, ignored = 0;  // `ignored`: held since before this pad became the player's
    int plus = 0, minus = 0;
    bool b_spins = false;
    bool r_grabs = false;       // the right trigger is A, since it was pressed
    bool left_points = false;   // the left stick moves the pointer
    f32 x = 0.0f, y = 0.0f;
    gxb::Shake remote{gxb::Shake::kRemote}, nunchuk{gxb::Shake::kNunchuk};
};

[[clang::require_constant_initialization]] Channel channels[kPlayers];
unsigned idle[GXB_PADS];  // pads that were there, unused, when a player lost theirs: their `times`, else 0
int players = 1;
int rest;  // of the division of samples into steps

Channel* player(s32 chan) { return chan >= 0 && chan < kPlayers ? &channels[chan] : nullptr; }

void at_rest(KPADStatus& status) {
    status.acc = {0.0f, -1.0f, 0.0f};
    status.acc_value = 1.0f;
    status.acc_speed = 0.0f;
    status.ex_status.fs.acc = {0.0f, -1.0f, 0.0f};
    status.ex_status.fs.acc_value = 1.0f;
    status.ex_status.fs.acc_speed = 0.0f;
}

void restart(Channel& ch) {
    ch.now = KPADStatus();
    at_rest(ch.now);
    ch.now.horizon.x = 1.0f;  // held level
    ch.now.acc_vertical.x = 1.0f;
    ch.now.dist = kDistance;
    ch.now.dev_type = WPAD_DEV_FREESTYLE;
    ch.now.wpad_err = WPAD_ERR_NONE;
    ch.now.data_format = WPAD_FMT_FREESTYLE_ACC_DPD;
    ch.repeat_time = 0;
    ch.repeat_next = ch.repeat_delay;
    ch.plus = ch.minus = 0;
    ch.b_spins = ch.r_grabs = false;
    ch.remote.reset();
    ch.nunchuk.reset();
}

// --- who plays with which pad ---

bool taken(int port) {
    for (const Channel& ch : channels) {
        if (ch.port == port) return true;
    }
    return false;
}

void lose(Channel& ch) {
    const int old = ch.port;
    ch.port = -1;
    ch.lost = true;
    ch.letting_go = kLettingGo;
    for (int i = 0; i < GXB_PADS; ++i) {
        const GxbPad* pad = gxb_pad_get(i);
        idle[i] = pad->connected && !taken(i) && i != old ? pad->times : 0;
    }
}

void take(Channel& ch, int port) {
    const GxbPad* pad = gxb_pad_get(port);
    ch.port = port;
    ch.times = pad->times;
    ch.lost = false;
    ch.letting_go = 0;
    ch.held = 0;
    ch.ignored = pad->held;
    restart(ch);
    gxb_log("remote %d: pad %d", static_cast<int>(&ch - channels) + 1, port + 1);
}

void find_pad(Channel& ch) {
    for (int i = 0; i < GXB_PADS; ++i) {
        const GxbPad* pad = gxb_pad_get(i);
        if (!pad->connected || taken(i)) continue;
        // After a pad was pulled, one that lies in another port only counts once somebody presses something on it: else the
        // game would go on with nobody holding a pad. One that is plugged in now counts at once.
        if (ch.lost && pad->times == idle[i] && !pad->held) continue;
        take(ch, i);
        return;
    }
    // The co-star's Start: that pad becomes player 1's.
    Channel& other = channels[1];
    if (&ch == &channels[0] && ch.lost && other.port >= 0 && (gxb_pad_get(other.port)->held & GXB_PAD_START)) {
        int port = other.port;
        lose(other);
        take(ch, port);
    }
}

void tell(s32 chan, Channel& ch) {
    bool connected = ch.port >= 0;
    if (connected == ch.told || !ch.on_connect) return;
    ch.told = connected;
    ch.on_connect(chan, connected ? WPAD_ERR_NONE : WPAD_ERR_NO_CONTROLLER);
    if (connected && ch.on_extension) ch.on_extension(chan, WPAD_DEV_FREESTYLE);
}

void assign() {
    for (s32 chan = 0; chan < kPlayers; ++chan) {
        Channel& ch = channels[chan];
        if (ch.port < 0) continue;
        const GxbPad* pad = gxb_pad_get(ch.port);
        if (!pad->connected || pad->times != ch.times || chan >= players) {
            lose(ch);
            tell(chan, ch);  // also when the next pad is already there, so the game starts afresh
        }
    }
    for (s32 chan = 0; chan < players; ++chan) {
        if (channels[chan].port < 0) find_pad(channels[chan]);
    }
    for (s32 chan = 0; chan < kPlayers; ++chan) tell(chan, channels[chan]);
}

// --- buttons ---

u32 stretched(int& left, bool down, bool pressed) {
    if (pressed) left = kPauseSteps;
    else if (left) --left;
    return down || left;
}

u32 wii_buttons(Channel& ch, const GxbPad& pad) {
    ch.ignored &= pad.held;
    unsigned held = pad.held & ~ch.ignored;
    if (&ch == channels && gxb::remote_hooks.given) held |= gxb::remote_hooks.given();
    unsigned pressed = held & ~ch.held;
    ch.held = held;

    if (pressed & GXB_PAD_B) ch.b_spins = gxb::remote_hooks.in_play && gxb::remote_hooks.in_play();
    // What it is when pressed it stays until it is let go: a star that is pulled isn't dropped when the pointer leaves it
    if (pressed & GXB_PAD_R) ch.r_grabs = &ch == channels && gxb::remote_hooks.grabs && gxb::remote_hooks.grabs();
    if ((pressed & GXB_PAD_X) || ((pressed & GXB_PAD_B) && ch.b_spins)) ch.remote.press();
    if (pressed & GXB_PAD_Y) ch.nunchuk.press();

    u32 wii = 0;
    if ((held & GXB_PAD_A) || ((held & GXB_PAD_R) && ch.r_grabs)) wii |= WPAD_BUTTON_A;
    if (((held & GXB_PAD_R) && !ch.r_grabs) || ((held & GXB_PAD_B) && !ch.b_spins)) wii |= WPAD_BUTTON_B;
    if (held & GXB_PAD_L) wii |= WPAD_BUTTON_Z;
    if ((held & GXB_PAD_LSTICK) || (held & (GXB_PAD_WHITE | GXB_PAD_BACK)) == GXB_PAD_WHITE) wii |= WPAD_BUTTON_C;  // with Back it is for gxb/shot.h
    if (held & GXB_PAD_UP) wii |= WPAD_BUTTON_UP;
    if (held & GXB_PAD_DOWN) wii |= WPAD_BUTTON_DOWN;
    if (held & GXB_PAD_LEFT) wii |= WPAD_BUTTON_LEFT;
    if (held & GXB_PAD_RIGHT) wii |= WPAD_BUTTON_RIGHT;
    if (stretched(ch.plus, held & GXB_PAD_START, pressed & GXB_PAD_START)) wii |= WPAD_BUTTON_PLUS;
    if (!gxb::remote_hooks.buttons && stretched(ch.minus, held & GXB_PAD_BACK, pressed & GXB_PAD_BACK)) wii |= WPAD_BUTTON_MINUS;
    if (ch.plus || ch.minus) ch.remote.forget();  // a new shake would keep the game from pausing in the 12th step
    return wii;
}

// `count` is the number of samples since the last call; the repeat times are in samples too.
void set_buttons(Channel& ch, u32 wii, int count) {
    KPADStatus& now = ch.now;
    u32 before = now.hold & KPAD_BUTTON_MASK;
    now.hold = wii;
    now.trig = wii & ~before;
    now.release = before & ~wii;
    if (now.trig || now.release) {
        ch.repeat_time = 0;
        ch.repeat_next = ch.repeat_delay;
        if (now.trig && ch.repeat_pulse) now.hold |= KPAD_BUTTON_RPT;
    } else if (now.hold) {
        ch.repeat_time += count;
        if (ch.repeat_time >= KPAD_BTN_NO_RPT_DELAY) ch.repeat_time -= KPAD_BTN_NO_RPT_DELAY;
        if (ch.repeat_time >= ch.repeat_next) {
            now.hold |= KPAD_BUTTON_RPT;
            ch.repeat_next += ch.repeat_pulse;
            if (ch.repeat_time >= KPAD_BTN_RPT_TIME_MAX) {
                ch.repeat_time -= KPAD_BTN_RPT_TIME_MAX;
                ch.repeat_next -= KPAD_BTN_RPT_TIME_MAX;
            }
        }
    }
}

// --- samples ---

f32 length(f32 x, f32 y, f32 z) { return __builtin_sqrtf(x * x + y * y + z * z); }

f32 smoothed(const Channel& ch, f32 before, f32 raw, f32 limit) {
    raw = raw < -limit ? -limit : raw > limit ? limit : raw;
    f32 change = raw - before, size = change < 0.0f ? -change : change, part = 1.0f;
    if (size < ch.acc_radius) {
        part = size / ch.acc_radius;
        part *= part;
        part *= part;
    }
    return before + part * ch.acc_sensitivity * change;
}

void accelerate(const Channel& ch, const gxb::Vec& down, const gxb::Vec& shake, f32 limit, Vec& acc, f32& value, f32& speed) {
    Vec before = acc;
    acc.x = smoothed(ch, before.x, down.x + shake.x, limit);
    acc.y = smoothed(ch, before.y, down.y + shake.y, limit);
    acc.z = smoothed(ch, before.z, down.z + shake.z, limit);
    value = length(acc.x, acc.y, acc.z);
    speed = length(before.x - acc.x, before.y - acc.y, before.z - acc.z);
}

// In a menu both sticks move the pointer. A left stick that was steering Mario has to come back to the middle first, and the game gets
// none of it, or it would turn pages as well: the D-pad does that.
GxbPad for_menu(Channel& ch, GxbPad pad) {
    if (pad.lx == 0.0f && pad.ly == 0.0f) ch.left_points = true;
    if (ch.left_points) {
        pad.rx += pad.lx, pad.ry += pad.ly;
        const f32 push = length(pad.rx, pad.ry, 0.0f);
        if (push > 1.0f) pad.rx /= push, pad.ry /= push;
    }
    pad.lx = pad.ly = 0.0f;
    return pad;
}

void make_samples(s32 chan, Channel& ch, int count) {
    KPADStatus& now = ch.now;
    const bool connected = ch.port >= 0;
    ch.count = connected || ch.letting_go ? count : 0;
    if (!ch.count) return;

    static const GxbPad nobody = {};
    GxbPad pad = connected ? *gxb_pad_get(ch.port) : nobody;
    if (chan == 0 && connected && gxb::remote_hooks.in_menu && gxb::remote_hooks.in_menu()) pad = for_menu(ch, pad);
    else ch.left_points = false;
    GxbPad aim = pad;  // what the pointer sees of it
    constexpr f32 kSeconds = 1.0f / gxb::kStepsPerSecond;
    const bool middle = chan == 0 && connected && gxb::remote_hooks.camera && gxb::remote_hooks.camera(pad, aim, kSeconds);
    if (!connected) {
        --ch.letting_go;
        ch.plus = ch.minus = 0;
        ch.remote.reset();
        ch.nunchuk.reset();
    }
    set_buttons(ch, wii_buttons(ch, pad), count);
    if (now.hold & WPAD_BUTTON_A) aim.held |= GXB_PAD_A;  // also when it is the right trigger that holds something
    now.ex_status.fs.stick.x = pad.lx;
    now.ex_status.fs.stick.y = pad.ly;

    gxb::Vec down = {0.0f, -1.0f, 0.0f}, nunchuk_down = down;
    if (connected && gxb::remote_hooks.tilt) gxb::remote_hooks.tilt(chan, pad, down, nunchuk_down);

    if (middle) ch.x = ch.y = 0.0f;  // at once: nobody sees it, and it is not a stroke across the screen
    f32 from_x = ch.x, from_y = ch.y;
    auto pointer = gxb::remote_hooks.pointer;
    bool shown = connected && (!pointer || pointer(chan, aim, kSeconds, ch.x, ch.y));

    for (int i = 1; i <= count; ++i) {
        accelerate(ch, down, ch.remote.sample(), kRemoteLimit, now.acc, now.acc_value, now.acc_speed);
        accelerate(ch, nunchuk_down, ch.nunchuk.sample(), kNunchukLimit, now.ex_status.fs.acc, now.ex_status.fs.acc_value,
                   now.ex_status.fs.acc_speed);
        if (shown) {
            Vec2 to = {from_x + (ch.x - from_x) * i / count, from_y + (ch.y - from_y) * i / count};
            now.vec.x = now.dpd_valid_fg ? to.x - now.pos.x : 0.0f;  // KPAD starts anew when the screen comes into view
            now.vec.y = now.dpd_valid_fg ? to.y - now.pos.y : 0.0f;
            now.speed = length(now.vec.x, now.vec.y, 0.0f);
            now.pos = to;
        }
        now.dpd_valid_fg = shown ? 2 : 0;  // 2: both ends of the sensor bar in sight
        ch.samples[count - i] = now;
    }
}

void step() {
    if (gxb::remote_hooks.step) gxb::remote_hooks.step();
    gxb_pad_poll();
    if (gxb::remote_hooks.buttons) {
        unsigned held = 0;
        for (int i = 0; i < GXB_PADS; ++i) held |= gxb_pad_get(i)->held;
        gxb::remote_hooks.buttons(held);
    }
    assign();
    if (gxb::remote_hooks.taken) {
        Channel& ch = channels[0];
        ch.ignored |= gxb::remote_hooks.taken(ch.port >= 0 ? gxb_pad_get(ch.port)->held : 0);
    }
#ifndef GXB_HOST
    if (gxb_pad_quit()) gxbRemoteQuit();
#endif
    rest += gxb::kSamplesPerSecond;
    int count = rest / gxb::kStepsPerSecond;
    rest %= gxb::kStepsPerSecond;
    for (s32 chan = 0; chan < kPlayers; ++chan) make_samples(chan, channels[chan], count);
}

}  // namespace

namespace gxb {
void remote_players(int count) { players = count < 2 ? 1 : 2; }
int remote_port(int player) { return player >= 0 && player < kPlayers ? channels[player].port : -1; }
}  // namespace gxb

extern "C" {

void KPADInit() {
    for (Channel& ch : channels) restart(ch);
    gxb::pointer_feel.aspect = SCGetAspectRatio() ? 16.0f / 9.0f : 4.0f / 3.0f;
#ifndef GXB_HOST
    gxb::remote_hooks.in_play = gxbRemoteInPlay;
    gxb::remote_hooks.grabs = gxbRemoteGrabs;
    gxb::remote_hooks.taken = gxb_skip_pad;
    gxb::remote_hooks.given = gxb_skip_given;
    gxb::remote_hooks.in_menu = gxbRemoteInMenu;
    gxb::remote_hooks.pointer = gxb::pointer_step;
    gxb::remote_hooks.tilt = gxb::tilt_step;
    gxb::remote_hooks.camera = gxb::camera_step;
    gxb::remote_players(2);  // the co-star's pad may come and go at any time
#endif
}

s32 KPADRead(s32 chan, KPADStatus* samples, u32 length) {
    if (chan == 0) step();
    Channel* ch = player(chan);
    if (!ch || !samples) return 0;
    s32 count = static_cast<u32>(ch->count) < length ? ch->count : static_cast<s32>(length);
    for (s32 i = 0; i < count; ++i) samples[i] = ch->samples[i];
    ch->count = 0;
    return count;
}

// The game calls this when the scene changes. The pointer stays where it is: on the Wii it was wherever the hand pointed.
void KPADReset() {
    for (Channel& ch : channels) {
        if (ch.port >= 0) gxb_pad_rumble(ch.port, 0);
        ch.now.hold = ch.now.trig = ch.now.release = 0;
        ch.repeat_time = 0;
        ch.repeat_next = ch.repeat_delay;
        ch.remote.reset();
        ch.nunchuk.reset();
        at_rest(ch.now);
    }
}

void KPADSetAccParam(s32 chan, f32 radius, f32 sensitivity) {
    if (Channel* ch = player(chan)) ch->acc_radius = radius, ch->acc_sensitivity = sensitivity;
}

void KPADSetBtnRepeat(s32 chan, f32 delay, f32 pulse) {
    Channel* ch = player(chan);
    if (!ch) return;
    ch->repeat_delay = pulse != 0.0f ? static_cast<u16>(delay * gxb::kSamplesPerSecond + 0.5f) : KPAD_BTN_NO_RPT_DELAY;
    ch->repeat_pulse = pulse != 0.0f ? static_cast<u16>(pulse * gxb::kSamplesPerSecond + 0.5f) : 0;
    ch->repeat_time = 0;
    ch->repeat_next = ch->repeat_delay;
}

// These steady a hand that holds a Remote. A stick doesn't tremble, and smoothing would only make it late.
void KPADSetPosParam(s32, f32, f32) {}
void KPADSetHoriParam(s32, f32, f32) {}
void KPADSetDistParam(s32, f32, f32) {}
void KPADSetSensorHeight(s32, f32) {}

WPADConnectCallback WPADSetConnectCallback(s32 chan, WPADConnectCallback callback) {
    Channel* ch = player(chan);
    if (!ch) return nullptr;
    WPADConnectCallback before = ch->on_connect;
    ch->on_connect = callback;
    return before;
}

WPADExtensionCallback WPADSetExtensionCallback(s32 chan, WPADExtensionCallback callback) {
    Channel* ch = player(chan);
    if (!ch) return nullptr;
    WPADExtensionCallback before = ch->on_extension;
    ch->on_extension = callback;
    return before;
}

s32 WPADProbe(s32 chan, u32* type) {
    const Channel* ch = player(chan);
    if (!ch || ch->port < 0) return WPAD_ERR_NO_CONTROLLER;
    if (type) *type = WPAD_DEV_FREESTYLE;
    return WPAD_ERR_NONE;
}

void WPADControlMotor(s32 chan, u32 command) {
    Channel* ch = player(chan);
    if (ch && ch->port >= 0) gxb_pad_rumble(ch->port, command == WPAD_MOTOR_RUMBLE && !gxb_skip_fast() ? 100 : 0);
}

// Nothing to do for these: a cable has no battery, no sleep and can't be sent away; the library needs no memory.
void WPADDisconnect(s32) {}
void WPADSetAutoSleepTime(u8) {}
void WPADRegisterAllocator(WPADAlloc, WPADFree) {}
u8 WPADGetSensorBarPosition() { return WPAD_SENSOR_BAR_POS_TOP; }

// The Remote's speaker: on, off, ready to play (4). It obeys at once. What it plays doesn't come by here, see src/sdk/ax/remote.cpp.
s32 WPADControlSpeaker(s32 chan, u32 command, WPADCallback callback) {
    Channel* ch = player(chan);
    const s32 result = ch && ch->port >= 0 ? WPAD_ERR_NONE : WPAD_ERR_NO_CONTROLLER;
    if (ch) ch->speaker = result == WPAD_ERR_NONE && command != 0;
    if (callback) callback(chan, result);
    return result;
}
u8 WPADGetSpeakerVolume() { return static_cast<u8>(gxb::remote_hooks.speaker ? gxb::remote_hooks.speaker() : 0); }
BOOL WPADIsSpeakerEnabled(s32 chan) {
    const Channel* ch = player(chan);
    return ch && ch->port >= 0 && ch->speaker && WPADGetSpeakerVolume();
}

}  // extern "C"

#ifdef GXB_HOST
// The host build has no game to ask (pointer_game.cpp).
__attribute__((weak)) void gxb_pointer_scene(int, gxb::PointerScene*) {}
__attribute__((weak)) void gxb_camera_scene(gxb::CameraScene*) {}
__attribute__((weak)) bool gxb_camera_can(int) { return false; }
// It has no pads either. A script or a test defines the real ones.
extern "C" {
__attribute__((weak)) void gxb_pad_poll() {}
__attribute__((weak)) const GxbPad* gxb_pad_get(int) {
    static const GxbPad none = {};
    return &none;
}
__attribute__((weak)) void gxb_pad_rumble(int, int) {}
}
#endif
