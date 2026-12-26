// Notices when the game hangs, and keeps the black box. Works from C and C++, with built-in types only. src/hw/watchdog.cpp.
//
// No frame for 10 seconds, or 60 while loading and before the first frame, is a hang: boot.log and hang.log get the stack of
// every thread, and the front LED blinks orange (red after a crash). If frames come back, that is logged and the LED too.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Starts the thread, and logs what the black box says about the last run. Call right after gxb_log_open().
void gxb_watchdog_start(void);

void gxb_watchdog_frame(void);     // a picture was handed to the display. One increment, from one thread only
void gxb_watchdog_progress(void);  // a long job without pictures is moving: a file chunk read, a check step done
void gxb_watchdog_loading(int on); // calls nest

// `held` says whether the player holds the reset buttons. It is only asked after a hang or a crash, on the watchdog's thread,
// four times a second, and must not wait for anything. Yes leads to the dashboard.
void gxb_watchdog_reset_buttons(int (*held)(void));

// With every read of the pads: are both triggers of one down? Then the black box says so at once, because the player may be about to press
// Back and Black too, and a softmod answers that by resetting the console before we know it. The next start then doesn't call it a crash.
void gxb_watchdog_triggers(int down);

// Before leaving on purpose: marks the run as ended well, gives the LED back, writes the log out.
void gxb_watchdog_stop(void);

#ifdef __cplusplus
}
#endif
