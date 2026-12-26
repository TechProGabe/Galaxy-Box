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


// --- Wii only: Miis, mail, system settings, loadable modules, the Wii's menu and power button. D09 and S07 decide what stays (52) ---

GXB_STUB(NWC24CloseLib) NWC24Err NWC24CloseLib() { said_NWC24CloseLib(); return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24CommitMsg) NWC24Err NWC24CommitMsg(NWC24MsgObj*) { said_NWC24CommitMsg(); return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24GetErrorCode) s32 NWC24GetErrorCode() { said_NWC24GetErrorCode(); return 0; }
GXB_STUB(NWC24GetMsgSize) NWC24Err NWC24GetMsgSize(const NWC24MsgObj*, u32*) { said_NWC24GetMsgSize(); return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24GetMyUserId) NWC24Err NWC24GetMyUserId(NWC24UserId*) { said_NWC24GetMyUserId(); return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24InitMsgObj) NWC24Err NWC24InitMsgObj(NWC24MsgObj*, NWC24MsgType) { said_NWC24InitMsgObj(); return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24OpenLib) NWC24Err NWC24OpenLib(void*) { said_NWC24OpenLib(); return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24SetMsgAltName) NWC24Err NWC24SetMsgAltName(NWC24MsgObj*, const u16*, u32) { said_NWC24SetMsgAltName(); return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24SetMsgAttached) NWC24Err NWC24SetMsgAttached(NWC24MsgObj*, const char*, u32, NWC24MIMEType) { said_NWC24SetMsgAttached(); return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24SetMsgLedPattern) NWC24Err NWC24SetMsgLedPattern(NWC24MsgObj*, u16) { said_NWC24SetMsgLedPattern(); return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24SetMsgMBNoReply) NWC24Err NWC24SetMsgMBNoReply(NWC24MsgObj*, BOOL) { said_NWC24SetMsgMBNoReply(); return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24SetMsgText) NWC24Err NWC24SetMsgText(NWC24MsgObj*, const char*, u32, NWC24Charset, NWC24Encoding) { said_NWC24SetMsgText(); return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24SetMsgToId) NWC24Err NWC24SetMsgToId(NWC24MsgObj*, NWC24UserId) { said_NWC24SetMsgToId(); return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(OSGetResetButtonState) BOOL OSGetResetButtonState() { said_OSGetResetButtonState(); return 0; }
GXB_STUB(OSRebootSystem) void OSRebootSystem() { said_OSRebootSystem(); __builtin_trap(); }  // never returns on the Wii
GXB_STUB(OSRegisterVersion) void OSRegisterVersion(const char*) { said_OSRegisterVersion(); }
GXB_STUB(OSRestart) void OSRestart(u32) { said_OSRestart(); __builtin_trap(); }  // never returns on the Wii
GXB_STUB(OSReturnToMenu) void OSReturnToMenu() { said_OSReturnToMenu(); __builtin_trap(); }  // never returns on the Wii
GXB_STUB(OSSetPowerCallback) OSPowerCallback OSSetPowerCallback(OSPowerCallback) { said_OSSetPowerCallback(); return nullptr; }
GXB_STUB(OSShutdownSystem) void OSShutdownSystem() { said_OSShutdownSystem(); __builtin_trap(); }  // never returns on the Wii
GXB_STUB(RFLDrawOpa) void RFLDrawOpa(const RFLCharModel*) { said_RFLDrawOpa(); }
GXB_STUB(RFLDrawOpaCore) void RFLDrawOpaCore(const RFLCharModel*, const RFLDrawCoreSetting*) { said_RFLDrawOpaCore(); }
GXB_STUB(RFLDrawXlu) void RFLDrawXlu(const RFLCharModel*) { said_RFLDrawXlu(); }
GXB_STUB(RFLDrawXluCore) void RFLDrawXluCore(const RFLCharModel*, const RFLDrawCoreSetting*) { said_RFLDrawXluCore(); }
GXB_STUB(RFLExit) void RFLExit() { said_RFLExit(); }
GXB_STUB(RFLGetAdditionalInfo) RFLErrcode RFLGetAdditionalInfo(RFLAdditionalInfo*, RFLDataSource, struct RFLMiddleDB*, u16) { said_RFLGetAdditionalInfo(); return RFLErrcode_NotAvailable; }  // 0 would mean it worked
GXB_STUB(RFLGetAsyncStatus) RFLErrcode RFLGetAsyncStatus() { said_RFLGetAsyncStatus(); return RFLErrcode_NotAvailable; }  // 0 would mean it worked
GXB_STUB(RFLGetLastReason) s32 RFLGetLastReason() { said_RFLGetLastReason(); return 0; }
GXB_STUB(RFLGetModelBufferSize) u32 RFLGetModelBufferSize(RFLResolution, u32) { said_RFLGetModelBufferSize(); return 0; }
GXB_STUB(RFLGetWorkSize) u32 RFLGetWorkSize(BOOL) { said_RFLGetWorkSize(); return 0; }
GXB_STUB(RFLInitCharModel) RFLErrcode RFLInitCharModel(RFLCharModel*, RFLDataSource, struct RFLMiddleDB*, u16, void*, RFLResolution, u32) { said_RFLInitCharModel(); return RFLErrcode_NotAvailable; }  // 0 would mean it worked
GXB_STUB(RFLInitResAsync) RFLErrcode RFLInitResAsync(void*, void*, u32, BOOL) { said_RFLInitResAsync(); return RFLErrcode_NotAvailable; }  // 0 would mean it worked
GXB_STUB(RFLIsAvailableOfficialData) BOOL RFLIsAvailableOfficialData(u16) { said_RFLIsAvailableOfficialData(); return 0; }
GXB_STUB(RFLLoadMaterialSetting) void RFLLoadMaterialSetting(const RFLDrawCoreSetting*) { said_RFLLoadMaterialSetting(); }
GXB_STUB(RFLLoadVertexSetting) void RFLLoadVertexSetting(const RFLDrawCoreSetting*) { said_RFLLoadVertexSetting(); }
GXB_STUB(RFLMakeIcon) RFLErrcode RFLMakeIcon(void*, RFLDataSource, RFLMiddleDB*, u16, RFLExpression, const RFLIconSetting*) { said_RFLMakeIcon(); return RFLErrcode_NotAvailable; }  // 0 would mean it worked
GXB_STUB(RFLSearchOfficialData) BOOL RFLSearchOfficialData(const RFLCreateID*, u16*) { said_RFLSearchOfficialData(); return 0; }
GXB_STUB(RFLSetExpression) void RFLSetExpression(RFLCharModel*, RFLExpression) { said_RFLSetExpression(); }
GXB_STUB(RFLSetMtx) void RFLSetMtx(RFLCharModel*, const f32 (*)[4]) { said_RFLSetMtx(); }
GXB_STUB(RSOFindExportSymbolAddr) void* RSOFindExportSymbolAddr(const RSOObjectHeader*, const char*) { said_RSOFindExportSymbolAddr(); return nullptr; }
GXB_STUB(RSOGetJumpCodeSize) int RSOGetJumpCodeSize(const RSOObjectHeader*) { said_RSOGetJumpCodeSize(); return 0; }
GXB_STUB(RSOIsImportSymbolResolvedAll) BOOL RSOIsImportSymbolResolvedAll(const RSOObjectHeader*) { said_RSOIsImportSymbolResolvedAll(); return 0; }
GXB_STUB(RSOLinkJump) int RSOLinkJump(RSOObjectHeader*, const RSOObjectHeader*, void*) { said_RSOLinkJump(); return 0; }
GXB_STUB(RSOLinkList) BOOL RSOLinkList(void*, void*) { said_RSOLinkList(); return 0; }
GXB_STUB(RSOListInit) BOOL RSOListInit(void*) { said_RSOListInit(); return 0; }
GXB_STUB(RSOMakeJumpCode) void RSOMakeJumpCode(const RSOObjectHeader*, void*) { said_RSOMakeJumpCode(); }
GXB_STUB(SCGetAspectRatio) u8 SCGetAspectRatio() { said_SCGetAspectRatio(); return 0; }
GXB_STUB(SCGetEuRgb60Mode) u8 SCGetEuRgb60Mode() { said_SCGetEuRgb60Mode(); return 0; }
GXB_STUB(SCGetLanguage) u8 SCGetLanguage() { said_SCGetLanguage(); return SC_LANG_ENGLISH; }  // 0 is Japanese
GXB_STUB(SCGetProgressiveMode) u8 SCGetProgressiveMode() { said_SCGetProgressiveMode(); return 0; }
GXB_STUB(SCGetSoundMode) u8 SCGetSoundMode() { said_SCGetSoundMode(); return SC_SOUND_MODE_STEREO; }  // 0 is mono
GXB_STUB(VFInitEx) void VFInitEx(void*, u32) { said_VFInitEx(); }

// --- S01: log and crash handler (6) ---

GXB_STUB(OSFillFPUContext) void OSFillFPUContext(OSContext*) { said_OSFillFPUContext(); }
GXB_STUB(OSPanic) void OSPanic(const char*, int, const char*, ...) { said_OSPanic(); __builtin_trap(); }  // never returns on the Wii
GXB_STUB(OSReport) void OSReport(const char*, ...) { said_OSReport(); }
GXB_STUB(OSSetErrorHandler) OSErrorHandler OSSetErrorHandler(OSError, OSErrorHandler) { said_OSSetErrorHandler(); return nullptr; }
GXB_STUB(OSVReport) void OSVReport(const char*, va_list) { said_OSVReport(); }
GXB_STUB(PPCHalt) void PPCHalt() { said_PPCHalt(); __builtin_trap(); }  // never returns on the Wii
GXB_DATA u32 __OSFpscrEnableBits;

// --- S03: memory and caches (18) ---

GXB_STUB(DCFlushRange) void DCFlushRange(void*, u32) { said_DCFlushRange(); }
GXB_STUB(DCInvalidateRange) void DCInvalidateRange(void*, u32) { said_DCInvalidateRange(); }
GXB_STUB(DCStoreRange) void DCStoreRange(void*, u32) { said_DCStoreRange(); }
GXB_STUB(DCStoreRangeNoSync) void DCStoreRangeNoSync(void*, u32) { said_DCStoreRangeNoSync(); }
GXB_STUB(DCZeroRange) void DCZeroRange(void*, u32) { said_DCZeroRange(); }
GXB_STUB(LCDisable) void LCDisable() { said_LCDisable(); }
GXB_STUB(LCEnable) void LCEnable() { said_LCEnable(); }
GXB_STUB(MEMAllocFromAllocator) void* MEMAllocFromAllocator(MEMAllocator*, u32) { said_MEMAllocFromAllocator(); return nullptr; }
GXB_STUB(MEMFreeToAllocator) void MEMFreeToAllocator(MEMAllocator*, void*) { said_MEMFreeToAllocator(); }
GXB_STUB(OSGetArenaHi) void* OSGetArenaHi() { said_OSGetArenaHi(); return nullptr; }
GXB_STUB(OSGetArenaLo) void* OSGetArenaLo() { said_OSGetArenaLo(); return nullptr; }
GXB_STUB(OSGetMEM2ArenaHi) void* OSGetMEM2ArenaHi() { said_OSGetMEM2ArenaHi(); return nullptr; }
GXB_STUB(OSGetMEM2ArenaLo) void* OSGetMEM2ArenaLo() { said_OSGetMEM2ArenaLo(); return nullptr; }
GXB_STUB(OSInitAlloc) void* OSInitAlloc(void* arg0, void*, int) { said_OSInitAlloc(); return arg0; }  // the start of what is left; the game uses its own heaps
GXB_STUB(OSProtectRange) void OSProtectRange(u32, void*, u32, u32) { said_OSProtectRange(); }
GXB_STUB(OSSetArenaHi) void OSSetArenaHi(void*) { said_OSSetArenaHi(); }
GXB_STUB(OSSetArenaLo) void OSSetArenaLo(void*) { said_OSSetArenaLo(); }
GXB_STUB(OSSetMEM2ArenaHi) void OSSetMEM2ArenaHi(void*) { said_OSSetMEM2ArenaHi(); }

// --- S04: threads, messages, alarms, time (43) ---

GXB_STUB(OSCancelAlarm) void OSCancelAlarm(OSAlarm*) { said_OSCancelAlarm(); }
GXB_STUB(OSCancelThread) void OSCancelThread(OSThread*) { said_OSCancelThread(); }
GXB_STUB(OSClearContext) void OSClearContext(OSContext*) { said_OSClearContext(); }
GXB_STUB(OSCreateAlarm) void OSCreateAlarm(OSAlarm*) { said_OSCreateAlarm(); }
GXB_STUB(OSCreateThread) BOOL OSCreateThread(OSThread*, void*(*)(void*), void*, void*, u32, OSPriority, u16) { said_OSCreateThread(); return 0; }
GXB_STUB(OSDetachThread) void OSDetachThread(OSThread*) { said_OSDetachThread(); }
GXB_STUB(OSDisableInterrupts) BOOL OSDisableInterrupts() { said_OSDisableInterrupts(); return 0; }
GXB_STUB(OSDisableScheduler) s32 OSDisableScheduler() { said_OSDisableScheduler(); return 0; }
GXB_STUB(OSEnableInterrupts) BOOL OSEnableInterrupts() { said_OSEnableInterrupts(); return 0; }
GXB_STUB(OSEnableScheduler) s32 OSEnableScheduler() { said_OSEnableScheduler(); return 0; }
GXB_STUB(OSExitThread) void OSExitThread(void*) { said_OSExitThread(); __builtin_trap(); }  // never returns on the Wii
GXB_STUB(OSGetCurrentContext) OSContext* OSGetCurrentContext() { said_OSGetCurrentContext(); static OSContext context; return &context; }  // callers copy it
GXB_STUB(OSGetCurrentThread) OSThread* OSGetCurrentThread() { said_OSGetCurrentThread(); static OSThread thread; return &thread; }  // callers look inside
GXB_STUB(OSGetStackPointer) u32 OSGetStackPointer() { said_OSGetStackPointer(); return 0; }
GXB_STUB(OSGetThreadPriority) OSPriority OSGetThreadPriority(OSThread*) { said_OSGetThreadPriority(); return 16; }  // the usual priority
GXB_STUB(OSGetTick) OSTick OSGetTick() { said_OSGetTick(); static OSTick now; return now += OS_TIMER_CLOCK / 1000; }  // the same
GXB_STUB(OSGetTime) OSTime OSGetTime() { said_OSGetTime(); static OSTime now; return now += OS_TIMER_CLOCK / 1000; }  // moves 1 ms per call, so loops that wait end
GXB_STUB(OSInitMessageQueue) void OSInitMessageQueue(OSMessageQueue*, OSMessage*, s32) { said_OSInitMessageQueue(); }
GXB_STUB(OSInitMutex) void OSInitMutex(OSMutex*) { said_OSInitMutex(); }
GXB_STUB(OSInitThreadQueue) void OSInitThreadQueue(OSThreadQueue*) { said_OSInitThreadQueue(); }
GXB_STUB(OSIsThreadSuspended) BOOL OSIsThreadSuspended(OSThread*) { said_OSIsThreadSuspended(); return 0; }
GXB_STUB(OSIsThreadTerminated) BOOL OSIsThreadTerminated(OSThread*) { said_OSIsThreadTerminated(); return TRUE; }  // no thread was ever started
GXB_STUB(OSJamMessage) BOOL OSJamMessage(OSMessageQueue*, OSMessage, s32) { said_OSJamMessage(); return 0; }
GXB_STUB(OSJoinThread) BOOL OSJoinThread(OSThread*, void**) { said_OSJoinThread(); return 0; }
GXB_STUB(OSLockMutex) void OSLockMutex(OSMutex*) { said_OSLockMutex(); }
GXB_STUB(OSReceiveMessage) BOOL OSReceiveMessage(OSMessageQueue*, OSMessage* arg1, s32) { said_OSReceiveMessage(); if (arg1) *arg1 = nullptr; return FALSE; }  // the queue is empty
GXB_STUB(OSRestoreInterrupts) BOOL OSRestoreInterrupts(BOOL) { said_OSRestoreInterrupts(); return 0; }
GXB_STUB(OSResumeThread) s32 OSResumeThread(OSThread*) { said_OSResumeThread(); return 0; }
GXB_STUB(OSSendMessage) BOOL OSSendMessage(OSMessageQueue*, OSMessage, s32) { said_OSSendMessage(); return 0; }
GXB_STUB(OSSetAlarm) void OSSetAlarm(OSAlarm*, OSTime, OSAlarmHandler) { said_OSSetAlarm(); }
GXB_STUB(OSSetCurrentContext) void OSSetCurrentContext(OSContext*) { said_OSSetCurrentContext(); }
GXB_STUB(OSSetPeriodicAlarm) void OSSetPeriodicAlarm(OSAlarm*, OSTime, OSTime, OSAlarmHandler) { said_OSSetPeriodicAlarm(); }
GXB_STUB(OSSetThreadPriority) BOOL OSSetThreadPriority(OSThread*, OSPriority) { said_OSSetThreadPriority(); return 0; }
GXB_STUB(OSSleepThread) void OSSleepThread(OSThreadQueue*) { said_OSSleepThread(); }
GXB_STUB(OSSleepTicks) void OSSleepTicks(OSTime) { said_OSSleepTicks(); }
GXB_STUB(OSSuspendThread) s32 OSSuspendThread(OSThread*) { said_OSSuspendThread(); return 0; }
GXB_STUB(OSTicksToCalendarTime) void OSTicksToCalendarTime(OSTime, OSCalendarTime* arg1) { said_OSTicksToCalendarTime(); *arg1 = OSCalendarTime(); }
GXB_STUB(OSUnlockMutex) void OSUnlockMutex(OSMutex*) { said_OSUnlockMutex(); }
GXB_STUB(OSWakeupThread) void OSWakeupThread(OSThreadQueue*) { said_OSWakeupThread(); }
GXB_STUB(OSYieldThread) void OSYieldThread() { said_OSYieldThread(); }
GXB_STUB(PPCMfmsr) u32 PPCMfmsr() { said_PPCMfmsr(); return 0; }
GXB_STUB(PPCMtmsr) void PPCMtmsr(u32) { said_PPCMtmsr(); }
GXB_STUB(PPCSync) void PPCSync() { said_PPCSync(); }

// --- S06: disc and archives (24) ---

GXB_STUB(ARCChangeDir) BOOL ARCChangeDir(ARCHandle*, const char*) { said_ARCChangeDir(); return 0; }
GXB_STUB(ARCClose) BOOL ARCClose(ARCFileInfo*) { said_ARCClose(); return 0; }
GXB_STUB(ARCCloseDir) BOOL ARCCloseDir(ARCDir*) { said_ARCCloseDir(); return 0; }
GXB_STUB(ARCConvertPathToEntrynum) s32 ARCConvertPathToEntrynum(ARCHandle*, const char*) { said_ARCConvertPathToEntrynum(); return -1; }  // not found; 0 is the root folder
GXB_STUB(ARCFastOpen) BOOL ARCFastOpen(ARCHandle*, s32, ARCFileInfo*) { said_ARCFastOpen(); return 0; }
GXB_STUB(ARCGetLength) u32 ARCGetLength(ARCFileInfo*) { said_ARCGetLength(); return 0; }
GXB_STUB(ARCGetStartAddrInMem) void* ARCGetStartAddrInMem(ARCFileInfo*) { said_ARCGetStartAddrInMem(); return nullptr; }
GXB_STUB(ARCInitHandle) BOOL ARCInitHandle(void*, ARCHandle*) { said_ARCInitHandle(); return 0; }
GXB_STUB(ARCOpenDir) BOOL ARCOpenDir(ARCHandle*, const char*, ARCDir*) { said_ARCOpenDir(); return 0; }
GXB_STUB(ARCReadDir) BOOL ARCReadDir(ARCDir*, ARCDirEntry*) { said_ARCReadDir(); return 0; }
GXB_STUB(DVDCancel) s32 DVDCancel(DVDCommandBlock*) { said_DVDCancel(); return 0; }
GXB_STUB(DVDCheckDiskAsync) BOOL DVDCheckDiskAsync(DVDCommandBlock*, DVDCBCallback) { said_DVDCheckDiskAsync(); return 0; }
GXB_STUB(DVDClose) BOOL DVDClose(DVDFileInfo*) { said_DVDClose(); return 0; }
GXB_STUB(DVDCloseDir) BOOL DVDCloseDir(DVDDir*) { said_DVDCloseDir(); return 0; }
GXB_STUB(DVDConvertPathToEntrynum) s32 DVDConvertPathToEntrynum(const char*) { said_DVDConvertPathToEntrynum(); return -1; }  // not found; 0 is the root folder
GXB_STUB(DVDFastOpen) BOOL DVDFastOpen(s32, DVDFileInfo*) { said_DVDFastOpen(); return 0; }
GXB_STUB(DVDGetCommandBlockStatus) s32 DVDGetCommandBlockStatus(const DVDCommandBlock*) { said_DVDGetCommandBlockStatus(); return 0; }
GXB_STUB(DVDGetDriveStatus) s32 DVDGetDriveStatus() { said_DVDGetDriveStatus(); return 0; }
GXB_STUB(DVDInit) void DVDInit() { said_DVDInit(); }
GXB_STUB(DVDOpen) BOOL DVDOpen(const char*, DVDFileInfo*) { said_DVDOpen(); return 0; }
GXB_STUB(DVDOpenDir) BOOL DVDOpenDir(const char*, DVDDir*) { said_DVDOpenDir(); return 0; }
GXB_STUB(DVDReadAsyncPrio) BOOL DVDReadAsyncPrio(DVDFileInfo*, void*, s32, s32, DVDCallback, s32) { said_DVDReadAsyncPrio(); return 0; }
GXB_STUB(DVDReadDir) BOOL DVDReadDir(DVDDir*, DVDDirEntry*) { said_DVDReadDir(); return 0; }
GXB_STUB(DVDReadPrio) s32 DVDReadPrio(DVDFileInfo*, void*, s32, s32, s32) { said_DVDReadPrio(); return -3; }  // canceled: with any other error the game tries again forever

// --- S07: saves (11) ---

GXB_STUB(NANDCheck) s32 NANDCheck(u32, u32, u32*) { said_NANDCheck(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDClose) s32 NANDClose(NANDFileInfo*) { said_NANDClose(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDCreate) s32 NANDCreate(const char*, u8, u8) { said_NANDCreate(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDDelete) s32 NANDDelete(const char*) { said_NANDDelete(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDGetHomeDir) s32 NANDGetHomeDir(char*) { said_NANDGetHomeDir(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDGetLength) s32 NANDGetLength(NANDFileInfo*, u32* arg1) { said_NANDGetLength(); *arg1 = 0; return NAND_RESULT_NOEXISTS; }
GXB_STUB(NANDInitBanner) void NANDInitBanner(NANDBanner*, u32, const u16*, const u16*) { said_NANDInitBanner(); }
GXB_STUB(NANDMove) s32 NANDMove(const char*, const char*) { said_NANDMove(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDOpen) s32 NANDOpen(const char*, NANDFileInfo*, u8) { said_NANDOpen(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDRead) s32 NANDRead(NANDFileInfo*, void*, u32) { said_NANDRead(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDWrite) s32 NANDWrite(NANDFileInfo*, const void*, u32) { said_NANDWrite(); return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked

// --- S08: video (16) ---

GXB_STUB(VIConfigure) void VIConfigure(const GXRenderModeObj*) { said_VIConfigure(); }
GXB_STUB(VIEnableDimming) BOOL VIEnableDimming(BOOL) { said_VIEnableDimming(); return 0; }
GXB_STUB(VIFlush) void VIFlush() { said_VIFlush(); }
GXB_STUB(VIGetCurrentFrameBuffer) void* VIGetCurrentFrameBuffer() { said_VIGetCurrentFrameBuffer(); return nullptr; }
GXB_STUB(VIGetDTVStatus) u32 VIGetDTVStatus() { said_VIGetDTVStatus(); return 0; }
GXB_STUB(VIGetDimmingCount) u32 VIGetDimmingCount() { said_VIGetDimmingCount(); return 0; }
GXB_STUB(VIGetNextFrameBuffer) void* VIGetNextFrameBuffer() { said_VIGetNextFrameBuffer(); return nullptr; }
GXB_STUB(VIGetRetraceCount) u32 VIGetRetraceCount() { said_VIGetRetraceCount(); static u32 count; return ++count; }  // loops wait for it to change
GXB_STUB(VIGetTvFormat) u32 VIGetTvFormat() { said_VIGetTvFormat(); return 0; }
GXB_STUB(VIInit) void VIInit() { said_VIInit(); }
GXB_STUB(VISetBlack) void VISetBlack(BOOL) { said_VISetBlack(); }
GXB_STUB(VISetNextFrameBuffer) void VISetNextFrameBuffer(void*) { said_VISetNextFrameBuffer(); }
GXB_STUB(VISetPostRetraceCallback) VIRetraceCallback VISetPostRetraceCallback(VIRetraceCallback) { said_VISetPostRetraceCallback(); return nullptr; }
GXB_STUB(VISetPreRetraceCallback) VIRetraceCallback VISetPreRetraceCallback(VIRetraceCallback) { said_VISetPreRetraceCallback(); return nullptr; }
GXB_STUB(VISetTrapFilter) void VISetTrapFilter(VIBool) { said_VISetTrapFilter(); }
GXB_STUB(VIWaitForRetrace) void VIWaitForRetrace() { said_VIWaitForRetrace(); }

// --- G05: GX (138) ---

GXB_STUB(GXAbortFrame) void GXAbortFrame() { said_GXAbortFrame(); }
GXB_STUB(GXBegin) void GXBegin(GXPrimitive, GXVtxFmt, u16) { said_GXBegin(); }
GXB_STUB(GXCallDisplayList) void GXCallDisplayList(const void*, u32) { said_GXCallDisplayList(); }
GXB_STUB(GXClearVtxDesc) void GXClearVtxDesc() { said_GXClearVtxDesc(); }
GXB_STUB(GXCmd1f32) void GXCmd1f32(const f32) { said_GXCmd1f32(); }
GXB_STUB(GXCmd1u16) void GXCmd1u16(const u16) { said_GXCmd1u16(); }
GXB_STUB(GXCmd1u32) void GXCmd1u32(const u32) { said_GXCmd1u32(); }
GXB_STUB(GXCmd1u8) void GXCmd1u8(const u8) { said_GXCmd1u8(); }
GXB_STUB(GXColor1u32) void GXColor1u32(const u32) { said_GXColor1u32(); }
GXB_STUB(GXColor4u8) void GXColor4u8(const u8, const u8, const u8, const u8) { said_GXColor4u8(); }
GXB_STUB(GXCopyDisp) void GXCopyDisp(void*, GXBool) { said_GXCopyDisp(); }
GXB_STUB(GXCopyTex) void GXCopyTex(void*, GXBool) { said_GXCopyTex(); }
GXB_STUB(GXDisableBreakPt) void GXDisableBreakPt() { said_GXDisableBreakPt(); }
GXB_STUB(GXDrawDone) void GXDrawDone() { said_GXDrawDone(); }
GXB_STUB(GXEnableBreakPt) void GXEnableBreakPt(void*) { said_GXEnableBreakPt(); }
GXB_STUB(GXEnableTexOffsets) void GXEnableTexOffsets(GXTexCoordID, GXBool, GXBool) { said_GXEnableTexOffsets(); }
GXB_STUB(GXFlush) void GXFlush() { said_GXFlush(); }
GXB_STUB(GXGetCPUFifo) GXBool GXGetCPUFifo(GXFifoObj*) { said_GXGetCPUFifo(); return 0; }
GXB_STUB(GXGetFifoPtrs) void GXGetFifoPtrs(const GXFifoObj*, void** arg1, void** arg2) { said_GXGetFifoPtrs(); *arg1 = *arg2 = nullptr; }
GXB_STUB(GXGetGPStatus) void GXGetGPStatus(GXBool* arg0, GXBool* arg1, GXBool* arg2, GXBool* arg3, GXBool* arg4) { said_GXGetGPStatus(); *arg0 = *arg1 = *arg4 = GX_FALSE; *arg2 = *arg3 = GX_TRUE; }  // idle
GXB_STUB(GXGetNumXfbLines) u16 GXGetNumXfbLines(u16 arg0, f32) { said_GXGetNumXfbLines(); return arg0; }  // as many lines as were drawn
GXB_STUB(GXGetProjectionv) void GXGetProjectionv(f32* ptr) { said_GXGetProjectionv(); for (int i = 0; i < 7; ++i) ptr[i] = 0.0f; }
GXB_STUB(GXGetTexBufferSize) u32 GXGetTexBufferSize(u16, u16, u32, GXBool, u8) { said_GXGetTexBufferSize(); return 0; }
GXB_STUB(GXGetTexObjAll) void GXGetTexObjAll(const GXTexObj*, void** arg1, u16* arg2, u16* arg3, GXTexFmt* arg4, GXTexWrapMode* arg5, GXTexWrapMode* arg6, GXBool* arg7) { said_GXGetTexObjAll(); *arg1 = nullptr; *arg2 = *arg3 = 0; *arg4 = GX_TF_I4; *arg5 = *arg6 = GX_CLAMP; *arg7 = GX_FALSE; }
GXB_STUB(GXGetTexObjLODAll) void GXGetTexObjLODAll(const GXTexObj*, GXTexFilter* arg1, GXTexFilter* arg2, f32* arg3, f32* arg4, f32* arg5, GXBool* arg6, GXBool* arg7, GXAnisotropy* arg8) { said_GXGetTexObjLODAll(); *arg1 = *arg2 = GX_NEAR; *arg3 = *arg4 = *arg5 = 0.0f; *arg6 = *arg7 = GX_FALSE; *arg8 = GX_ANISO_1; }
GXB_STUB(GXGetTexObjTlut) u32 GXGetTexObjTlut(const GXTexObj*) { said_GXGetTexObjTlut(); return 0; }
GXB_STUB(GXGetViewportv) void GXGetViewportv(f32* arg0) { said_GXGetViewportv(); for (int i = 0; i < 6; ++i) arg0[i] = 0.0f; }
GXB_STUB(GXGetYScaleFactor) f32 GXGetYScaleFactor(u16, u16) { said_GXGetYScaleFactor(); return 1.0f; }
GXB_STUB(GXInit) GXFifoObj* GXInit(void*, u32) { said_GXInit(); return nullptr; }
GXB_STUB(GXInitLightAttn) void GXInitLightAttn(GXLightObj*, f32, f32, f32, f32, f32, f32) { said_GXInitLightAttn(); }
GXB_STUB(GXInitLightColor) void GXInitLightColor(GXLightObj*, GXColor) { said_GXInitLightColor(); }
GXB_STUB(GXInitLightDir) void GXInitLightDir(GXLightObj*, f32, f32, f32) { said_GXInitLightDir(); }
GXB_STUB(GXInitLightDistAttn) void GXInitLightDistAttn(GXLightObj*, f32, f32, GXDistAttnFn) { said_GXInitLightDistAttn(); }
GXB_STUB(GXInitLightPos) void GXInitLightPos(GXLightObj*, f32, f32, f32) { said_GXInitLightPos(); }
GXB_STUB(GXInitLightSpot) void GXInitLightSpot(GXLightObj*, f32, GXSpotFn) { said_GXInitLightSpot(); }
GXB_STUB(GXInitSpecularDir) void GXInitSpecularDir(GXLightObj*, f32, f32, f32) { said_GXInitSpecularDir(); }
GXB_STUB(GXInitSpecularDirHA) void GXInitSpecularDirHA(GXLightObj*, f32, f32, f32, f32, f32, f32) { said_GXInitSpecularDirHA(); }
GXB_STUB(GXInitTexCacheRegion) void GXInitTexCacheRegion(GXTexRegion*, GXBool, u32, GXTexCacheSize, u32, GXTexCacheSize) { said_GXInitTexCacheRegion(); }
GXB_STUB(GXInitTexObj) void GXInitTexObj(GXTexObj*, void*, u16, u16, GXTexFmt, GXTexWrapMode, GXTexWrapMode, GXBool) { said_GXInitTexObj(); }
GXB_STUB(GXInitTexObjCI) void GXInitTexObjCI(GXTexObj*, void*, u16, u16, GXCITexFmt, GXTexWrapMode, GXTexWrapMode, GXBool, u32) { said_GXInitTexObjCI(); }
GXB_STUB(GXInitTexObjLOD) void GXInitTexObjLOD(GXTexObj*, GXTexFilter, GXTexFilter, f32, f32, f32, GXBool, GXBool, GXAnisotropy) { said_GXInitTexObjLOD(); }
GXB_STUB(GXInitTexObjTlut) void GXInitTexObjTlut(GXTexObj*, u32) { said_GXInitTexObjTlut(); }
GXB_STUB(GXInitTlutObj) void GXInitTlutObj(GXTlutObj*, void*, GXTlutFmt, u16) { said_GXInitTlutObj(); }
GXB_STUB(GXInvalidateTexAll) void GXInvalidateTexAll() { said_GXInvalidateTexAll(); }
GXB_STUB(GXInvalidateVtxCache) void GXInvalidateVtxCache() { said_GXInvalidateVtxCache(); }
GXB_STUB(GXLoadLightObjImm) void GXLoadLightObjImm(const GXLightObj*, GXLightID) { said_GXLoadLightObjImm(); }
GXB_STUB(GXLoadNrmMtxImm) void GXLoadNrmMtxImm(const f32 (*)[4], u32) { said_GXLoadNrmMtxImm(); }
GXB_STUB(GXLoadPosMtxImm) void GXLoadPosMtxImm(const f32 (*)[4], u32) { said_GXLoadPosMtxImm(); }
GXB_STUB(GXLoadTexMtxImm) void GXLoadTexMtxImm(const f32 (*)[4], u32, GXTexMtxType) { said_GXLoadTexMtxImm(); }
GXB_STUB(GXLoadTexMtxIndx) void GXLoadTexMtxIndx(u16, u32, GXTexMtxType) { said_GXLoadTexMtxIndx(); }
GXB_STUB(GXLoadTexObj) void GXLoadTexObj(const GXTexObj*, GXTexMapID) { said_GXLoadTexObj(); }
GXB_STUB(GXLoadTlut) void GXLoadTlut(const GXTlutObj*, u32) { said_GXLoadTlut(); }
GXB_STUB(GXNormal3f32) void GXNormal3f32(const f32, const f32, const f32) { said_GXNormal3f32(); }
GXB_DATA GXRenderModeObj GXNtsc480Int = {  // not a stub: the SDK's values
    VI_TVMODE_NTSC_INT, 640, 480, 480, 40, 0, 640, 480, VI_XFBMODE_DF, GX_FALSE, GX_FALSE,
    {{6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}},
    {8, 8, 10, 12, 10, 8, 8}};
GXB_STUB(GXPeekARGB) void GXPeekARGB(u16, u16, u32* color) { said_GXPeekARGB(); *color = 0; }
GXB_STUB(GXPeekZ) void GXPeekZ(u16, u16, u32* z) { said_GXPeekZ(); *z = 0xFFFFFF; }  // nothing in front
GXB_STUB(GXPixModeSync) void GXPixModeSync() { said_GXPixModeSync(); }
GXB_STUB(GXPokeAlphaRead) void GXPokeAlphaRead(GXAlphaReadMode) { said_GXPokeAlphaRead(); }
GXB_STUB(GXPosition1x8) void GXPosition1x8(const u8) { said_GXPosition1x8(); }
GXB_STUB(GXPosition2f32) void GXPosition2f32(const f32, const f32) { said_GXPosition2f32(); }
GXB_STUB(GXPosition2u16) void GXPosition2u16(const u16, const u16) { said_GXPosition2u16(); }
GXB_STUB(GXPosition3f32) void GXPosition3f32(const f32, const f32, const f32) { said_GXPosition3f32(); }
GXB_STUB(GXPosition3s16) void GXPosition3s16(const s16, const s16, const s16) { said_GXPosition3s16(); }
GXB_STUB(GXPosition3u8) void GXPosition3u8(const u8, const u8, const u8) { said_GXPosition3u8(); }
GXB_STUB(GXProject) void GXProject(f32, f32, f32, const f32 (*)[4], const f32*, const f32*, f32* pScreenX, f32* pScreenY, f32* pScreenZ) { said_GXProject(); *pScreenX = *pScreenY = *pScreenZ = 0.0f; }
GXB_STUB(GXReadXfRasMetric) void GXReadXfRasMetric(u32* arg0, u32* arg1, u32* arg2, u32* arg3) { said_GXReadXfRasMetric(); *arg0 = *arg1 = *arg2 = *arg3 = 0; }
GXB_STUB(GXSetAlphaCompare) void GXSetAlphaCompare(GXCompare, u8, GXAlphaOp, GXCompare, u8) { said_GXSetAlphaCompare(); }
GXB_STUB(GXSetAlphaUpdate) void GXSetAlphaUpdate(GXBool) { said_GXSetAlphaUpdate(); }
GXB_STUB(GXSetArray) void GXSetArray(GXAttr, const void*, u8) { said_GXSetArray(); }
GXB_STUB(GXSetBlendMode) void GXSetBlendMode(GXBlendMode, GXBlendFactor, GXBlendFactor, GXLogicOp) { said_GXSetBlendMode(); }
GXB_STUB(GXSetChanAmbColor) void GXSetChanAmbColor(GXChannelID, GXColor) { said_GXSetChanAmbColor(); }
GXB_STUB(GXSetChanCtrl) void GXSetChanCtrl(GXChannelID, GXBool, GXColorSrc, GXColorSrc, u32, GXDiffuseFn, GXAttnFn) { said_GXSetChanCtrl(); }
GXB_STUB(GXSetChanMatColor) void GXSetChanMatColor(GXChannelID, GXColor) { said_GXSetChanMatColor(); }
GXB_STUB(GXSetClipMode) void GXSetClipMode(GXClipMode) { said_GXSetClipMode(); }
GXB_STUB(GXSetCoPlanar) void GXSetCoPlanar(GXBool) { said_GXSetCoPlanar(); }
GXB_STUB(GXSetColorUpdate) void GXSetColorUpdate(GXBool) { said_GXSetColorUpdate(); }
GXB_STUB(GXSetCopyClamp) void GXSetCopyClamp(GXFBClamp) { said_GXSetCopyClamp(); }
GXB_STUB(GXSetCopyClear) void GXSetCopyClear(GXColor, u32) { said_GXSetCopyClear(); }
GXB_STUB(GXSetCopyFilter) void GXSetCopyFilter(GXBool, const u8 (*)[2], GXBool, const u8*) { said_GXSetCopyFilter(); }
GXB_STUB(GXSetCullMode) void GXSetCullMode(GXCullMode) { said_GXSetCullMode(); }
GXB_STUB(GXSetCurrentMtx) void GXSetCurrentMtx(u32) { said_GXSetCurrentMtx(); }
GXB_STUB(GXSetDispCopyDst) void GXSetDispCopyDst(u16, u16) { said_GXSetDispCopyDst(); }
GXB_STUB(GXSetDispCopyGamma) void GXSetDispCopyGamma(GXGamma) { said_GXSetDispCopyGamma(); }
GXB_STUB(GXSetDispCopySrc) void GXSetDispCopySrc(u16, u16, u16, u16) { said_GXSetDispCopySrc(); }
GXB_STUB(GXSetDispCopyYScale) u32 GXSetDispCopyYScale(f32) { said_GXSetDispCopyYScale(); return 0; }
GXB_STUB(GXSetDither) void GXSetDither(GXBool) { said_GXSetDither(); }
GXB_STUB(GXSetDrawDone) void GXSetDrawDone() { said_GXSetDrawDone(); }
GXB_STUB(GXSetDrawDoneCallback) GXDrawDoneCallback GXSetDrawDoneCallback(GXDrawDoneCallback) { said_GXSetDrawDoneCallback(); return nullptr; }
GXB_STUB(GXSetDrawSync) void GXSetDrawSync(u16) { said_GXSetDrawSync(); }
GXB_STUB(GXSetDrawSyncCallback) GXDrawSyncCallback GXSetDrawSyncCallback(GXDrawSyncCallback) { said_GXSetDrawSyncCallback(); return nullptr; }
GXB_STUB(GXSetDstAlpha) void GXSetDstAlpha(GXBool, u8) { said_GXSetDstAlpha(); }
GXB_STUB(GXSetFog) void GXSetFog(GXFogType, f32, f32, f32, f32, GXColor) { said_GXSetFog(); }
GXB_STUB(GXSetFogRangeAdj) void GXSetFogRangeAdj(GXBool, u16, const GXFogAdjTable*) { said_GXSetFogRangeAdj(); }
GXB_STUB(GXSetIndTexCoordScale) void GXSetIndTexCoordScale(GXIndTexStageID, GXIndTexScale, GXIndTexScale) { said_GXSetIndTexCoordScale(); }
GXB_STUB(GXSetIndTexMtx) void GXSetIndTexMtx(GXIndTexMtxID, const f32 (*)[3], s8) { said_GXSetIndTexMtx(); }
GXB_STUB(GXSetIndTexOrder) void GXSetIndTexOrder(GXIndTexStageID, GXTexCoordID, GXTexMapID) { said_GXSetIndTexOrder(); }
GXB_STUB(GXSetLineWidth) void GXSetLineWidth(u8, GXTexOffset) { said_GXSetLineWidth(); }
GXB_STUB(GXSetMisc) void GXSetMisc(GXMiscToken, u32) { said_GXSetMisc(); }
GXB_STUB(GXSetNumChans) void GXSetNumChans(u8) { said_GXSetNumChans(); }
GXB_STUB(GXSetNumIndStages) void GXSetNumIndStages(u8) { said_GXSetNumIndStages(); }
GXB_STUB(GXSetNumTevStages) void GXSetNumTevStages(u8) { said_GXSetNumTevStages(); }
GXB_STUB(GXSetNumTexGens) void GXSetNumTexGens(u8) { said_GXSetNumTexGens(); }
GXB_STUB(GXSetPixelFmt) void GXSetPixelFmt(GXPixelFmt, GXZFmt16) { said_GXSetPixelFmt(); }
GXB_STUB(GXSetPointSize) void GXSetPointSize(u8, GXTexOffset) { said_GXSetPointSize(); }
GXB_STUB(GXSetProjection) void GXSetProjection(const f32 (*)[4], GXProjectionType) { said_GXSetProjection(); }
GXB_STUB(GXSetScissor) void GXSetScissor(u32, u32, u32, u32) { said_GXSetScissor(); }
GXB_STUB(GXSetScissorBoxOffset) void GXSetScissorBoxOffset(s32, s32) { said_GXSetScissorBoxOffset(); }
GXB_STUB(GXSetTevAlphaIn) void GXSetTevAlphaIn(GXTevStageID, GXTevAlphaArg, GXTevAlphaArg, GXTevAlphaArg, GXTevAlphaArg) { said_GXSetTevAlphaIn(); }
GXB_STUB(GXSetTevAlphaOp) void GXSetTevAlphaOp(GXTevStageID, GXTevOp, GXTevBias, GXTevScale, GXBool, GXTevRegID) { said_GXSetTevAlphaOp(); }
GXB_STUB(GXSetTevColor) void GXSetTevColor(GXTevRegID, GXColor) { said_GXSetTevColor(); }
GXB_STUB(GXSetTevColorIn) void GXSetTevColorIn(GXTevStageID, GXTevColorArg, GXTevColorArg, GXTevColorArg, GXTevColorArg) { said_GXSetTevColorIn(); }
GXB_STUB(GXSetTevColorOp) void GXSetTevColorOp(GXTevStageID, GXTevOp, GXTevBias, GXTevScale, GXBool, GXTevRegID) { said_GXSetTevColorOp(); }
GXB_STUB(GXSetTevColorS10) void GXSetTevColorS10(GXTevRegID, GXColorS10) { said_GXSetTevColorS10(); }
GXB_STUB(GXSetTevDirect) void GXSetTevDirect(GXTevStageID) { said_GXSetTevDirect(); }
GXB_STUB(GXSetTevIndWarp) void GXSetTevIndWarp(GXTevStageID, GXIndTexStageID, GXBool, GXBool, GXIndTexMtxID) { said_GXSetTevIndWarp(); }
GXB_STUB(GXSetTevIndirect) void GXSetTevIndirect(GXTevStageID, GXIndTexStageID, GXIndTexFormat, GXIndTexBiasSel, GXIndTexMtxID, GXIndTexWrap, GXIndTexWrap, GXBool, GXBool, GXIndTexAlphaSel) { said_GXSetTevIndirect(); }
GXB_STUB(GXSetTevKAlphaSel) void GXSetTevKAlphaSel(GXTevStageID, GXTevKAlphaSel) { said_GXSetTevKAlphaSel(); }
GXB_STUB(GXSetTevKColor) void GXSetTevKColor(GXTevKColorID, GXColor) { said_GXSetTevKColor(); }
GXB_STUB(GXSetTevKColorSel) void GXSetTevKColorSel(GXTevStageID, GXTevKColorSel) { said_GXSetTevKColorSel(); }
GXB_STUB(GXSetTevOp) void GXSetTevOp(GXTevStageID, GXTevMode) { said_GXSetTevOp(); }
GXB_STUB(GXSetTevOrder) void GXSetTevOrder(GXTevStageID, GXTexCoordID, GXTexMapID, GXChannelID) { said_GXSetTevOrder(); }
GXB_STUB(GXSetTevSwapMode) void GXSetTevSwapMode(GXTevStageID, GXTevSwapSel, GXTevSwapSel) { said_GXSetTevSwapMode(); }
GXB_STUB(GXSetTevSwapModeTable) void GXSetTevSwapModeTable(GXTevSwapSel, GXTevColorChan, GXTevColorChan, GXTevColorChan, GXTevColorChan) { said_GXSetTevSwapModeTable(); }
GXB_STUB(GXSetTexCoordGen2) void GXSetTexCoordGen2(GXTexCoordID, GXTexGenType, GXTexGenSrc, u32, GXBool, u32) { said_GXSetTexCoordGen2(); }
GXB_STUB(GXSetTexCoordScaleManually) void GXSetTexCoordScaleManually(GXTexCoordID, GXBool, u16, u16) { said_GXSetTexCoordScaleManually(); }
GXB_STUB(GXSetTexCopyDst) void GXSetTexCopyDst(u16, u16, GXTexFmt, GXBool) { said_GXSetTexCopyDst(); }
GXB_STUB(GXSetTexCopySrc) void GXSetTexCopySrc(u16, u16, u16, u16) { said_GXSetTexCopySrc(); }
GXB_STUB(GXSetViewport) void GXSetViewport(f32, f32, f32, f32, f32, f32) { said_GXSetViewport(); }
GXB_STUB(GXSetVtxAttrFmt) void GXSetVtxAttrFmt(GXVtxFmt, GXAttr, GXCompCnt, GXCompType, u8) { said_GXSetVtxAttrFmt(); }
GXB_STUB(GXSetVtxDesc) void GXSetVtxDesc(GXAttr, GXAttrType) { said_GXSetVtxDesc(); }
GXB_STUB(GXSetZCompLoc) void GXSetZCompLoc(GXBool) { said_GXSetZCompLoc(); }
GXB_STUB(GXSetZMode) void GXSetZMode(GXBool, GXCompare, GXBool) { said_GXSetZMode(); }
GXB_STUB(GXSetZScaleOffset) void GXSetZScaleOffset(f32, f32) { said_GXSetZScaleOffset(); }
GXB_STUB(GXSetZTexture) void GXSetZTexture(GXZTexOp, GXTexFmt, u32) { said_GXSetZTexture(); }
GXB_STUB(GXTexCoord2f32) void GXTexCoord2f32(const f32, const f32) { said_GXTexCoord2f32(); }
GXB_STUB(GXTexCoord2s16) void GXTexCoord2s16(const s16, const s16) { said_GXTexCoord2s16(); }
GXB_STUB(GXTexCoord2u16) void GXTexCoord2u16(const u16, const u16) { said_GXTexCoord2u16(); }
GXB_STUB(GXTexCoord2u8) void GXTexCoord2u8(const u8, const u8) { said_GXTexCoord2u8(); }
GXB_STUB(GXTexModeSync) void GXTexModeSync() { said_GXTexModeSync(); }
GXB_DATA volatile PPCWGPipe gxfifo;  // only written to

// --- G06: display lists written by the CPU (29) ---

GXB_STUB(GDFlushCurrToMem) void GDFlushCurrToMem() { said_GDFlushCurrToMem(); }
GXB_STUB(GDInitGDLObj) void GDInitGDLObj(GDLObj* arg0, void* arg1, u32 arg2) { said_GDInitGDLObj(); arg0->start = arg0->ptr = static_cast<u8*>(arg1); arg0->length = arg2; arg0->top = arg0->start + arg2; }  // inline code writes there
GXB_STUB(GDOverflowed) void GDOverflowed() { said_GDOverflowed(); }
GXB_STUB(GDPadCurr32) void GDPadCurr32() { said_GDPadCurr32(); }
GXB_STUB(GDSetAlphaCompare) void GDSetAlphaCompare(GXCompare, u8, GXAlphaOp, GXCompare, u8) { said_GDSetAlphaCompare(); }
GXB_STUB(GDSetArray) void GDSetArray(GXAttr, const void*, u8) { said_GDSetArray(); }
GXB_STUB(GDSetArrayRaw) void GDSetArrayRaw(GXAttr, u32, u8) { said_GDSetArrayRaw(); }
GXB_STUB(GDSetBlendMode) void GDSetBlendMode(GXBlendMode, GXBlendFactor, GXBlendFactor, GXLogicOp) { said_GDSetBlendMode(); }
GXB_STUB(GDSetBlendModeEtc) void GDSetBlendModeEtc(GXBlendMode, GXBlendFactor, GXBlendFactor, GXLogicOp, GXBool, GXBool, GXBool) { said_GDSetBlendModeEtc(); }
GXB_STUB(GDSetChanAmbColor) void GDSetChanAmbColor(GXChannelID, GXColor) { said_GDSetChanAmbColor(); }
GXB_STUB(GDSetChanCtrl) void GDSetChanCtrl(GXChannelID, GXBool, GXColorSrc, GXColorSrc, u32, GXDiffuseFn, GXAttnFn) { said_GDSetChanCtrl(); }
GXB_STUB(GDSetChanMatColor) void GDSetChanMatColor(GXChannelID, GXColor) { said_GDSetChanMatColor(); }
GXB_STUB(GDSetCullMode) void GDSetCullMode(GXCullMode) { said_GDSetCullMode(); }
GXB_STUB(GDSetCurrentMtx) void GDSetCurrentMtx(u32, u32, u32, u32, u32, u32, u32, u32, u32) { said_GDSetCurrentMtx(); }
GXB_STUB(GDSetDstAlpha) void GDSetDstAlpha(GXBool, u8) { said_GDSetDstAlpha(); }
GXB_STUB(GDSetFog) void GDSetFog(GXFogType, f32, f32, f32, f32, GXColor) { said_GDSetFog(); }
GXB_STUB(GDSetGenMode) void GDSetGenMode(u8, u8, u8) { said_GDSetGenMode(); }
GXB_STUB(GDSetGenMode2) void GDSetGenMode2(u8, u8, u8, u8, GXCullMode) { said_GDSetGenMode2(); }
GXB_STUB(GDSetTevAlphaCalcAndSwap) void GDSetTevAlphaCalcAndSwap(GXTevStageID, GXTevAlphaArg, GXTevAlphaArg, GXTevAlphaArg, GXTevAlphaArg, GXTevOp, GXTevBias, GXTevScale, GXBool, GXTevRegID, GXTevSwapSel, GXTevSwapSel) { said_GDSetTevAlphaCalcAndSwap(); }
GXB_STUB(GDSetTevColor) void GDSetTevColor(GXTevRegID, GXColor) { said_GDSetTevColor(); }
GXB_STUB(GDSetTevColorCalc) void GDSetTevColorCalc(GXTevStageID, GXTevColorArg, GXTevColorArg, GXTevColorArg, GXTevColorArg, GXTevOp, GXTevBias, GXTevScale, GXBool, GXTevRegID) { said_GDSetTevColorCalc(); }
GXB_STUB(GDSetTevDirect) void GDSetTevDirect(GXTevStageID) { said_GDSetTevDirect(); }
GXB_STUB(GDSetTevOrder) void GDSetTevOrder(GXTevStageID, GXTexCoordID, GXTexMapID, GXChannelID, GXTexCoordID, GXTexMapID, GXChannelID) { said_GDSetTevOrder(); }
GXB_STUB(GDSetTexCoordGen) void GDSetTexCoordGen(GXTexCoordID, GXTexGenType, GXTexGenSrc, GXBool, u32) { said_GDSetTexCoordGen(); }
GXB_STUB(GDSetTexImgAttr) void GDSetTexImgAttr(GXTexMapID, u16, u16, GXTexFmt) { said_GDSetTexImgAttr(); }
GXB_STUB(GDSetTexImgPtr) void GDSetTexImgPtr(GXTexMapID, void*) { said_GDSetTexImgPtr(); }
GXB_STUB(GDSetTexLookupMode) void GDSetTexLookupMode(GXTexMapID, GXTexWrapMode, GXTexWrapMode, GXTexFilter, GXTexFilter, f32, f32, f32, GXBool, GXBool, GXAnisotropy) { said_GDSetTexLookupMode(); }
GXB_STUB(GDSetVtxDescv) void GDSetVtxDescv(const GXVtxDescList*) { said_GDSetVtxDescv(); }
GXB_STUB(GDSetZMode) void GDSetZMode(GXBool, GXCompare, GXBool) { said_GDSetZMode(); }
GXB_DATA GDLObj* __GDCurrentDL;

// --- G07: texture palettes (2) ---

GXB_STUB(TPLBind) void TPLBind(TPLPalettePtr) { said_TPLBind(); }
GXB_STUB(TPLGet) TPLDescriptorPtr TPLGet(TPLPalettePtr, u32) { said_TPLGet(); return nullptr; }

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
GXB_STUB(DSPCheckMailToDSP) u32 DSPCheckMailToDSP() { said_DSPCheckMailToDSP(); return 0; }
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

// --- I02: Remote and Nunchuk (24) ---

GXB_STUB(KPADInit) void KPADInit() { said_KPADInit(); }
GXB_STUB(KPADRead) s32 KPADRead(s32, KPADStatus*, u32) { said_KPADRead(); return 0; }
GXB_STUB(KPADReset) void KPADReset() { said_KPADReset(); }
GXB_STUB(KPADSetAccParam) void KPADSetAccParam(s32, f32, f32) { said_KPADSetAccParam(); }
GXB_STUB(KPADSetBtnRepeat) void KPADSetBtnRepeat(s32, f32, f32) { said_KPADSetBtnRepeat(); }
GXB_STUB(KPADSetDistParam) void KPADSetDistParam(s32, f32, f32) { said_KPADSetDistParam(); }
GXB_STUB(KPADSetHoriParam) void KPADSetHoriParam(s32, f32, f32) { said_KPADSetHoriParam(); }
GXB_STUB(KPADSetPosParam) void KPADSetPosParam(s32, f32, f32) { said_KPADSetPosParam(); }
GXB_STUB(KPADSetSensorHeight) void KPADSetSensorHeight(s32, f32) { said_KPADSetSensorHeight(); }
GXB_STUB(WPADCanSendStreamData) BOOL WPADCanSendStreamData(s32) { said_WPADCanSendStreamData(); return 0; }
GXB_STUB(WPADControlMotor) void WPADControlMotor(s32, u32) { said_WPADControlMotor(); }
GXB_STUB(WPADControlSpeaker) s32 WPADControlSpeaker(s32, u32, WPADCallback) { said_WPADControlSpeaker(); return WPAD_ERR_NO_CONTROLLER; }
GXB_STUB(WPADDisconnect) void WPADDisconnect(s32) { said_WPADDisconnect(); }
GXB_STUB(WPADGetInfoAsync) s32 WPADGetInfoAsync(s32, WPADInfo*, WPADCallback) { said_WPADGetInfoAsync(); return WPAD_ERR_NO_CONTROLLER; }
GXB_STUB(WPADGetSensorBarPosition) u8 WPADGetSensorBarPosition() { said_WPADGetSensorBarPosition(); return 0; }
GXB_STUB(WPADGetSpeakerVolume) u8 WPADGetSpeakerVolume() { said_WPADGetSpeakerVolume(); return 0; }
GXB_STUB(WPADGetWorkMemorySize) u32 WPADGetWorkMemorySize() { said_WPADGetWorkMemorySize(); return 0; }
GXB_STUB(WPADIsSpeakerEnabled) BOOL WPADIsSpeakerEnabled(s32) { said_WPADIsSpeakerEnabled(); return 0; }
GXB_STUB(WPADProbe) s32 WPADProbe(s32, u32* type) { said_WPADProbe(); if (type) *type = WPAD_DEV_NOT_FOUND; return WPAD_ERR_NO_CONTROLLER; }
GXB_STUB(WPADRegisterAllocator) void WPADRegisterAllocator(WPADAlloc, WPADFree) { said_WPADRegisterAllocator(); }
GXB_STUB(WPADSendStreamData) s32 WPADSendStreamData(s32, void*, u16) { said_WPADSendStreamData(); return WPAD_ERR_NO_CONTROLLER; }
GXB_STUB(WPADSetAutoSleepTime) void WPADSetAutoSleepTime(u8) { said_WPADSetAutoSleepTime(); }
GXB_STUB(WPADSetConnectCallback) WPADConnectCallback WPADSetConnectCallback(s32, WPADConnectCallback) { said_WPADSetConnectCallback(); return nullptr; }
GXB_STUB(WPADSetExtensionCallback) WPADExtensionCallback WPADSetExtensionCallback(s32, WPADExtensionCallback) { said_WPADSetExtensionCallback(); return nullptr; }

}  // extern "C"

// --- nobody: game code Petari has no body for, and the meaning isn't established (1) ---

// Only two Picture constructors use it. Neither is on the disc, and nothing calls them.
#ifndef GXB_HOST  // it needs the rest of the class, and the host build has no game yet
GXB_STUB(_ZN4nw4r3lyt4PaneC2Ev) nw4r::lyt::Pane::Pane() { said__ZN4nw4r3lyt4PaneC2Ev(); Init(); }
#endif
