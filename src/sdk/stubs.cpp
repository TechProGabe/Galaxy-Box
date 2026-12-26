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

extern "C" void gxb_log_stub(const char* name);  // src/hw/main.cpp

#define GXB_STUB(name) __attribute__((weak, noinline, section(".text$gxbstub$" #name)))
#define GXB_DATA __attribute__((weak))
#define GXB_SAY do { static bool said; if (!said) { said = true; gxb_log_stub(__func__); } } while (0)

extern "C" {


// --- Wii only: Miis, mail, system settings, loadable modules, the Wii's menu and power button. D09 and S07 decide what stays (52) ---

GXB_STUB(NWC24CloseLib) NWC24Err NWC24CloseLib() { GXB_SAY; return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24CommitMsg) NWC24Err NWC24CommitMsg(NWC24MsgObj*) { GXB_SAY; return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24GetErrorCode) s32 NWC24GetErrorCode() { GXB_SAY; return 0; }
GXB_STUB(NWC24GetMsgSize) NWC24Err NWC24GetMsgSize(const NWC24MsgObj*, u32*) { GXB_SAY; return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24GetMyUserId) NWC24Err NWC24GetMyUserId(NWC24UserId*) { GXB_SAY; return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24InitMsgObj) NWC24Err NWC24InitMsgObj(NWC24MsgObj*, NWC24MsgType) { GXB_SAY; return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24OpenLib) NWC24Err NWC24OpenLib(void*) { GXB_SAY; return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24SetMsgAltName) NWC24Err NWC24SetMsgAltName(NWC24MsgObj*, const u16*, u32) { GXB_SAY; return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24SetMsgAttached) NWC24Err NWC24SetMsgAttached(NWC24MsgObj*, const char*, u32, NWC24MIMEType) { GXB_SAY; return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24SetMsgLedPattern) NWC24Err NWC24SetMsgLedPattern(NWC24MsgObj*, u16) { GXB_SAY; return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24SetMsgMBNoReply) NWC24Err NWC24SetMsgMBNoReply(NWC24MsgObj*, BOOL) { GXB_SAY; return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24SetMsgText) NWC24Err NWC24SetMsgText(NWC24MsgObj*, const char*, u32, NWC24Charset, NWC24Encoding) { GXB_SAY; return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(NWC24SetMsgToId) NWC24Err NWC24SetMsgToId(NWC24MsgObj*, NWC24UserId) { GXB_SAY; return NWC24_ERR_DISABLED; }  // 0 would mean it worked
GXB_STUB(OSGetResetButtonState) BOOL OSGetResetButtonState() { GXB_SAY; return 0; }
GXB_STUB(OSRebootSystem) void OSRebootSystem() { GXB_SAY; __builtin_trap(); }  // never returns on the Wii
GXB_STUB(OSRegisterVersion) void OSRegisterVersion(const char*) { GXB_SAY; }
GXB_STUB(OSRestart) void OSRestart(u32) { GXB_SAY; __builtin_trap(); }  // never returns on the Wii
GXB_STUB(OSReturnToMenu) void OSReturnToMenu() { GXB_SAY; __builtin_trap(); }  // never returns on the Wii
GXB_STUB(OSSetPowerCallback) OSPowerCallback OSSetPowerCallback(OSPowerCallback) { GXB_SAY; return nullptr; }
GXB_STUB(OSShutdownSystem) void OSShutdownSystem() { GXB_SAY; __builtin_trap(); }  // never returns on the Wii
GXB_STUB(RFLDrawOpa) void RFLDrawOpa(const RFLCharModel*) { GXB_SAY; }
GXB_STUB(RFLDrawOpaCore) void RFLDrawOpaCore(const RFLCharModel*, const RFLDrawCoreSetting*) { GXB_SAY; }
GXB_STUB(RFLDrawXlu) void RFLDrawXlu(const RFLCharModel*) { GXB_SAY; }
GXB_STUB(RFLDrawXluCore) void RFLDrawXluCore(const RFLCharModel*, const RFLDrawCoreSetting*) { GXB_SAY; }
GXB_STUB(RFLExit) void RFLExit() { GXB_SAY; }
GXB_STUB(RFLGetAdditionalInfo) RFLErrcode RFLGetAdditionalInfo(RFLAdditionalInfo*, RFLDataSource, struct RFLMiddleDB*, u16) { GXB_SAY; return RFLErrcode_NotAvailable; }  // 0 would mean it worked
GXB_STUB(RFLGetAsyncStatus) RFLErrcode RFLGetAsyncStatus() { GXB_SAY; return RFLErrcode_NotAvailable; }  // 0 would mean it worked
GXB_STUB(RFLGetLastReason) s32 RFLGetLastReason() { GXB_SAY; return 0; }
GXB_STUB(RFLGetModelBufferSize) u32 RFLGetModelBufferSize(RFLResolution, u32) { GXB_SAY; return 0; }
GXB_STUB(RFLGetWorkSize) u32 RFLGetWorkSize(BOOL) { GXB_SAY; return 0; }
GXB_STUB(RFLInitCharModel) RFLErrcode RFLInitCharModel(RFLCharModel*, RFLDataSource, struct RFLMiddleDB*, u16, void*, RFLResolution, u32) { GXB_SAY; return RFLErrcode_NotAvailable; }  // 0 would mean it worked
GXB_STUB(RFLInitResAsync) RFLErrcode RFLInitResAsync(void*, void*, u32, BOOL) { GXB_SAY; return RFLErrcode_NotAvailable; }  // 0 would mean it worked
GXB_STUB(RFLIsAvailableOfficialData) BOOL RFLIsAvailableOfficialData(u16) { GXB_SAY; return 0; }
GXB_STUB(RFLLoadMaterialSetting) void RFLLoadMaterialSetting(const RFLDrawCoreSetting*) { GXB_SAY; }
GXB_STUB(RFLLoadVertexSetting) void RFLLoadVertexSetting(const RFLDrawCoreSetting*) { GXB_SAY; }
GXB_STUB(RFLMakeIcon) RFLErrcode RFLMakeIcon(void*, RFLDataSource, RFLMiddleDB*, u16, RFLExpression, const RFLIconSetting*) { GXB_SAY; return RFLErrcode_NotAvailable; }  // 0 would mean it worked
GXB_STUB(RFLSearchOfficialData) BOOL RFLSearchOfficialData(const RFLCreateID*, u16*) { GXB_SAY; return 0; }
GXB_STUB(RFLSetExpression) void RFLSetExpression(RFLCharModel*, RFLExpression) { GXB_SAY; }
GXB_STUB(RFLSetMtx) void RFLSetMtx(RFLCharModel*, const f32 (*)[4]) { GXB_SAY; }
GXB_STUB(RSOFindExportSymbolAddr) void* RSOFindExportSymbolAddr(const RSOObjectHeader*, const char*) { GXB_SAY; return nullptr; }
GXB_STUB(RSOGetJumpCodeSize) int RSOGetJumpCodeSize(const RSOObjectHeader*) { GXB_SAY; return 0; }
GXB_STUB(RSOIsImportSymbolResolvedAll) BOOL RSOIsImportSymbolResolvedAll(const RSOObjectHeader*) { GXB_SAY; return 0; }
GXB_STUB(RSOLinkJump) int RSOLinkJump(RSOObjectHeader*, const RSOObjectHeader*, void*) { GXB_SAY; return 0; }
GXB_STUB(RSOLinkList) BOOL RSOLinkList(void*, void*) { GXB_SAY; return 0; }
GXB_STUB(RSOListInit) BOOL RSOListInit(void*) { GXB_SAY; return 0; }
GXB_STUB(RSOMakeJumpCode) void RSOMakeJumpCode(const RSOObjectHeader*, void*) { GXB_SAY; }
GXB_STUB(SCGetAspectRatio) u8 SCGetAspectRatio() { GXB_SAY; return 0; }
GXB_STUB(SCGetEuRgb60Mode) u8 SCGetEuRgb60Mode() { GXB_SAY; return 0; }
GXB_STUB(SCGetLanguage) u8 SCGetLanguage() { GXB_SAY; return SC_LANG_ENGLISH; }  // 0 is Japanese
GXB_STUB(SCGetProgressiveMode) u8 SCGetProgressiveMode() { GXB_SAY; return 0; }
GXB_STUB(SCGetSoundMode) u8 SCGetSoundMode() { GXB_SAY; return SC_SOUND_MODE_STEREO; }  // 0 is mono
GXB_STUB(VFInitEx) void VFInitEx(void*, u32) { GXB_SAY; }

// --- S01: log and crash handler (6) ---

GXB_STUB(OSFillFPUContext) void OSFillFPUContext(OSContext*) { GXB_SAY; }
GXB_STUB(OSPanic) void OSPanic(const char*, int, const char*, ...) { GXB_SAY; __builtin_trap(); }  // never returns on the Wii
GXB_STUB(OSReport) void OSReport(const char*, ...) { GXB_SAY; }
GXB_STUB(OSSetErrorHandler) OSErrorHandler OSSetErrorHandler(OSError, OSErrorHandler) { GXB_SAY; return nullptr; }
GXB_STUB(OSVReport) void OSVReport(const char*, va_list) { GXB_SAY; }
GXB_STUB(PPCHalt) void PPCHalt() { GXB_SAY; __builtin_trap(); }  // never returns on the Wii
GXB_DATA u32 __OSFpscrEnableBits;

// --- S03: memory and caches (18) ---

GXB_STUB(DCFlushRange) void DCFlushRange(void*, u32) { GXB_SAY; }
GXB_STUB(DCInvalidateRange) void DCInvalidateRange(void*, u32) { GXB_SAY; }
GXB_STUB(DCStoreRange) void DCStoreRange(void*, u32) { GXB_SAY; }
GXB_STUB(DCStoreRangeNoSync) void DCStoreRangeNoSync(void*, u32) { GXB_SAY; }
GXB_STUB(DCZeroRange) void DCZeroRange(void*, u32) { GXB_SAY; }
GXB_STUB(LCDisable) void LCDisable() { GXB_SAY; }
GXB_STUB(LCEnable) void LCEnable() { GXB_SAY; }
GXB_STUB(MEMAllocFromAllocator) void* MEMAllocFromAllocator(MEMAllocator*, u32) { GXB_SAY; return nullptr; }
GXB_STUB(MEMFreeToAllocator) void MEMFreeToAllocator(MEMAllocator*, void*) { GXB_SAY; }
GXB_STUB(OSGetArenaHi) void* OSGetArenaHi() { GXB_SAY; return nullptr; }
GXB_STUB(OSGetArenaLo) void* OSGetArenaLo() { GXB_SAY; return nullptr; }
GXB_STUB(OSGetMEM2ArenaHi) void* OSGetMEM2ArenaHi() { GXB_SAY; return nullptr; }
GXB_STUB(OSGetMEM2ArenaLo) void* OSGetMEM2ArenaLo() { GXB_SAY; return nullptr; }
GXB_STUB(OSInitAlloc) void* OSInitAlloc(void* arg0, void*, int) { GXB_SAY; return arg0; }  // the start of what is left; the game uses its own heaps
GXB_STUB(OSProtectRange) void OSProtectRange(u32, void*, u32, u32) { GXB_SAY; }
GXB_STUB(OSSetArenaHi) void OSSetArenaHi(void*) { GXB_SAY; }
GXB_STUB(OSSetArenaLo) void OSSetArenaLo(void*) { GXB_SAY; }
GXB_STUB(OSSetMEM2ArenaHi) void OSSetMEM2ArenaHi(void*) { GXB_SAY; }

// --- S04: threads, messages, alarms, time (43) ---

GXB_STUB(OSCancelAlarm) void OSCancelAlarm(OSAlarm*) { GXB_SAY; }
GXB_STUB(OSCancelThread) void OSCancelThread(OSThread*) { GXB_SAY; }
GXB_STUB(OSClearContext) void OSClearContext(OSContext*) { GXB_SAY; }
GXB_STUB(OSCreateAlarm) void OSCreateAlarm(OSAlarm*) { GXB_SAY; }
GXB_STUB(OSCreateThread) BOOL OSCreateThread(OSThread*, void*(*)(void*), void*, void*, u32, OSPriority, u16) { GXB_SAY; return 0; }
GXB_STUB(OSDetachThread) void OSDetachThread(OSThread*) { GXB_SAY; }
GXB_STUB(OSDisableInterrupts) BOOL OSDisableInterrupts() { GXB_SAY; return 0; }
GXB_STUB(OSDisableScheduler) s32 OSDisableScheduler() { GXB_SAY; return 0; }
GXB_STUB(OSEnableInterrupts) BOOL OSEnableInterrupts() { GXB_SAY; return 0; }
GXB_STUB(OSEnableScheduler) s32 OSEnableScheduler() { GXB_SAY; return 0; }
GXB_STUB(OSExitThread) void OSExitThread(void*) { GXB_SAY; __builtin_trap(); }  // never returns on the Wii
GXB_STUB(OSGetCurrentContext) OSContext* OSGetCurrentContext() { GXB_SAY; static OSContext context; return &context; }  // callers copy it
GXB_STUB(OSGetCurrentThread) OSThread* OSGetCurrentThread() { GXB_SAY; static OSThread thread; return &thread; }  // callers look inside
GXB_STUB(OSGetStackPointer) u32 OSGetStackPointer() { GXB_SAY; return 0; }
GXB_STUB(OSGetThreadPriority) OSPriority OSGetThreadPriority(OSThread*) { GXB_SAY; return 16; }  // the usual priority
GXB_STUB(OSGetTick) OSTick OSGetTick() { GXB_SAY; static OSTick now; return now += OS_TIMER_CLOCK / 1000; }  // the same
GXB_STUB(OSGetTime) OSTime OSGetTime() { GXB_SAY; static OSTime now; return now += OS_TIMER_CLOCK / 1000; }  // moves 1 ms per call, so loops that wait end
GXB_STUB(OSInitMessageQueue) void OSInitMessageQueue(OSMessageQueue*, OSMessage*, s32) { GXB_SAY; }
GXB_STUB(OSInitMutex) void OSInitMutex(OSMutex*) { GXB_SAY; }
GXB_STUB(OSInitThreadQueue) void OSInitThreadQueue(OSThreadQueue*) { GXB_SAY; }
GXB_STUB(OSIsThreadSuspended) BOOL OSIsThreadSuspended(OSThread*) { GXB_SAY; return 0; }
GXB_STUB(OSIsThreadTerminated) BOOL OSIsThreadTerminated(OSThread*) { GXB_SAY; return TRUE; }  // no thread was ever started
GXB_STUB(OSJamMessage) BOOL OSJamMessage(OSMessageQueue*, OSMessage, s32) { GXB_SAY; return 0; }
GXB_STUB(OSJoinThread) BOOL OSJoinThread(OSThread*, void**) { GXB_SAY; return 0; }
GXB_STUB(OSLockMutex) void OSLockMutex(OSMutex*) { GXB_SAY; }
GXB_STUB(OSReceiveMessage) BOOL OSReceiveMessage(OSMessageQueue*, OSMessage* arg1, s32) { GXB_SAY; if (arg1) *arg1 = nullptr; return FALSE; }  // the queue is empty
GXB_STUB(OSRestoreInterrupts) BOOL OSRestoreInterrupts(BOOL) { GXB_SAY; return 0; }
GXB_STUB(OSResumeThread) s32 OSResumeThread(OSThread*) { GXB_SAY; return 0; }
GXB_STUB(OSSendMessage) BOOL OSSendMessage(OSMessageQueue*, OSMessage, s32) { GXB_SAY; return 0; }
GXB_STUB(OSSetAlarm) void OSSetAlarm(OSAlarm*, OSTime, OSAlarmHandler) { GXB_SAY; }
GXB_STUB(OSSetCurrentContext) void OSSetCurrentContext(OSContext*) { GXB_SAY; }
GXB_STUB(OSSetPeriodicAlarm) void OSSetPeriodicAlarm(OSAlarm*, OSTime, OSTime, OSAlarmHandler) { GXB_SAY; }
GXB_STUB(OSSetThreadPriority) BOOL OSSetThreadPriority(OSThread*, OSPriority) { GXB_SAY; return 0; }
GXB_STUB(OSSleepThread) void OSSleepThread(OSThreadQueue*) { GXB_SAY; }
GXB_STUB(OSSleepTicks) void OSSleepTicks(OSTime) { GXB_SAY; }
GXB_STUB(OSSuspendThread) s32 OSSuspendThread(OSThread*) { GXB_SAY; return 0; }
GXB_STUB(OSTicksToCalendarTime) void OSTicksToCalendarTime(OSTime, OSCalendarTime* arg1) { GXB_SAY; *arg1 = OSCalendarTime(); }
GXB_STUB(OSUnlockMutex) void OSUnlockMutex(OSMutex*) { GXB_SAY; }
GXB_STUB(OSWakeupThread) void OSWakeupThread(OSThreadQueue*) { GXB_SAY; }
GXB_STUB(OSYieldThread) void OSYieldThread() { GXB_SAY; }
GXB_STUB(PPCMfmsr) u32 PPCMfmsr() { GXB_SAY; return 0; }
GXB_STUB(PPCMtmsr) void PPCMtmsr(u32) { GXB_SAY; }
GXB_STUB(PPCSync) void PPCSync() { GXB_SAY; }

// --- S06: disc and archives (24) ---

GXB_STUB(ARCChangeDir) BOOL ARCChangeDir(ARCHandle*, const char*) { GXB_SAY; return 0; }
GXB_STUB(ARCClose) BOOL ARCClose(ARCFileInfo*) { GXB_SAY; return 0; }
GXB_STUB(ARCCloseDir) BOOL ARCCloseDir(ARCDir*) { GXB_SAY; return 0; }
GXB_STUB(ARCConvertPathToEntrynum) s32 ARCConvertPathToEntrynum(ARCHandle*, const char*) { GXB_SAY; return -1; }  // not found; 0 is the root folder
GXB_STUB(ARCFastOpen) BOOL ARCFastOpen(ARCHandle*, s32, ARCFileInfo*) { GXB_SAY; return 0; }
GXB_STUB(ARCGetLength) u32 ARCGetLength(ARCFileInfo*) { GXB_SAY; return 0; }
GXB_STUB(ARCGetStartAddrInMem) void* ARCGetStartAddrInMem(ARCFileInfo*) { GXB_SAY; return nullptr; }
GXB_STUB(ARCInitHandle) BOOL ARCInitHandle(void*, ARCHandle*) { GXB_SAY; return 0; }
GXB_STUB(ARCOpenDir) BOOL ARCOpenDir(ARCHandle*, const char*, ARCDir*) { GXB_SAY; return 0; }
GXB_STUB(ARCReadDir) BOOL ARCReadDir(ARCDir*, ARCDirEntry*) { GXB_SAY; return 0; }
GXB_STUB(DVDCancel) s32 DVDCancel(DVDCommandBlock*) { GXB_SAY; return 0; }
GXB_STUB(DVDCheckDiskAsync) BOOL DVDCheckDiskAsync(DVDCommandBlock*, DVDCBCallback) { GXB_SAY; return 0; }
GXB_STUB(DVDClose) BOOL DVDClose(DVDFileInfo*) { GXB_SAY; return 0; }
GXB_STUB(DVDCloseDir) BOOL DVDCloseDir(DVDDir*) { GXB_SAY; return 0; }
GXB_STUB(DVDConvertPathToEntrynum) s32 DVDConvertPathToEntrynum(const char*) { GXB_SAY; return -1; }  // not found; 0 is the root folder
GXB_STUB(DVDFastOpen) BOOL DVDFastOpen(s32, DVDFileInfo*) { GXB_SAY; return 0; }
GXB_STUB(DVDGetCommandBlockStatus) s32 DVDGetCommandBlockStatus(const DVDCommandBlock*) { GXB_SAY; return 0; }
GXB_STUB(DVDGetDriveStatus) s32 DVDGetDriveStatus() { GXB_SAY; return 0; }
GXB_STUB(DVDInit) void DVDInit() { GXB_SAY; }
GXB_STUB(DVDOpen) BOOL DVDOpen(const char*, DVDFileInfo*) { GXB_SAY; return 0; }
GXB_STUB(DVDOpenDir) BOOL DVDOpenDir(const char*, DVDDir*) { GXB_SAY; return 0; }
GXB_STUB(DVDReadAsyncPrio) BOOL DVDReadAsyncPrio(DVDFileInfo*, void*, s32, s32, DVDCallback, s32) { GXB_SAY; return 0; }
GXB_STUB(DVDReadDir) BOOL DVDReadDir(DVDDir*, DVDDirEntry*) { GXB_SAY; return 0; }
GXB_STUB(DVDReadPrio) s32 DVDReadPrio(DVDFileInfo*, void*, s32, s32, s32) { GXB_SAY; return -3; }  // canceled: with any other error the game tries again forever

// --- S07: saves (11) ---

GXB_STUB(NANDCheck) s32 NANDCheck(u32, u32, u32*) { GXB_SAY; return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDClose) s32 NANDClose(NANDFileInfo*) { GXB_SAY; return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDCreate) s32 NANDCreate(const char*, u8, u8) { GXB_SAY; return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDDelete) s32 NANDDelete(const char*) { GXB_SAY; return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDGetHomeDir) s32 NANDGetHomeDir(char*) { GXB_SAY; return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDGetLength) s32 NANDGetLength(NANDFileInfo*, u32* arg1) { GXB_SAY; *arg1 = 0; return NAND_RESULT_NOEXISTS; }
GXB_STUB(NANDInitBanner) void NANDInitBanner(NANDBanner*, u32, const u16*, const u16*) { GXB_SAY; }
GXB_STUB(NANDMove) s32 NANDMove(const char*, const char*) { GXB_SAY; return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDOpen) s32 NANDOpen(const char*, NANDFileInfo*, u8) { GXB_SAY; return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDRead) s32 NANDRead(NANDFileInfo*, void*, u32) { GXB_SAY; return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked
GXB_STUB(NANDWrite) s32 NANDWrite(NANDFileInfo*, const void*, u32) { GXB_SAY; return NAND_RESULT_NOEXISTS; }  // 0 would mean it worked

// --- S08: video (16) ---

GXB_STUB(VIConfigure) void VIConfigure(const GXRenderModeObj*) { GXB_SAY; }
GXB_STUB(VIEnableDimming) BOOL VIEnableDimming(BOOL) { GXB_SAY; return 0; }
GXB_STUB(VIFlush) void VIFlush() { GXB_SAY; }
GXB_STUB(VIGetCurrentFrameBuffer) void* VIGetCurrentFrameBuffer() { GXB_SAY; return nullptr; }
GXB_STUB(VIGetDTVStatus) u32 VIGetDTVStatus() { GXB_SAY; return 0; }
GXB_STUB(VIGetDimmingCount) u32 VIGetDimmingCount() { GXB_SAY; return 0; }
GXB_STUB(VIGetNextFrameBuffer) void* VIGetNextFrameBuffer() { GXB_SAY; return nullptr; }
GXB_STUB(VIGetRetraceCount) u32 VIGetRetraceCount() { GXB_SAY; static u32 count; return ++count; }  // loops wait for it to change
GXB_STUB(VIGetTvFormat) u32 VIGetTvFormat() { GXB_SAY; return 0; }
GXB_STUB(VIInit) void VIInit() { GXB_SAY; }
GXB_STUB(VISetBlack) void VISetBlack(BOOL) { GXB_SAY; }
GXB_STUB(VISetNextFrameBuffer) void VISetNextFrameBuffer(void*) { GXB_SAY; }
GXB_STUB(VISetPostRetraceCallback) VIRetraceCallback VISetPostRetraceCallback(VIRetraceCallback) { GXB_SAY; return nullptr; }
GXB_STUB(VISetPreRetraceCallback) VIRetraceCallback VISetPreRetraceCallback(VIRetraceCallback) { GXB_SAY; return nullptr; }
GXB_STUB(VISetTrapFilter) void VISetTrapFilter(VIBool) { GXB_SAY; }
GXB_STUB(VIWaitForRetrace) void VIWaitForRetrace() { GXB_SAY; }

// --- G05: GX (138) ---

GXB_STUB(GXAbortFrame) void GXAbortFrame() { GXB_SAY; }
GXB_STUB(GXBegin) void GXBegin(GXPrimitive, GXVtxFmt, u16) { GXB_SAY; }
GXB_STUB(GXCallDisplayList) void GXCallDisplayList(const void*, u32) { GXB_SAY; }
GXB_STUB(GXClearVtxDesc) void GXClearVtxDesc() { GXB_SAY; }
GXB_STUB(GXCmd1f32) void GXCmd1f32(const f32) { GXB_SAY; }
GXB_STUB(GXCmd1u16) void GXCmd1u16(const u16) { GXB_SAY; }
GXB_STUB(GXCmd1u32) void GXCmd1u32(const u32) { GXB_SAY; }
GXB_STUB(GXCmd1u8) void GXCmd1u8(const u8) { GXB_SAY; }
GXB_STUB(GXColor1u32) void GXColor1u32(const u32) { GXB_SAY; }
GXB_STUB(GXColor4u8) void GXColor4u8(const u8, const u8, const u8, const u8) { GXB_SAY; }
GXB_STUB(GXCopyDisp) void GXCopyDisp(void*, GXBool) { GXB_SAY; }
GXB_STUB(GXCopyTex) void GXCopyTex(void*, GXBool) { GXB_SAY; }
GXB_STUB(GXDisableBreakPt) void GXDisableBreakPt() { GXB_SAY; }
GXB_STUB(GXDrawDone) void GXDrawDone() { GXB_SAY; }
GXB_STUB(GXEnableBreakPt) void GXEnableBreakPt(void*) { GXB_SAY; }
GXB_STUB(GXEnableTexOffsets) void GXEnableTexOffsets(GXTexCoordID, GXBool, GXBool) { GXB_SAY; }
GXB_STUB(GXFlush) void GXFlush() { GXB_SAY; }
GXB_STUB(GXGetCPUFifo) GXBool GXGetCPUFifo(GXFifoObj*) { GXB_SAY; return 0; }
GXB_STUB(GXGetFifoPtrs) void GXGetFifoPtrs(const GXFifoObj*, void** arg1, void** arg2) { GXB_SAY; *arg1 = *arg2 = nullptr; }
GXB_STUB(GXGetGPStatus) void GXGetGPStatus(GXBool* arg0, GXBool* arg1, GXBool* arg2, GXBool* arg3, GXBool* arg4) { GXB_SAY; *arg0 = *arg1 = *arg4 = GX_FALSE; *arg2 = *arg3 = GX_TRUE; }  // idle
GXB_STUB(GXGetNumXfbLines) u16 GXGetNumXfbLines(u16 arg0, f32) { GXB_SAY; return arg0; }  // as many lines as were drawn
GXB_STUB(GXGetProjectionv) void GXGetProjectionv(f32* ptr) { GXB_SAY; for (int i = 0; i < 7; ++i) ptr[i] = 0.0f; }
GXB_STUB(GXGetTexBufferSize) u32 GXGetTexBufferSize(u16, u16, u32, GXBool, u8) { GXB_SAY; return 0; }
GXB_STUB(GXGetTexObjAll) void GXGetTexObjAll(const GXTexObj*, void** arg1, u16* arg2, u16* arg3, GXTexFmt* arg4, GXTexWrapMode* arg5, GXTexWrapMode* arg6, GXBool* arg7) { GXB_SAY; *arg1 = nullptr; *arg2 = *arg3 = 0; *arg4 = GX_TF_I4; *arg5 = *arg6 = GX_CLAMP; *arg7 = GX_FALSE; }
GXB_STUB(GXGetTexObjLODAll) void GXGetTexObjLODAll(const GXTexObj*, GXTexFilter* arg1, GXTexFilter* arg2, f32* arg3, f32* arg4, f32* arg5, GXBool* arg6, GXBool* arg7, GXAnisotropy* arg8) { GXB_SAY; *arg1 = *arg2 = GX_NEAR; *arg3 = *arg4 = *arg5 = 0.0f; *arg6 = *arg7 = GX_FALSE; *arg8 = GX_ANISO_1; }
GXB_STUB(GXGetTexObjTlut) u32 GXGetTexObjTlut(const GXTexObj*) { GXB_SAY; return 0; }
GXB_STUB(GXGetViewportv) void GXGetViewportv(f32* arg0) { GXB_SAY; for (int i = 0; i < 6; ++i) arg0[i] = 0.0f; }
GXB_STUB(GXGetYScaleFactor) f32 GXGetYScaleFactor(u16, u16) { GXB_SAY; return 1.0f; }
GXB_STUB(GXInit) GXFifoObj* GXInit(void*, u32) { GXB_SAY; return nullptr; }
GXB_STUB(GXInitLightAttn) void GXInitLightAttn(GXLightObj*, f32, f32, f32, f32, f32, f32) { GXB_SAY; }
GXB_STUB(GXInitLightColor) void GXInitLightColor(GXLightObj*, GXColor) { GXB_SAY; }
GXB_STUB(GXInitLightDir) void GXInitLightDir(GXLightObj*, f32, f32, f32) { GXB_SAY; }
GXB_STUB(GXInitLightDistAttn) void GXInitLightDistAttn(GXLightObj*, f32, f32, GXDistAttnFn) { GXB_SAY; }
GXB_STUB(GXInitLightPos) void GXInitLightPos(GXLightObj*, f32, f32, f32) { GXB_SAY; }
GXB_STUB(GXInitLightSpot) void GXInitLightSpot(GXLightObj*, f32, GXSpotFn) { GXB_SAY; }
GXB_STUB(GXInitSpecularDir) void GXInitSpecularDir(GXLightObj*, f32, f32, f32) { GXB_SAY; }
GXB_STUB(GXInitSpecularDirHA) void GXInitSpecularDirHA(GXLightObj*, f32, f32, f32, f32, f32, f32) { GXB_SAY; }
GXB_STUB(GXInitTexCacheRegion) void GXInitTexCacheRegion(GXTexRegion*, GXBool, u32, GXTexCacheSize, u32, GXTexCacheSize) { GXB_SAY; }
GXB_STUB(GXInitTexObj) void GXInitTexObj(GXTexObj*, void*, u16, u16, GXTexFmt, GXTexWrapMode, GXTexWrapMode, GXBool) { GXB_SAY; }
GXB_STUB(GXInitTexObjCI) void GXInitTexObjCI(GXTexObj*, void*, u16, u16, GXCITexFmt, GXTexWrapMode, GXTexWrapMode, GXBool, u32) { GXB_SAY; }
GXB_STUB(GXInitTexObjLOD) void GXInitTexObjLOD(GXTexObj*, GXTexFilter, GXTexFilter, f32, f32, f32, GXBool, GXBool, GXAnisotropy) { GXB_SAY; }
GXB_STUB(GXInitTexObjTlut) void GXInitTexObjTlut(GXTexObj*, u32) { GXB_SAY; }
GXB_STUB(GXInitTlutObj) void GXInitTlutObj(GXTlutObj*, void*, GXTlutFmt, u16) { GXB_SAY; }
GXB_STUB(GXInvalidateTexAll) void GXInvalidateTexAll() { GXB_SAY; }
GXB_STUB(GXInvalidateVtxCache) void GXInvalidateVtxCache() { GXB_SAY; }
GXB_STUB(GXLoadLightObjImm) void GXLoadLightObjImm(const GXLightObj*, GXLightID) { GXB_SAY; }
GXB_STUB(GXLoadNrmMtxImm) void GXLoadNrmMtxImm(const f32 (*)[4], u32) { GXB_SAY; }
GXB_STUB(GXLoadPosMtxImm) void GXLoadPosMtxImm(const f32 (*)[4], u32) { GXB_SAY; }
GXB_STUB(GXLoadTexMtxImm) void GXLoadTexMtxImm(const f32 (*)[4], u32, GXTexMtxType) { GXB_SAY; }
GXB_STUB(GXLoadTexMtxIndx) void GXLoadTexMtxIndx(u16, u32, GXTexMtxType) { GXB_SAY; }
GXB_STUB(GXLoadTexObj) void GXLoadTexObj(const GXTexObj*, GXTexMapID) { GXB_SAY; }
GXB_STUB(GXLoadTlut) void GXLoadTlut(const GXTlutObj*, u32) { GXB_SAY; }
GXB_STUB(GXNormal3f32) void GXNormal3f32(const f32, const f32, const f32) { GXB_SAY; }
GXB_DATA GXRenderModeObj GXNtsc480Int = {  // not a stub: the SDK's values
    VI_TVMODE_NTSC_INT, 640, 480, 480, 40, 0, 640, 480, VI_XFBMODE_DF, GX_FALSE, GX_FALSE,
    {{6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}, {6, 6}},
    {8, 8, 10, 12, 10, 8, 8}};
GXB_STUB(GXPeekARGB) void GXPeekARGB(u16, u16, u32* color) { GXB_SAY; *color = 0; }
GXB_STUB(GXPeekZ) void GXPeekZ(u16, u16, u32* z) { GXB_SAY; *z = 0xFFFFFF; }  // nothing in front
GXB_STUB(GXPixModeSync) void GXPixModeSync() { GXB_SAY; }
GXB_STUB(GXPokeAlphaRead) void GXPokeAlphaRead(GXAlphaReadMode) { GXB_SAY; }
GXB_STUB(GXPosition1x8) void GXPosition1x8(const u8) { GXB_SAY; }
GXB_STUB(GXPosition2f32) void GXPosition2f32(const f32, const f32) { GXB_SAY; }
GXB_STUB(GXPosition2u16) void GXPosition2u16(const u16, const u16) { GXB_SAY; }
GXB_STUB(GXPosition3f32) void GXPosition3f32(const f32, const f32, const f32) { GXB_SAY; }
GXB_STUB(GXPosition3s16) void GXPosition3s16(const s16, const s16, const s16) { GXB_SAY; }
GXB_STUB(GXPosition3u8) void GXPosition3u8(const u8, const u8, const u8) { GXB_SAY; }
GXB_STUB(GXProject) void GXProject(f32, f32, f32, const f32 (*)[4], const f32*, const f32*, f32* pScreenX, f32* pScreenY, f32* pScreenZ) { GXB_SAY; *pScreenX = *pScreenY = *pScreenZ = 0.0f; }
GXB_STUB(GXReadXfRasMetric) void GXReadXfRasMetric(u32* arg0, u32* arg1, u32* arg2, u32* arg3) { GXB_SAY; *arg0 = *arg1 = *arg2 = *arg3 = 0; }
GXB_STUB(GXSetAlphaCompare) void GXSetAlphaCompare(GXCompare, u8, GXAlphaOp, GXCompare, u8) { GXB_SAY; }
GXB_STUB(GXSetAlphaUpdate) void GXSetAlphaUpdate(GXBool) { GXB_SAY; }
GXB_STUB(GXSetArray) void GXSetArray(GXAttr, const void*, u8) { GXB_SAY; }
GXB_STUB(GXSetBlendMode) void GXSetBlendMode(GXBlendMode, GXBlendFactor, GXBlendFactor, GXLogicOp) { GXB_SAY; }
GXB_STUB(GXSetChanAmbColor) void GXSetChanAmbColor(GXChannelID, GXColor) { GXB_SAY; }
GXB_STUB(GXSetChanCtrl) void GXSetChanCtrl(GXChannelID, GXBool, GXColorSrc, GXColorSrc, u32, GXDiffuseFn, GXAttnFn) { GXB_SAY; }
GXB_STUB(GXSetChanMatColor) void GXSetChanMatColor(GXChannelID, GXColor) { GXB_SAY; }
GXB_STUB(GXSetClipMode) void GXSetClipMode(GXClipMode) { GXB_SAY; }
GXB_STUB(GXSetCoPlanar) void GXSetCoPlanar(GXBool) { GXB_SAY; }
GXB_STUB(GXSetColorUpdate) void GXSetColorUpdate(GXBool) { GXB_SAY; }
GXB_STUB(GXSetCopyClamp) void GXSetCopyClamp(GXFBClamp) { GXB_SAY; }
GXB_STUB(GXSetCopyClear) void GXSetCopyClear(GXColor, u32) { GXB_SAY; }
GXB_STUB(GXSetCopyFilter) void GXSetCopyFilter(GXBool, const u8 (*)[2], GXBool, const u8*) { GXB_SAY; }
GXB_STUB(GXSetCullMode) void GXSetCullMode(GXCullMode) { GXB_SAY; }
GXB_STUB(GXSetCurrentMtx) void GXSetCurrentMtx(u32) { GXB_SAY; }
GXB_STUB(GXSetDispCopyDst) void GXSetDispCopyDst(u16, u16) { GXB_SAY; }
GXB_STUB(GXSetDispCopyGamma) void GXSetDispCopyGamma(GXGamma) { GXB_SAY; }
GXB_STUB(GXSetDispCopySrc) void GXSetDispCopySrc(u16, u16, u16, u16) { GXB_SAY; }
GXB_STUB(GXSetDispCopyYScale) u32 GXSetDispCopyYScale(f32) { GXB_SAY; return 0; }
GXB_STUB(GXSetDither) void GXSetDither(GXBool) { GXB_SAY; }
GXB_STUB(GXSetDrawDone) void GXSetDrawDone() { GXB_SAY; }
GXB_STUB(GXSetDrawDoneCallback) GXDrawDoneCallback GXSetDrawDoneCallback(GXDrawDoneCallback) { GXB_SAY; return nullptr; }
GXB_STUB(GXSetDrawSync) void GXSetDrawSync(u16) { GXB_SAY; }
GXB_STUB(GXSetDrawSyncCallback) GXDrawSyncCallback GXSetDrawSyncCallback(GXDrawSyncCallback) { GXB_SAY; return nullptr; }
GXB_STUB(GXSetDstAlpha) void GXSetDstAlpha(GXBool, u8) { GXB_SAY; }
GXB_STUB(GXSetFog) void GXSetFog(GXFogType, f32, f32, f32, f32, GXColor) { GXB_SAY; }
GXB_STUB(GXSetFogRangeAdj) void GXSetFogRangeAdj(GXBool, u16, const GXFogAdjTable*) { GXB_SAY; }
GXB_STUB(GXSetIndTexCoordScale) void GXSetIndTexCoordScale(GXIndTexStageID, GXIndTexScale, GXIndTexScale) { GXB_SAY; }
GXB_STUB(GXSetIndTexMtx) void GXSetIndTexMtx(GXIndTexMtxID, const f32 (*)[3], s8) { GXB_SAY; }
GXB_STUB(GXSetIndTexOrder) void GXSetIndTexOrder(GXIndTexStageID, GXTexCoordID, GXTexMapID) { GXB_SAY; }
GXB_STUB(GXSetLineWidth) void GXSetLineWidth(u8, GXTexOffset) { GXB_SAY; }
GXB_STUB(GXSetMisc) void GXSetMisc(GXMiscToken, u32) { GXB_SAY; }
GXB_STUB(GXSetNumChans) void GXSetNumChans(u8) { GXB_SAY; }
GXB_STUB(GXSetNumIndStages) void GXSetNumIndStages(u8) { GXB_SAY; }
GXB_STUB(GXSetNumTevStages) void GXSetNumTevStages(u8) { GXB_SAY; }
GXB_STUB(GXSetNumTexGens) void GXSetNumTexGens(u8) { GXB_SAY; }
GXB_STUB(GXSetPixelFmt) void GXSetPixelFmt(GXPixelFmt, GXZFmt16) { GXB_SAY; }
GXB_STUB(GXSetPointSize) void GXSetPointSize(u8, GXTexOffset) { GXB_SAY; }
GXB_STUB(GXSetProjection) void GXSetProjection(const f32 (*)[4], GXProjectionType) { GXB_SAY; }
GXB_STUB(GXSetScissor) void GXSetScissor(u32, u32, u32, u32) { GXB_SAY; }
GXB_STUB(GXSetScissorBoxOffset) void GXSetScissorBoxOffset(s32, s32) { GXB_SAY; }
GXB_STUB(GXSetTevAlphaIn) void GXSetTevAlphaIn(GXTevStageID, GXTevAlphaArg, GXTevAlphaArg, GXTevAlphaArg, GXTevAlphaArg) { GXB_SAY; }
GXB_STUB(GXSetTevAlphaOp) void GXSetTevAlphaOp(GXTevStageID, GXTevOp, GXTevBias, GXTevScale, GXBool, GXTevRegID) { GXB_SAY; }
GXB_STUB(GXSetTevColor) void GXSetTevColor(GXTevRegID, GXColor) { GXB_SAY; }
GXB_STUB(GXSetTevColorIn) void GXSetTevColorIn(GXTevStageID, GXTevColorArg, GXTevColorArg, GXTevColorArg, GXTevColorArg) { GXB_SAY; }
GXB_STUB(GXSetTevColorOp) void GXSetTevColorOp(GXTevStageID, GXTevOp, GXTevBias, GXTevScale, GXBool, GXTevRegID) { GXB_SAY; }
GXB_STUB(GXSetTevColorS10) void GXSetTevColorS10(GXTevRegID, GXColorS10) { GXB_SAY; }
GXB_STUB(GXSetTevDirect) void GXSetTevDirect(GXTevStageID) { GXB_SAY; }
GXB_STUB(GXSetTevIndWarp) void GXSetTevIndWarp(GXTevStageID, GXIndTexStageID, GXBool, GXBool, GXIndTexMtxID) { GXB_SAY; }
GXB_STUB(GXSetTevIndirect) void GXSetTevIndirect(GXTevStageID, GXIndTexStageID, GXIndTexFormat, GXIndTexBiasSel, GXIndTexMtxID, GXIndTexWrap, GXIndTexWrap, GXBool, GXBool, GXIndTexAlphaSel) { GXB_SAY; }
GXB_STUB(GXSetTevKAlphaSel) void GXSetTevKAlphaSel(GXTevStageID, GXTevKAlphaSel) { GXB_SAY; }
GXB_STUB(GXSetTevKColor) void GXSetTevKColor(GXTevKColorID, GXColor) { GXB_SAY; }
GXB_STUB(GXSetTevKColorSel) void GXSetTevKColorSel(GXTevStageID, GXTevKColorSel) { GXB_SAY; }
GXB_STUB(GXSetTevOp) void GXSetTevOp(GXTevStageID, GXTevMode) { GXB_SAY; }
GXB_STUB(GXSetTevOrder) void GXSetTevOrder(GXTevStageID, GXTexCoordID, GXTexMapID, GXChannelID) { GXB_SAY; }
GXB_STUB(GXSetTevSwapMode) void GXSetTevSwapMode(GXTevStageID, GXTevSwapSel, GXTevSwapSel) { GXB_SAY; }
GXB_STUB(GXSetTevSwapModeTable) void GXSetTevSwapModeTable(GXTevSwapSel, GXTevColorChan, GXTevColorChan, GXTevColorChan, GXTevColorChan) { GXB_SAY; }
GXB_STUB(GXSetTexCoordGen2) void GXSetTexCoordGen2(GXTexCoordID, GXTexGenType, GXTexGenSrc, u32, GXBool, u32) { GXB_SAY; }
GXB_STUB(GXSetTexCoordScaleManually) void GXSetTexCoordScaleManually(GXTexCoordID, GXBool, u16, u16) { GXB_SAY; }
GXB_STUB(GXSetTexCopyDst) void GXSetTexCopyDst(u16, u16, GXTexFmt, GXBool) { GXB_SAY; }
GXB_STUB(GXSetTexCopySrc) void GXSetTexCopySrc(u16, u16, u16, u16) { GXB_SAY; }
GXB_STUB(GXSetViewport) void GXSetViewport(f32, f32, f32, f32, f32, f32) { GXB_SAY; }
GXB_STUB(GXSetVtxAttrFmt) void GXSetVtxAttrFmt(GXVtxFmt, GXAttr, GXCompCnt, GXCompType, u8) { GXB_SAY; }
GXB_STUB(GXSetVtxDesc) void GXSetVtxDesc(GXAttr, GXAttrType) { GXB_SAY; }
GXB_STUB(GXSetZCompLoc) void GXSetZCompLoc(GXBool) { GXB_SAY; }
GXB_STUB(GXSetZMode) void GXSetZMode(GXBool, GXCompare, GXBool) { GXB_SAY; }
GXB_STUB(GXSetZScaleOffset) void GXSetZScaleOffset(f32, f32) { GXB_SAY; }
GXB_STUB(GXSetZTexture) void GXSetZTexture(GXZTexOp, GXTexFmt, u32) { GXB_SAY; }
GXB_STUB(GXTexCoord2f32) void GXTexCoord2f32(const f32, const f32) { GXB_SAY; }
GXB_STUB(GXTexCoord2s16) void GXTexCoord2s16(const s16, const s16) { GXB_SAY; }
GXB_STUB(GXTexCoord2u16) void GXTexCoord2u16(const u16, const u16) { GXB_SAY; }
GXB_STUB(GXTexCoord2u8) void GXTexCoord2u8(const u8, const u8) { GXB_SAY; }
GXB_STUB(GXTexModeSync) void GXTexModeSync() { GXB_SAY; }
GXB_DATA volatile PPCWGPipe gxfifo;  // only written to

// --- G06: display lists written by the CPU (29) ---

GXB_STUB(GDFlushCurrToMem) void GDFlushCurrToMem() { GXB_SAY; }
GXB_STUB(GDInitGDLObj) void GDInitGDLObj(GDLObj* arg0, void* arg1, u32 arg2) { GXB_SAY; arg0->start = arg0->ptr = static_cast<u8*>(arg1); arg0->length = arg2; arg0->top = arg0->start + arg2; }  // inline code writes there
GXB_STUB(GDOverflowed) void GDOverflowed() { GXB_SAY; }
GXB_STUB(GDPadCurr32) void GDPadCurr32() { GXB_SAY; }
GXB_STUB(GDSetAlphaCompare) void GDSetAlphaCompare(GXCompare, u8, GXAlphaOp, GXCompare, u8) { GXB_SAY; }
GXB_STUB(GDSetArray) void GDSetArray(GXAttr, const void*, u8) { GXB_SAY; }
GXB_STUB(GDSetArrayRaw) void GDSetArrayRaw(GXAttr, u32, u8) { GXB_SAY; }
GXB_STUB(GDSetBlendMode) void GDSetBlendMode(GXBlendMode, GXBlendFactor, GXBlendFactor, GXLogicOp) { GXB_SAY; }
GXB_STUB(GDSetBlendModeEtc) void GDSetBlendModeEtc(GXBlendMode, GXBlendFactor, GXBlendFactor, GXLogicOp, GXBool, GXBool, GXBool) { GXB_SAY; }
GXB_STUB(GDSetChanAmbColor) void GDSetChanAmbColor(GXChannelID, GXColor) { GXB_SAY; }
GXB_STUB(GDSetChanCtrl) void GDSetChanCtrl(GXChannelID, GXBool, GXColorSrc, GXColorSrc, u32, GXDiffuseFn, GXAttnFn) { GXB_SAY; }
GXB_STUB(GDSetChanMatColor) void GDSetChanMatColor(GXChannelID, GXColor) { GXB_SAY; }
GXB_STUB(GDSetCullMode) void GDSetCullMode(GXCullMode) { GXB_SAY; }
GXB_STUB(GDSetCurrentMtx) void GDSetCurrentMtx(u32, u32, u32, u32, u32, u32, u32, u32, u32) { GXB_SAY; }
GXB_STUB(GDSetDstAlpha) void GDSetDstAlpha(GXBool, u8) { GXB_SAY; }
GXB_STUB(GDSetFog) void GDSetFog(GXFogType, f32, f32, f32, f32, GXColor) { GXB_SAY; }
GXB_STUB(GDSetGenMode) void GDSetGenMode(u8, u8, u8) { GXB_SAY; }
GXB_STUB(GDSetGenMode2) void GDSetGenMode2(u8, u8, u8, u8, GXCullMode) { GXB_SAY; }
GXB_STUB(GDSetTevAlphaCalcAndSwap) void GDSetTevAlphaCalcAndSwap(GXTevStageID, GXTevAlphaArg, GXTevAlphaArg, GXTevAlphaArg, GXTevAlphaArg, GXTevOp, GXTevBias, GXTevScale, GXBool, GXTevRegID, GXTevSwapSel, GXTevSwapSel) { GXB_SAY; }
GXB_STUB(GDSetTevColor) void GDSetTevColor(GXTevRegID, GXColor) { GXB_SAY; }
GXB_STUB(GDSetTevColorCalc) void GDSetTevColorCalc(GXTevStageID, GXTevColorArg, GXTevColorArg, GXTevColorArg, GXTevColorArg, GXTevOp, GXTevBias, GXTevScale, GXBool, GXTevRegID) { GXB_SAY; }
GXB_STUB(GDSetTevDirect) void GDSetTevDirect(GXTevStageID) { GXB_SAY; }
GXB_STUB(GDSetTevOrder) void GDSetTevOrder(GXTevStageID, GXTexCoordID, GXTexMapID, GXChannelID, GXTexCoordID, GXTexMapID, GXChannelID) { GXB_SAY; }
GXB_STUB(GDSetTexCoordGen) void GDSetTexCoordGen(GXTexCoordID, GXTexGenType, GXTexGenSrc, GXBool, u32) { GXB_SAY; }
GXB_STUB(GDSetTexImgAttr) void GDSetTexImgAttr(GXTexMapID, u16, u16, GXTexFmt) { GXB_SAY; }
GXB_STUB(GDSetTexImgPtr) void GDSetTexImgPtr(GXTexMapID, void*) { GXB_SAY; }
GXB_STUB(GDSetTexLookupMode) void GDSetTexLookupMode(GXTexMapID, GXTexWrapMode, GXTexWrapMode, GXTexFilter, GXTexFilter, f32, f32, f32, GXBool, GXBool, GXAnisotropy) { GXB_SAY; }
GXB_STUB(GDSetVtxDescv) void GDSetVtxDescv(const GXVtxDescList*) { GXB_SAY; }
GXB_STUB(GDSetZMode) void GDSetZMode(GXBool, GXCompare, GXBool) { GXB_SAY; }
GXB_DATA GDLObj* __GDCurrentDL;

// --- G07: texture palettes (2) ---

GXB_STUB(TPLBind) void TPLBind(TPLPalettePtr) { GXB_SAY; }
GXB_STUB(TPLGet) TPLDescriptorPtr TPLGet(TPLPalettePtr, u32) { GXB_SAY; return nullptr; }

// --- G15: movies (3) ---

GXB_STUB(THPAudioDecode) u32 THPAudioDecode(s16*, u8*, s32) { GXB_SAY; return 0; }
GXB_STUB(THPInit) BOOL THPInit() { GXB_SAY; return 0; }
GXB_STUB(THPVideoDecode) s32 THPVideoDecode(void*, void*, void*, void*, void*) { GXB_SAY; return -1; }  // 0 would mean a picture came out

// --- A02: sound chip and its memory (21) ---

GXB_STUB(AIInit) void AIInit(u8*) { GXB_SAY; }
GXB_STUB(AIInitDMA) void AIInitDMA(u32, u32) { GXB_SAY; }
GXB_STUB(AIRegisterDMACallback) AIDCallback AIRegisterDMACallback(AIDCallback) { GXB_SAY; return nullptr; }
GXB_STUB(AISetDSPSampleRate) void AISetDSPSampleRate(u32) { GXB_SAY; }
GXB_STUB(AIStartDMA) void AIStartDMA() { GXB_SAY; }
GXB_STUB(AIStopDMA) void AIStopDMA() { GXB_SAY; }
GXB_STUB(ARAlloc) u32 ARAlloc(u32) { GXB_SAY; return 0; }
GXB_STUB(ARGetBaseAddress) u32 ARGetBaseAddress() { GXB_SAY; return 0; }
GXB_STUB(ARGetSize) u32 ARGetSize() { GXB_SAY; return 0; }
GXB_STUB(ARInit) u32 ARInit(u32*, u32) { GXB_SAY; return 0; }
GXB_STUB(ARQInit) void ARQInit() { GXB_SAY; }
GXB_STUB(ARStartDMA) void ARStartDMA(u32, u32, u32, u32) { GXB_SAY; }
GXB_STUB(DSPAssertInt) void DSPAssertInt() { GXB_SAY; }
GXB_STUB(DSPCheckMailFromDSP) u32 DSPCheckMailFromDSP() { GXB_SAY; return 1; }  // loops wait for mail; there is always some
GXB_STUB(DSPCheckMailToDSP) u32 DSPCheckMailToDSP() { GXB_SAY; return 0; }
GXB_STUB(DSPInit) void DSPInit() { GXB_SAY; }
GXB_STUB(DSPReadMailFromDSP) u32 DSPReadMailFromDSP() { GXB_SAY; return 0; }
GXB_STUB(DSPSendMailToDSP) void DSPSendMailToDSP(u32) { GXB_SAY; }
GXB_STUB(__DSP_boot_task) void __DSP_boot_task(DSPTaskInfo*) { GXB_SAY; }
GXB_DATA DSPTaskInfo* __DSP_curr_task;
GXB_STUB(__DSP_exec_task) void __DSP_exec_task(DSPTaskInfo*, DSPTaskInfo*) { GXB_SAY; }
GXB_DATA DSPTaskInfo* __DSP_first_task;
GXB_STUB(__DSP_remove_task) void __DSP_remove_task(DSPTaskInfo*) { GXB_SAY; }

// --- A05: sound for the Remote's speaker (1) ---

GXB_STUB(WENCGetEncodeData) s32 WENCGetEncodeData(WENCInfo*, u32, const s16*, s32, u8*) { GXB_SAY; return 0; }

// --- I02: Remote and Nunchuk (24) ---

GXB_STUB(KPADInit) void KPADInit() { GXB_SAY; }
GXB_STUB(KPADRead) s32 KPADRead(s32, KPADStatus*, u32) { GXB_SAY; return 0; }
GXB_STUB(KPADReset) void KPADReset() { GXB_SAY; }
GXB_STUB(KPADSetAccParam) void KPADSetAccParam(s32, f32, f32) { GXB_SAY; }
GXB_STUB(KPADSetBtnRepeat) void KPADSetBtnRepeat(s32, f32, f32) { GXB_SAY; }
GXB_STUB(KPADSetDistParam) void KPADSetDistParam(s32, f32, f32) { GXB_SAY; }
GXB_STUB(KPADSetHoriParam) void KPADSetHoriParam(s32, f32, f32) { GXB_SAY; }
GXB_STUB(KPADSetPosParam) void KPADSetPosParam(s32, f32, f32) { GXB_SAY; }
GXB_STUB(KPADSetSensorHeight) void KPADSetSensorHeight(s32, f32) { GXB_SAY; }
GXB_STUB(WPADCanSendStreamData) BOOL WPADCanSendStreamData(s32) { GXB_SAY; return 0; }
GXB_STUB(WPADControlMotor) void WPADControlMotor(s32, u32) { GXB_SAY; }
GXB_STUB(WPADControlSpeaker) s32 WPADControlSpeaker(s32, u32, WPADCallback) { GXB_SAY; return WPAD_ERR_NO_CONTROLLER; }
GXB_STUB(WPADDisconnect) void WPADDisconnect(s32) { GXB_SAY; }
GXB_STUB(WPADGetInfoAsync) s32 WPADGetInfoAsync(s32, WPADInfo*, WPADCallback) { GXB_SAY; return WPAD_ERR_NO_CONTROLLER; }
GXB_STUB(WPADGetSensorBarPosition) u8 WPADGetSensorBarPosition() { GXB_SAY; return 0; }
GXB_STUB(WPADGetSpeakerVolume) u8 WPADGetSpeakerVolume() { GXB_SAY; return 0; }
GXB_STUB(WPADGetWorkMemorySize) u32 WPADGetWorkMemorySize() { GXB_SAY; return 0; }
GXB_STUB(WPADIsSpeakerEnabled) BOOL WPADIsSpeakerEnabled(s32) { GXB_SAY; return 0; }
GXB_STUB(WPADProbe) s32 WPADProbe(s32, u32* type) { GXB_SAY; if (type) *type = WPAD_DEV_NOT_FOUND; return WPAD_ERR_NO_CONTROLLER; }
GXB_STUB(WPADRegisterAllocator) void WPADRegisterAllocator(WPADAlloc, WPADFree) { GXB_SAY; }
GXB_STUB(WPADSendStreamData) s32 WPADSendStreamData(s32, void*, u16) { GXB_SAY; return WPAD_ERR_NO_CONTROLLER; }
GXB_STUB(WPADSetAutoSleepTime) void WPADSetAutoSleepTime(u8) { GXB_SAY; }
GXB_STUB(WPADSetConnectCallback) WPADConnectCallback WPADSetConnectCallback(s32, WPADConnectCallback) { GXB_SAY; return nullptr; }
GXB_STUB(WPADSetExtensionCallback) WPADExtensionCallback WPADSetExtensionCallback(s32, WPADExtensionCallback) { GXB_SAY; return nullptr; }

}  // extern "C"

// --- nobody: game code Petari has no body for, and the meaning isn't established (1) ---

// Only two Picture constructors use it. Neither is on the disc, and nothing calls them.
GXB_STUB(_ZN4nw4r3lyt4PaneC2Ev) nw4r::lyt::Pane::Pane() { GXB_SAY; Init(); }
