// SPDX-License-Identifier: GPL-3.0-only
//
// What the game's save classes need around them: windows without pictures, and a player's progress of one number.
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Screen/SaveIcon.hpp"
#include "Game/Screen/SysInfoWindow.hpp"
#include "Game/System/ConfigDataHolder.hpp"
#include "Game/System/GameDataHolder.hpp"
#include "Game/System/GameSystemFunction.hpp"
#include "Game/System/NANDManager.hpp"
#include "Game/System/SaveDataHandleSequence.hpp"
#include "Game/System/SaveDataHandler.hpp"
#include "Game/System/SysConfigFile.hpp"
#include "Game/System/UserFile.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include <JSystem/JKernel/JKRExpHeap.hpp>
#include <cstdio>
#include <cstring>
#include <mem.h>

#include "game_parts.h"

int game_wants_menu;

void* operator new(size_t bytes) { return test_memory(bytes); }
void* operator new[](size_t bytes) { return test_memory(bytes); }
void* operator new(size_t bytes, JKRHeap*, int) { return test_memory(bytes); }
void* operator new[](size_t bytes, JKRHeap*, int) { return test_memory(bytes); }
void* operator new[](size_t bytes, int) { return test_memory(bytes); }
void operator delete(void*) {}
void operator delete[](void*) {}
JKRHeap* JKRHeap::sCurrentHeap;

namespace {

struct Window {
    int kind;
    int age;
    const char* name;
    const wchar_t* text[3];
    bool yes, leaving;
};
Window windows[2];
int window_count;
SaveDataHandleSequence* sequence;
bool icon;

// SysInfoWindow has no room for our things on this computer either, so it is the key.
struct Known {
    const LayoutActor* actor;
    Window* window;
};
Known known[16];
int known_count;

Window* of(const LayoutActor* actor) {
    for (int i = 0; i < known_count; ++i) {
        if (known[i].actor == actor) return known[i].window;
    }
    test_fail("an unknown window");
    return nullptr;
}

SysInfoWindow* make_window() {
    static void* table[128];
    if (!table[0]) {
        for (void*& entry : table) entry = reinterpret_cast<void*>(+[] {});  // movement, calcAnim, draw: nothing to do
    }
    void* memory = test_memory(sizeof(SysInfoWindow));
    *static_cast<void***>(memory) = table;
    known[known_count].actor = static_cast<LayoutActor*>(memory);
    windows[window_count % 2] = Window();
    known[known_count++].window = &windows[window_count++ % 2];
    return static_cast<SysInfoWindow*>(memory);
}

Window* shown() { return windows[0].kind ? &windows[0] : windows[1].kind ? &windows[1] : nullptr; }

}  // namespace

// --- windows
void SysInfoWindow::appear(const char* name, SysInfoType type, SysInfoTextPos, SysInfoMessageType) {
    if (shown()) test_fail("two windows at once");
    Window* window = of(this);
    *window = Window();
    window->kind = type == Type_Key ? 1 : type == Type_Blocking ? 2 : 3;
    window->name = name;
}
void SysInfoWindow::disappear() { of(this)->leaving = true; }
void SysInfoWindow::forceKill() { of(this)->kind = 0; }
bool SysInfoWindow::isWait() const { return of(this)->kind && of(this)->age > 10; }
bool SysInfoWindow::isSelectedYes() const { return of(this)->yes; }

SaveIcon::SaveIcon(const LayoutActor*) : LayoutActor("", false) {}
void SaveIcon::appear() { icon = true; }
void SaveIcon::calcAnim() {}
LayoutActor::LayoutActor(const char* name, bool) : NameObj(name) {}
void LayoutActor::movement() {}
void LayoutActor::draw() const {}
void LayoutActor::calcAnim() {}
void LayoutActor::appear() {}
void LayoutActor::kill() { icon = false; }
NameObj::NameObj(const char* name) { mName = name; }
NameObj::~NameObj() {}
void NameObj::init(const JMapInfoIter&) {}
void NameObj::initAfterPlacement() {}
void NameObj::movement() {}
void NameObj::draw() const {}
void NameObj::calcAnim() {}
void NameObj::calcViewAndEntry() {}
LayoutActorFlag::LayoutActorFlag() {}

namespace MR {
    bool isDead(const LayoutActor* actor) {
        for (int i = 0; i < known_count; ++i) {
            if (known[i].actor == actor) return !known[i].window->kind;
        }
        return !icon;
    }
    SysInfoWindow* createSysInfoWindowExecuteWithChildren() { return make_window(); }
    SysInfoWindow* createSysInfoWindowMiniExecuteWithChildren() { return make_window(); }
    void setTextBoxMessageRecursive(LayoutActor* actor, const char* pane, const wchar_t* text) {
        if (!text) test_fail("a text that doesn't exist");
        Window* window = of(actor);
        if (!window->kind) test_fail("text for a window that isn't there");
        window->text[!strcmp(pane, "Right") ? 1 : !strcmp(pane, "Left") ? 2 : 0] = text;
    }
    void startSystemSE(const char*, s32, s32) {}
    void startSystemLevelSE(const char*, s32, s32) {}
    void requestStarPointerModeSaveLoad(void*) {}
    JKRExpHeap* getStationedHeapNapa() { return nullptr; }
    JKRExpHeap* getStationedHeapGDDR3() { return nullptr; }
    void copyMemory(void* to, const void* from, u32 bytes) { memcpy(to, from, bytes); }
    void fillMemory(void* to, u8 value, u32 bytes) { memset(to, value, bytes); }
    void zeroMemory(void* to, u32 bytes) { memset(to, 0, bytes); }
    bool isEqualString(const char* a, const char* b) { return !strcmp(a, b); }
    // NerveUtil.cpp wants them; no save does.
    f32 getLinerValue(f32, f32, f32, f32) { return 0; }
    f32 getEaseInValue(f32, f32, f32, f32) { return 0; }
    f32 getEaseOutValue(f32, f32, f32, f32) { return 0; }
    f32 getEaseInOutValue(f32, f32, f32, f32) { return 0; }
    f32 normalize(f32, f32, f32) { return 0; }
    // As in MathUtil.cpp.
    u32 calcCheckSum(const void* data, u32 bytes) {
        const u16* at = static_cast<const u16*>(data);
        u16 one = 0, two = 0;
        for (u32 i = 0; i < bytes / 2; ++i) {
            one += at[i];
            two += static_cast<u16>(~at[i]);
        }
        return one << 16 | two;
    }
}  // namespace MR

namespace GameSystemFunction {
    void requestGoWiiMenu(bool) { ++game_wants_menu; }
    void setResetOperationReturnToMenu() {}
}  // namespace GameSystemFunction

// --- progress. The real classes make binary data of up to 3,968 bytes of it; here the number fills all of them.
GameDataHolder::GameDataHolder(const UserFile* file) {
    mUserFile = file;
    snprintf(mName, sizeof(mName), "mario1");
    resetAllData();
}
void GameDataHolder::resetAllData() { mChunkHolder = nullptr; }
u32 GameDataHolder::makeFileBinary(u8* to, u32 bytes) {
    const u32 value = static_cast<u32>(reinterpret_cast<size_t>(mChunkHolder));
    for (u32 i = 0; i + 4 <= bytes; i += 4) {
        const u32 word = value * (i + 1);
        memcpy(to + i, &word, 4);
    }
    return bytes;
}
bool GameDataHolder::loadFromFileBinary(const char* name, const u8* from, u32 bytes) {
    snprintf(mName, sizeof(mName), "%s", name);
    u32 value;
    memcpy(&value, from, 4);
    for (u32 i = 0; i + 4 <= bytes && i < 0xF80; i += 4) {
        u32 word;
        memcpy(&word, from + i, 4);
        if (word != value * (i + 1)) test_fail("progress that was never saved");
    }
    mChunkHolder = reinterpret_cast<BinaryDataChunkHolder*>(static_cast<size_t>(value));
    return true;
}
s32 GameDataHolder::getPlayerMissNum() const { return 0; }
s32 GameDataHolder::getStockedStarPieceNum() const { return 0; }
s32 GameDataHolder::calcCurrentPowerStarNum() const { return 0; }
bool GameDataHolder::isOnGameEventFlag(const char*) const { return false; }

ConfigDataHolder::ConfigDataHolder() { snprintf(mName, sizeof(mName), "config1"); }
void ConfigDataHolder::resetAllData() {}
void ConfigDataHolder::setIsCreated(bool) {}
s32 ConfigDataHolder::makeFileBinary(u8* to, u32 bytes) {
    memset(to, 0x5A, bytes);
    return bytes;
}
bool ConfigDataHolder::loadFromFileBinary(const char* name, const u8* from, u32) {
    snprintf(mName, sizeof(mName), "%s", name);
    if (*from != 0x5A && *from != 0) test_fail("settings that were never saved");
    return true;
}
void ConfigDataHolder::setMiiOrIconId(const void*, const u32*) {}
void ConfigDataHolder::setLastLoadedMario(bool) {}
void ConfigDataHolder::updateLastModified() {}
void ConfigDataHolder::onCompleteEndingLuigi() {}
void ConfigDataHolder::onCompleteEndingMario() {}
bool ConfigDataHolder::isOnCompleteEndingLuigi() { return false; }
bool ConfigDataHolder::isOnCompleteEndingMario() { return false; }
OSTime ConfigDataHolder::getLastModified() const { return 0; }
bool ConfigDataHolder::isLastLoadedMario() const { return true; }
bool ConfigDataHolder::getMiiId(void*) const { return false; }
bool ConfigDataHolder::getIconId(u32*) const { return false; }
bool ConfigDataHolder::isCreated() const { return true; }

// The real one keeps times for letters to the Wii's message board, through a stream that takes pointers for 32 bits.
SysConfigFile::SysConfigFile() {}
void SysConfigFile::makeDataBinary(u8* to, u32 bytes) const { memset(to, 0xA5, bytes); }
void SysConfigFile::loadFromDataBinary(const u8* from, u32) {
    if (*from != 0xA5 && *from != 0) test_fail("a system part that was never saved");
}

// --- for test_game.cpp
void game_new_sequence() {
    windows[0] = windows[1] = Window();
    known_count = window_count = 0;
    icon = false;
    sequence = new SaveDataHandleSequence();
    sequence->initAfterResourceLoaded();
}
void game_start() {
    SingletonHolder< NANDManager >::init();
    game_new_sequence();
}
void game_frame() {
    for (Window& window : windows) {
        if (!window.kind) continue;
        ++window.age;
        if (window.leaving && window.age > 12) window.kind = 0;
    }
    sequence->update();
}
void game_rest() { OSSleepTicks(OSMicrosecondsToTicks(100)); }
int game_active() { return sequence->isActive(); }
int game_result() { return sequence->_24; }
void game_load() { sequence->startPreLoad(); }
void game_save(int ask) {
    if (ask) sequence->startSave(false, false);
    else {
        sequence->mSaveDataHandler->storeUserFile(sequence->mCurrentUserFile);
        sequence->startSaveAll();
    }
}
void game_set(unsigned value) {
    sequence->mCurrentUserFile->mGameDataHolder->mChunkHolder = reinterpret_cast<BinaryDataChunkHolder*>(static_cast<size_t>(value));
}
unsigned game_get() { return static_cast<u32>(reinterpret_cast<size_t>(sequence->mCurrentUserFile->mGameDataHolder->mChunkHolder)); }
void game_take() { sequence->restoreUserFile(sequence->mCurrentUserFile, 1, true); }
int game_can_quit() { return sequence->isPermitToReset() && sequence->isPreparedReset(); }

int game_window() { return shown() ? shown()->kind : 0; }
const char* game_window_name() { return shown() ? shown()->name : ""; }
const wchar_t* game_window_text(int which) { return shown() ? shown()->text[which] : nullptr; }
void game_press(int yes) {
    if (!shown() || shown()->kind == 2) test_fail("nothing to press");
    shown()->yes = yes;
    shown()->kind = 0;
}
