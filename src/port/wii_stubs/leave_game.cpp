// Where the game goes when it ends itself.
//
// On the Wii there were four ways out: "Wii Menu" and "Reset" in the HOME menu, the power button, and a save error that
// can't be repaired. All of them end in GameSystemResetAndPowerProcess::exitApplication(), and our patch there calls this
// one function instead of OSReturnToMenu, OSRestart, OSRebootSystem and OSShutdownSystem.
//
// By then the game has faded to black, stopped its sound and rumble, and finished a save that was being written. To ask
// for that from game code: GameSystemFunction::requestGoWiiMenu(true) (true: black at once, false: fade out first).
//
// Whoever wants something else than the dashboard changes the body here; nothing in the game needs to know.
#ifdef GXB_HOST
#include "host/host.h"
#else
#include <xtl.h>
#include <xboxkrnl/xboxkrnl.h>

#include "gxb/pad.h"
#endif

extern "C" [[noreturn]] void gxb_leave_game() {
#ifdef GXB_HOST
    gxb::host::log_line("the game wants to go back to the dashboard");
    gxb::host::quit(gxb::host::kOk);
#else
    gxb_pad_stop();  // no motor stays on
    XLaunchNewImageA(nullptr, nullptr);          // no name: the dashboard
    HalReturnToFirmware(HalQuickRebootRoutine);  // only if the line above failed
    for (;;) {
    }
#endif
}
