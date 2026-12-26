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


// --- S07: saves (9) ---

GXB_STUB(NANDCheck) s32 NANDCheck(u32, u32, u32*) { said_NANDCheck(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDClose) s32 NANDClose(NANDFileInfo*) { said_NANDClose(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDCreate) s32 NANDCreate(const char*, u8, u8) { said_NANDCreate(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDDelete) s32 NANDDelete(const char*) { said_NANDDelete(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDGetLength) s32 NANDGetLength(NANDFileInfo*, u32* arg1) { said_NANDGetLength(); *arg1 = 0; return NAND_RESULT_NOEXISTS; }
GXB_STUB(NANDMove) s32 NANDMove(const char*, const char*) { said_NANDMove(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDOpen) s32 NANDOpen(const char*, NANDFileInfo*, u8) { said_NANDOpen(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDRead) s32 NANDRead(NANDFileInfo*, void*, u32) { said_NANDRead(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDWrite) s32 NANDWrite(NANDFileInfo*, const void*, u32) { said_NANDWrite(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked

// --- G15: movies (3) ---

GXB_STUB(THPAudioDecode) u32 THPAudioDecode(s16*, u8*, s32) { said_THPAudioDecode(); return 0; }
GXB_STUB(THPInit) BOOL THPInit() { said_THPInit(); return 0; }
GXB_STUB(THPVideoDecode) s32 THPVideoDecode(void*, void*, void*, void*, void*) { said_THPVideoDecode(); return -1; }  // 0 would mean a picture came out

// --- A02: sound chip and its memory (21) ---

GXB_STUB(AIInit) void AIInit(u8*) { said_AIInit(); }
GXB_STUB(AIInitDMA) void AIInitDMA(u32, u32) { said_AIInitDMA(); }
GXB_STUB(AIRegisterDMACallback) AIDCallback AIRegisterDMACallback(AIDCallback) { said_AIRegisterDMACallback(); return nullptr; }
GXB_STUB(AISetDSPSampleRate) void AISetDSPSampleRate(u32) { said_AISetDSPSampleRate(); }
GXB_STUB(AIStartDMA) void AIStartDMA() { said_AIStartDMA(); }
GXB_STUB(AIStopDMA) void AIStopDMA() { said_AIStopDMA(); }
GXB_STUB(ARAlloc) u32 ARAlloc(u32) { said_ARAlloc(); return 0; }
GXB_STUB(ARGetBaseAddress) u32 ARGetBaseAddress() { said_ARGetBaseAddress(); return 0; }
GXB_STUB(ARGetSize) u32 ARGetSize() { said_ARGetSize(); return 0; }
GXB_STUB(ARInit) u32 ARInit(u32*, u32) { said_ARInit(); return 0; }
GXB_STUB(ARQInit) void ARQInit() { said_ARQInit(); }
GXB_STUB(ARStartDMA) void ARStartDMA(u32, u32, u32, u32) { said_ARStartDMA(); }
GXB_STUB(DSPAssertInt) void DSPAssertInt() { said_DSPAssertInt(); }
GXB_STUB(DSPCheckMailFromDSP) u32 DSPCheckMailFromDSP() { said_DSPCheckMailFromDSP(); return 1; }  // loops wait for mail; there is always some
GXB_STUB(DSPCheckMailToDSP) u32 DSPCheckMailToDSP() { said_DSPCheckMailToDSP(); return 0; }  // A02: DSPSendCommands2 (dsptask.cpp) never gets here. It first waits in a loop for Dsp_Running_Check(), on the sound thread, which is above all others, so nothing else runs again. It must call pCallback(0) at once and return
GXB_STUB(DSPInit) void DSPInit() { said_DSPInit(); }
GXB_STUB(DSPReadMailFromDSP) u32 DSPReadMailFromDSP() { said_DSPReadMailFromDSP(); return 0; }
GXB_STUB(DSPSendMailToDSP) void DSPSendMailToDSP(u32) { said_DSPSendMailToDSP(); }
GXB_STUB(__DSP_boot_task) void __DSP_boot_task(DSPTaskInfo*) { said___DSP_boot_task(); }
GXB_DATA DSPTaskInfo* __DSP_curr_task;
GXB_STUB(__DSP_exec_task) void __DSP_exec_task(DSPTaskInfo*, DSPTaskInfo*) { said___DSP_exec_task(); }
GXB_DATA DSPTaskInfo* __DSP_first_task;
GXB_STUB(__DSP_remove_task) void __DSP_remove_task(DSPTaskInfo*) { said___DSP_remove_task(); }

// --- A05: sound for the Remote's speaker (1) ---

GXB_STUB(WENCGetEncodeData) s32 WENCGetEncodeData(WENCInfo*, u32, const s16*, s32, u8*) { said_WENCGetEncodeData(); return 0; }

}  // extern "C"

// --- nobody: game code Petari has no body for, and the meaning isn't established (1) ---

// Only two Picture constructors use it. Neither is on the disc, and nothing calls them.
#ifndef GXB_HOST  // it needs the rest of the class, and the host build has no game yet
GXB_STUB(_ZN4nw4r3lyt4PaneC2Ev) nw4r::lyt::Pane::Pane() { said__ZN4nw4r3lyt4PaneC2Ev(); Init(); }
#endif
