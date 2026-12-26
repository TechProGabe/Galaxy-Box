// Stand-ins for the functions the game calls that nobody has written yet. Written by tools/stubs.py; don't edit.
//
// A stub logs its name the first time and does nothing. It returns 0 unless its line says why not. Every one is weak: define
// the real function in any other file and it replaces the stub. That only works in an object file without LTO, which
// cmake/petari.cmake takes care of.
//
// Each sits in a section named after it, which is how tools/checks finds stubs in a build (docs/toolchain.md, "Checks").
#include <revolution.h>
#include <revolution/aralt.h>
#include <revolution/dsp.h>
#include <revolution/dsp/dsp_task.h>
#include <revolution/gd/GDTransform.h>
#include <revolution/gx/GXRegs.h>
#include <revolution/mem.h>
#include <revolution/nwc24.h>
#include <revolution/rso.h>
#include <revolution/sc.h>
#include <revolution/thp.h>
#include <revolution/tpl.h>
#include <revolution/vf.h>
#include <RVLFaceLib.h>
#include <nw4r/lyt/pane.h>

#ifdef GXB_HOST
namespace gxb::host { void log_line(const char* format, ...); }  // src/host/log.cpp
extern "C" __attribute__((weak)) void gxb_log_stub(const char* name) { gxb::host::log_line("stub: %s", name); }
#else
extern "C" void gxb_log_stub(const char* name);  // src/hw/main.cpp
#endif

// said_X() is a function of its own because the linker only drops unused code that is inline or in a section named by the
// compiler. So a stub that lost to a real function leaves nothing behind.
#define GXB_STUB(name)                                                                      \
    inline __attribute__((noinline, section(".text$gxbstub$" #name))) void said_##name() {  \
        static bool said;                                                                   \
        if (!said) {                                                                        \
            said = true;                                                                    \
            gxb_log_stub(#name);                                                            \
        }                                                                                   \
    }                                                                                       \
    __attribute__((weak, noinline))
#define GXB_DATA __attribute__((weak))

extern "C" {


// --- G15: movies (3) ---

GXB_STUB(THPAudioDecode) u32 THPAudioDecode(s16*, u8*, s32) { said_THPAudioDecode(); return 0; }
GXB_STUB(THPInit) BOOL THPInit() { said_THPInit(); return 0; }
GXB_STUB(THPVideoDecode) s32 THPVideoDecode(void*, void*, void*, void*, void*) { said_THPVideoDecode(); return -1; }  // 0 would mean a picture came out

// --- A05: sound for the Remote's speaker (1) ---

GXB_STUB(WENCGetEncodeData) s32 WENCGetEncodeData(WENCInfo*, u32, const s16*, s32, u8*) { said_WENCGetEncodeData(); return 0; }

}  // extern "C"

// --- nobody: game code Petari has no body for, and the meaning isn't established (1) ---

// Only two Picture constructors use it. Neither is on the disc, and nothing calls them.
#ifndef GXB_HOST  // it needs the rest of the class, and the host build has no game yet
GXB_STUB(_ZN4nw4r3lyt4PaneC2Ev) nw4r::lyt::Pane::Pane() { said__ZN4nw4r3lyt4PaneC2Ev(); Init(); }
#endif
