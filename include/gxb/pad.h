// The Xbox controllers. Works from C and C++, in game code too, so it uses only built-in types. src/hw/pad.cpp; what it decides
// is in gxb/pad_core.h. The game doesn't call this: it sees Wii Remotes, made from this by src/sdk/wpad/.
//
// Call everything from the thread that polls, except gxb_pad_after_crash(). Nothing here allocates memory, except
// gxb_pad_start(), or waits for USB, except gxb_pad_stop() and the one poll in which a pad was plugged in or pulled.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

enum { GXB_PADS = 4 };

// Pressure buttons are "held" from a threshold up, and until they are clearly let go.
enum {
    GXB_PAD_UP = 1, GXB_PAD_DOWN = 2, GXB_PAD_LEFT = 4, GXB_PAD_RIGHT = 8,
    GXB_PAD_START = 0x10, GXB_PAD_BACK = 0x20, GXB_PAD_LSTICK = 0x40, GXB_PAD_RSTICK = 0x80,
    GXB_PAD_A = 0x10000, GXB_PAD_B = 0x20000, GXB_PAD_X = 0x40000, GXB_PAD_Y = 0x80000,
    GXB_PAD_BLACK = 0x100000, GXB_PAD_WHITE = 0x200000, GXB_PAD_L = 0x400000, GXB_PAD_R = 0x800000,
    GXB_PAD_QUIT = GXB_PAD_L | GXB_PAD_R | GXB_PAD_BACK | GXB_PAD_BLACK,
};

typedef struct GxbPad {
    int connected;             // everything else is 0 without a pad
    unsigned int times;        // goes up when a pad is plugged into this port, so a quick swap is noticed
    unsigned int held;         // GXB_PAD_ bits
    unsigned char pressure[8]; // 0 to 255: A, B, X, Y, black, white, left and right trigger
    float lx, ly, rx, ry;      // -1 to 1, up and right are positive. 0 in the dead zone, never longer than 1 together
} GxbPad;

void gxb_pad_start(void);  // once, at boot. Pads that are already there take a moment to be found

// Reads all four ports and sends what the motors should do. Once per game step: everybody then sees the same snapshot.
void gxb_pad_poll(void);
const GxbPad* gxb_pad_get(int port);  // 0 to 3: the snapshot. Never null
unsigned int gxb_pad_any(void);       // what is held on all pads together

// 1 once a pad has held L + R + Back + Black for a third of a second, as long as it goes on.
int gxb_pad_quit(void);

// 0 to 100. Goes to the pad with the next poll, and stays until changed or unplugged.
void gxb_pad_rumble(int port, int percent);

// For the options menu (U03). Percent; the defaults are 100 and 24.
void gxb_pad_set_rumble_strength(int percent);  // 0 turns it off
void gxb_pad_set_dead_zone(int percent);

// All pads as text for a test screen: "1: A X  L 100 0  R 0 0", a line each. Returns how many pads there are.
int gxb_pad_describe(char* out, unsigned int size);

// For the rumble test (GXB_PAD_TEST). The first closes the pad and opens it again to send by its other pipe: 1 if that worked.
// The second is the last send in at most 33 characters: "INT 12: OK E0 17MS".
int gxb_pad_rumble_other_pipe(int port);
void gxb_pad_rumble_text(int port, char* out, unsigned int size);

// For gxb_watchdog_reset_buttons(): after a crash or a hang, stops the motors and says whether the quit buttons are held now.
int gxb_pad_after_crash(void);

// Before leaving the program: motors off for good. Gives the pads up to 50 ms to hear it.
void gxb_pad_stop(void);

#ifdef __cplusplus
}
#endif
