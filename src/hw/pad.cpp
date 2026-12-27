// The Xbox controllers (I01), through RXDK's XInput. The interface is gxb/pad.h; dead zones, thresholds and what happens when a
// pad comes or goes are in gxb/pad_core.h.
//
// Checked in RXDK's libxapi.lib: XGetDevices, XInputGetState and XInputSetState only raise the IRQL and copy, so they never
// wait. XInputOpen and XInputClose do wait for the pad's answer, once per plug or unplug. Open pads come from the four that
// XInitDevices sets aside. XInputClose cancels a send that has no answer yet, so the memory is ours again when it returns. Only gamepads are asked for, so memory units and headsets take no memory and never show up here.
//
// Memory: about 1 KB of statics (`xbe`), and the library's four pads, from the kernel's pool.
#include <stdio.h>

#include <xtl.h>
#include <xboxkrnl/xboxkrnl.h>

#include "gxb/autopad.h"
#include "gxb/clock.h"
#include "gxb/log.h"
#include "gxb/pad.h"
#include "gxb/prof.h"
#include "gxb/watchdog.h"
#include "gxb/pad_core.h"

namespace {

using gxb::core::RawPad;

struct Usb {
    HANDLE handle[GXB_PADS];
    // The library writes here when the pad has answered, so it stays where it is, and one is never sent twice at a time.
    XINPUT_FEEDBACK feedback[GXB_PADS];
    unsigned noted, motor_noted;

    uint32_t ports() {
#if GXB_DEVELOPER
        if (gxb_autopad_on()) scripted = gxb_autopad_read();  // asked for once in each poll
        if (scripted) return XGetDevices(XDEVICE_TYPE_GAMEPAD) | 1;
#endif
        return XGetDevices(XDEVICE_TYPE_GAMEPAD);
    }

    // With the library's own settings, as other RXDK programs do: it reads every 8 ms and sends rumble by the control pipe. Seen on the
    // console with Microsoft's 045e:0289. The owner's Mad Catz 0738:4526 says "ok" and lies still, whatever way is tried.
    bool open(int port) {
        handle[port] = XInputOpen(XDEVICE_TYPE_GAMEPAD, port, XDEVICE_NO_SLOT, nullptr);
        const DWORD error = handle[port] ? 0 : GetLastError();
        if (handle[port]) say_what(port);
        if (!handle[port] && noted < 100 && error != ERROR_DEVICE_NOT_CONNECTED) {
            ++noted;
            gxb_log("pad %d: can't be opened, error %lu", port + 1, error);
        }
#if GXB_DEVELOPER
        if (scripted && port == 0) return true;
#endif
        return handle[port] != nullptr;
    }

    // Asks the pad, which takes some milliseconds.
    void say_what(int port) {
        if (noted >= 100) return;
        ++noted;
        XINPUT_DEVICE_DESCRIPTION about = {};
        DWORD error = XInputGetDeviceDescription(handle[port], &about);
        gxb_log("pad %d: vendor %04x, product %04x, version %x.%02x, error %lu", port + 1, about.wVendorID, about.wProductID,
                about.wVersion >> 8, about.wVersion & 0xFFu, error);
    }

    // Waits until the library is done with the pad, so `feedback` is free again afterwards.
    void close(int port) {
        HANDLE old = handle[port];
        handle[port] = nullptr;
        if (old) XInputClose(old);
        feedback[port].Header.dwStatus = ERROR_SUCCESS;
    }

    bool read(int port, RawPad& out) {
        XINPUT_STATE now;
#if GXB_DEVELOPER
        if (scripted) return read_script(port, out);
#endif
        if (!handle[port] || XInputGetState(handle[port], &now) != ERROR_SUCCESS) return false;
        out.buttons = now.Gamepad.wButtons;
        memcpy(out.pressure, now.Gamepad.bAnalogButtons, sizeof out.pressure);
        memcpy(out.stick, &now.Gamepad.sThumbLX, sizeof out.stick);
        return true;
    }

#if GXB_DEVELOPER
    // The script is pad 1, and the others lie still. A person can only leave the game.
    const GxbScriptPad* scripted = nullptr;
    bool read_script(int port, RawPad& out) {
        memset(&out, 0, sizeof out);
        XINPUT_STATE now;
        const BYTE* const analog = now.Gamepad.bAnalogButtons;
        if (handle[port] && XInputGetState(handle[port], &now) == ERROR_SUCCESS && (now.Gamepad.wButtons & XINPUT_GAMEPAD_BACK) &&
            analog[XINPUT_GAMEPAD_BLACK] > 64 && analog[XINPUT_GAMEPAD_LEFT_TRIGGER] > 64 && analog[XINPUT_GAMEPAD_RIGHT_TRIGGER] > 64) {
            out.buttons = now.Gamepad.wButtons;
            memcpy(out.pressure, analog, sizeof out.pressure);
            return true;
        }
        if (port) return true;
        out.buttons = static_cast<uint16_t>(scripted->buttons & 0xFF);
        for (int i = 0; i < 8; ++i) out.pressure[i] = scripted->buttons >> (16 + i) & 1 ? 255 : 0;
        for (int i = 0; i < 4; ++i) out.stick[i] = static_cast<int16_t>(scripted->stick[i] * 32767);
        return true;
    }
#endif

    bool motors_busy(int port) {
        return *const_cast<volatile DWORD*>(&feedback[port].Header.dwStatus) == ERROR_IO_PENDING;
    }
    uint32_t motor_error(int port) { return feedback[port].Header.dwStatus; }

    void send(int port, uint16_t speed) {
        if (!handle[port]) return;  // a script's pad
        feedback[port].Header.hEvent = nullptr;
        feedback[port].Rumble.wLeftMotorSpeed = speed;
        feedback[port].Rumble.wRightMotorSpeed = speed;
        // Any other answer than "pending" is also in dwStatus.
        XInputSetState(handle[port], &feedback[port]);
    }

    uint32_t now_ms() { return static_cast<uint32_t>(gxb_time_ns() / 1000000u); }

    void note(int port, const char* what) {
        if (noted < 100) ++noted, gxb_log("pad %d: %s", port + 1, what);
    }

    void motor_note(int port, const gxb::core::Motors& m, const char* what, bool news) {
        if (!news || motor_noted >= 200) return;
        ++motor_noted;
        gxb_log("pad %d: rumble %lu, speed %d: %s, error %lu, %lu ms", port + 1, static_cast<ULONG>(m.sends), m.sent,
                what, static_cast<ULONG>(m.error), static_cast<ULONG>(m.took));
    }
};

static_assert(XINPUT_GAMEPAD_BACK == GXB_PAD_BACK && XINPUT_GAMEPAD_RIGHT_THUMB == GXB_PAD_RSTICK, "gxb/pad.h");
static_assert(XINPUT_GAMEPAD_BLACK == 4 && XINPUT_GAMEPAD_RIGHT_TRIGGER == 7, "gxb/pad.h");

Usb usb;
gxb::core::Pads<Usb> pads(usb);

const char* const kNames[24] = {
    "UP", "DOWN", "LEFT", "RIGHT", "START", "BACK", "L-STICK", "R-STICK", "", "", "", "", "", "", "", "",
    "A", "B", "X", "Y", "BLACK", "WHITE", "L", "R",
};

}  // namespace

extern "C" {

void gxb_pad_start() {
    XDEVICE_PREALLOC_TYPE types = {XDEVICE_TYPE_GAMEPAD, GXB_PADS};
    XInitDevices(1, &types);
#if GXB_DEVELOPER
    gxb_autopad_start();
    gxb_prof_start();
#endif
}

void gxb_pad_poll() {
    pads.poll();
    gxb_watchdog_triggers(pads.triggers());
}
const GxbPad* gxb_pad_get(int port) { return &pads.pad(port); }
int gxb_pad_quit() { return pads.quit(); }
void gxb_pad_rumble(int port, int percent) { pads.rumble(port, percent); }
void gxb_pad_set_rumble_strength(int percent) { pads.strength(percent); }
void gxb_pad_set_dead_zone(int percent) { pads.dead_zone(percent); }

unsigned int gxb_pad_any() {
    unsigned int held = 0;
    for (int i = 0; i < GXB_PADS; ++i) held |= pads.pad(i).held;
    return held;
}

int gxb_pad_describe(char* out, unsigned int size) {
    int count = 0;
    unsigned int used = 0;
    out[0] = '\0';
    auto add = [&](const char* format, auto... values) {
        if (used >= size) return;
        int length = snprintf(out + used, size - used, format, values...);
        if (length > 0) used += length;
    };
    for (int i = 0; i < GXB_PADS; ++i) {
        const GxbPad& pad = pads.pad(i);
        if (!pad.connected) continue;
        add("%s%d:", count++ ? "\n" : "", i + 1);
        for (int bit = 0; bit < 24; ++bit) {
            if (pad.held >> bit & 1) add(" %s", kNames[bit]);
        }
        add("  L %d %d  R %d %d", static_cast<int>(pad.lx * 100), static_cast<int>(pad.ly * 100),
            static_cast<int>(pad.rx * 100), static_cast<int>(pad.ry * 100));
    }
    return count;
}

int gxb_pad_after_crash() {
    pads.stop_motors();
    return pads.quit_held_now();
}

void gxb_pad_stop() {
    for (int i = 0; i < 50 && !pads.stop_motors(); ++i) KeStallExecutionProcessor(1000);
}

}  // extern "C"
