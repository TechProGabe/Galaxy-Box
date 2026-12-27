// SPDX-License-Identifier: GPL-3.0-only
//
// Where a file of the scene goes (card M10). The game has two heaps for them: scene.files, which outlives the scene when the same stage
// starts again, and scene.gddr, for what no longer fits. The Wii's game chose when it asked for a file, by how full scene.files was then.
// But the memory is taken later, when the file's turn comes, and by then the files before it have taken theirs. So a file could be sent to
// a heap without room for it. Here the choice is made when the memory is taken, by the file's size.
//
// The files come in the order in which they were asked for, so the largest may come last and find both heaps half full. That's why a file
// is placed with an eye on those that still wait (place.h).
//
// So nobody knows a file's heap before that, and its entry in the game's list can't lie in either: it would be lost in scene.files each
// time the same stage starts again. The entries have a place of their own, for as many as the list can hold.
//
// And which files are the scene's. The Wii's game keeps about 180 loaded from the start to the end (StationedFileInfo.cpp), a third of them
// for the observatory and its domes alone. Those are loaded with the scenes that have them: nearly all are in the lists of
// NameObjFactory.cpp, which the stage's file asks for while the screen is black, and the few others are asked for here.
#include <Game/System/FileHolder.hpp>
#include <Game/System/FileLoader.hpp>
#include <Game/System/HeapMemoryWatcher.hpp>
#include <Game/System/GalaxyStatusAccessor.hpp>
#include <Game/Util/FileUtil.hpp>
#include <Game/Util/MemoryUtil.hpp>
#include <Game/Util/SceneUtil.hpp>
#include <Game/Util/SingletonHolder.hpp>
#include <JSystem/JKernel/JKRExpHeap.hpp>
#include <JSystem/JKernel/JKRSolidHeap.hpp>
#include <revolution.h>

#include <cstdio>
#include <cstring>

#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/pack.h"
#include "sdk/dvd/place.h"
#include "sdk/dvd/scene_files.h"

namespace {

constexpr u32 kEntries = 0x180;  // FileHolder::FileHolder

union Slot {
    Slot* next;
    alignas(FileHolderFileEntry) u8 entry[sizeof(FileHolderFileEntry)];
};
Slot* slots;  // free ones
bool made;
char last[64];  // the file that took memory in scene.files or scene.gddr last
u32 files_there;  // that took memory in scene.files since it was made

// What the game makes of a file (models, the headers of pictures) lies beside it, and is made after most files are there. Measured with the
// real files in five stages, December 2026: 7,553 to 10,420 bytes a file on average. By the number of files it varies the least, by their
// size more, by their part for the processor the most. The number also stays right when files share pictures.
constexpr u32 kObjectsOfAFile = 12 * 1024;

u32 room_in(JKRHeap* heap, u32 align) {
    const u32 most = heap ? heap->getMaxAllocatableSize(static_cast<int>(align)) : 0;
    return most > align ? most - align : 0;  // from the back, the alignment comes on top
}

constexpr u32 kRequests = 0x140;  // FileLoader::FileLoader

// What RequestFileInfo::_88 says. The Wii's game has the first three.
enum : u32 { kWaits = 0, kLoads = 1, kLoaded = 2, kWritten = 3, kWanted = 4 };  // kWritten: the request is being filled in; kWanted: it waits, and a thread for it
bool waits(const RequestFileInfo& info) { return info._88 == kWaits || info._88 == kWanted; }

// What the scene's files that wait for their turn will take at most, the largest first. Without a lock, as the loader's thread may take none:
// a request that is being written is left out or counted for a moment too long, and either way only the choice is a little worse.
u32 look_at_waiting(uint32_t* most) {
    const FileLoader* loader = SingletonHolder<FileLoader>::get();
    u32 count = 0;
    for (s32 i = 0; loader && i < loader->mRequestedFileCount && count < kRequests; ++i) {
        const RequestFileInfo& info = loader->mRequestFileInfos[i];
        if (info._0 == 2 || !waits(info) || !info.mFileEntry || !info.mMostBytes) continue;
        const u32 bytes = info.mMostBytes;
        u32 at = count++;
        for (; at && most[at - 1] < bytes; --at) most[at] = most[at - 1];
        most[at] = bytes;
    }
    return count;
}

// What the scene loads itself, of the files in StationedFileInfo.cpp. A * stands for every ending. tools/stage_files.py reads this.
const char* const kOfTheScene[] = {
    // The observatory and its domes: what stands there, who lives there
    "/ObjectData/Astro*",
    "/ObjectData/Butler.arc",
    "/ObjectData/DemoAstroReturn.arc",
    "/ObjectData/MiniSurprisedGalaxy.arc",
    "/ObjectData/RosettaLow.arc",
    "/ObjectData/RosettaMiddle.arc",
    "/ObjectData/TicoComet.arc",
    "/ObjectData/TicoCometGoodsStar.arc",
    // Its map, and choosing a galaxy
    "/LayoutData/AllStarList.arc",
    "/LayoutData/GalaxyDetail.arc",
    "/LayoutData/GalaxyInfo.arc",
    "/LayoutData/GalaxyNamePlate.arc",
    "/LayoutData/GalaxySelect.arc",
    "/LayoutData/IconComet.arc",
    "/LayoutData/IconMario.arc",
    "/LayoutData/Map*",
    "/ObjectData/GalaxyInfoTexture.arc",
    "/ObjectData/MiniatureGalaxySelect.arc",
    "/ObjectData/MiniatureGalaxyShadow.arc",
    "/ObjectData/MiniatureGalaxyUnknown.arc",
    // What only some stages have: who lives there
    "/ObjectData/Kinopio.arc",
    "/ObjectData/KinopioGoodsLight.arc",
    "/ObjectData/KinopioGoodsMailBag.arc",
    "/ObjectData/KinopioGoodsPickel.arc",
    "/ObjectData/KinopioGoodsRucksack.arc",
    "/ObjectData/KinopioLow.arc",
    "/ObjectData/KinopioMiddle.arc",
    "/ObjectData/LuigiNPCLow.arc",
    "/ObjectData/LuigiNPCMiddle.arc",
    "/ObjectData/Tico.arc",
    "/ObjectData/TicoFat.arc",
    "/ObjectData/TicoFatGoodsStarPiece.arc",
    "/ObjectData/TicoLow.arc",
    "/ObjectData/TicoMiddle.arc",
    // What stands there
    "/ObjectData/Butterfly.arc",
    "/ObjectData/CrystalBox.arc",
    "/ObjectData/CrystalBoxBreak.arc",
    "/ObjectData/CutBush.arc",
    "/ObjectData/GCaptureRibbon.arc",
    "/ObjectData/GCaptureTarget.arc",
    "/ObjectData/GrandStar.arc",
    "/ObjectData/MarioHair.arc",
    "/ObjectData/PowerupFoo.arc",
    "/ObjectData/SignBoard.arc",
    "/ObjectData/SpinDriverPath.arc",
    "/ObjectData/SuperSpinDriver.arc",
    "/ObjectData/SuperSpinDriverEmpty.arc",
    "/ObjectData/SuperSpinDriverShadow.arc",
    "/ObjectData/WarpPod.arc",
    "/ObjectData/WoodBox.arc",
    "/ObjectData/WoodBoxBreak.arc",
    "/ObjectData/YellowChip.arc",
    // Its sky and its sun
    "/ObjectData/GlareGlow.arc",
    "/ObjectData/GlareLine.arc",
    "/ObjectData/LensFlare.arc",
    "/ObjectData/Sun.arc",
    "/ObjectData/VROrbit.arc",
    // What it shows on the screen
    "/LayoutData/BlueChipCounter.arc",
    "/LayoutData/CometScreenFilter.arc",
    "/LayoutData/PurpleCoinCounter.arc",
    "/LayoutData/ResultWindow.arc",
    "/LayoutData/RetryButton.arc",
    "/LayoutData/StarPieceTargetMeter.arc",
    "/LayoutData/YellowChipCounter.arc",
};

// In no list of the game's, since they were always there.
struct Extra {
    const char* stage;
    const char* path;
};
const Extra kExtra[] = {
    {"AstroGalaxy", "/ObjectData/AstroNamePlateData.arc"},
    {"FileSelect", "/LayoutData/GalaxyNamePlate.arc"},
};
// Goes with an archive that is in a list: the counter, with what it counts.
struct With {
    const char* name;
    const char* path;
};
const With kWith[] = {
    {"BlueChip", "/LayoutData/BlueChipCounter.arc"},
    {"PurpleCoin", "/LayoutData/PurpleCoinCounter.arc"},
    {"YellowChip", "/LayoutData/YellowChipCounter.arc"},
};
// GameScene::init and CometEventKeeper::init open these when a comet is there.
const char* const kOfComets[] = {"/LayoutData/CometScreenFilter.arc", "/LayoutData/RetryButton.arc"};

char small(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

bool matches(const char* pattern, const char* path) {  // small letters and capitals are the same, as on the disc
    while (*pattern && small(*pattern) == small(*path)) ++pattern, ++path;
    return *pattern == '*' || (!*pattern && !*path);
}

}  // namespace

// StationedArchiveLoader.cpp asks: is this file left to the scenes? With a language's folder in front it is the same file.
bool gxbIsSceneFile(const char* path) {
    const char* second = *path ? strchr(path + 1, '/') : nullptr;
    for (const char* pattern : kOfTheScene) {
        if (matches(pattern, path) || (second && matches(pattern, second))) return true;
    }
    return false;
}

// SceneDataInitializer.cpp, while the screen is black.
void gxbRequestSceneFiles(const char* stage) {
    for (const Extra& extra : kExtra) {
        if (strcmp(extra.stage, stage) == 0) MR::mountAsyncArchive(extra.path, MR::getAproposHeapForSceneArchive(0.0f));
    }
}

// FileUtil.cpp: an archive out of a list was asked for.
void gxbRequestWith(const char* name) {
    for (const With& with : kWith) {
        if (matches(with.name, name)) MR::mountAsyncArchive(with.path, MR::getAproposHeapForSceneArchive(0.0f));
    }
}

// SceneDataInitializer.cpp, once the scenario is known.
void gxbRequestScenarioFiles() {
    // What CometEventKeeper::init will ask for. It isn't there yet.
    if (!MR::isEqualSceneName("Game") || !MR::makeCurrentGalaxyStatusAccessor().getCometName(MR::getCurrentScenarioNo())) return;
    for (const char* path : kOfComets) MR::mountAsyncArchive(path, MR::getAproposHeapForSceneArchive(0.0f));
}

// FileLoader.cpp, when a file is asked for: what it will take at most, if it may go to either of the scene's heaps, else 0. In the pack every
// file of an archive starts on a sector, in memory on 32 or 128 bytes. So the sectors are never too few, and up to 2 KB a file too many.
u32 gxbSceneFileMost(const char* path, const JKRHeap* heap) {
    const HeapMemoryWatcher* heaps = SingletonHolder<HeapMemoryWatcher>::get();
    GxbPackFile file;
    if (!heaps || !heap || heap != heaps->mFileCacheHeap || !gxb_pack_find(path, &file)) return 0;
    return gxb_pack_sectors(file.sector) * 2048;
}

// FileLoader.cpp. A stage asks for up to 200 files at once and then makes its objects, each of which waits for its own. The Wii loaded them as they
// were asked for. So does this, but one that a thread waits for goes before the rest: when the objects come in another order, or when one more file
// is needed at once while many load for later (tests/disk/). On a slow disk that was seconds.
void gxbRequestReady(RequestFileInfo* info, bool first) { __atomic_store_n(&info->_88, first ? kWanted : kWaits, __ATOMIC_RELEASE); }

void gxbRequestWanted(const RequestFileInfo* info) {
    const BOOL level = OSDisableInterrupts();  // the loader's thread may just be taking it
    if (info->_88 == kWaits) const_cast<RequestFileInfo*>(info)->_88 = kWanted;
    OSRestoreInterrupts(level);
}

// FileLoaderThread.cpp, once for each message, and load.cpp, to know what comes next. Null: none waits. That can also be so when a message came: its request
// was found through the one before it.
RequestFileInfo* gxbNextRequest() {
    const FileLoader* loader = SingletonHolder<FileLoader>::get();
    RequestFileInfo* next = nullptr;
    for (s32 i = 0; loader && i < loader->mRequestedFileCount && i < static_cast<s32>(kRequests); ++i) {
        RequestFileInfo& info = loader->mRequestFileInfos[i];
        const u32 state = __atomic_load_n(&info._88, __ATOMIC_ACQUIRE);
        if (state == kWanted) return &info;
        if (state == kWaits && !next) next = &info;
    }
    return next;
}

// HeapMemoryWatcher.cpp, before the message that names the heap: what the game makes of the files (models, pictures' headers) lies beside
// them, so a stage can also be too large by that.
void gxbSceneFilesFull(const JKRHeap* heap) {
    HeapMemoryWatcher* heaps = SingletonHolder<HeapMemoryWatcher>::get();
    if (!heaps || !heap || (heap != heaps->mFileCacheHeap && heap != heaps->mSceneHeapGDDR)) return;
    gxb_log("[load] the files of %s and what is made of them don't fit: scene.files has %lu free, scene.gddr %lu, the last file was %s",
            MR::getCurrentStageName(), room_in(heaps->mFileCacheHeap, 4), room_in(heaps->mSceneHeapGDDR, 4), last);
}

namespace gxb::dvd {

u8* take_for_scene(const char* name, u32 bytes, u32 bytes_in_scene, int align, JKRHeap*& heap) {
    HeapMemoryWatcher* heaps = SingletonHolder<HeapMemoryWatcher>::get();
    JKRHeap* files = heaps ? heaps->mFileCacheHeap : nullptr;
    if (!files) return nullptr;
    // An object that opens such a file itself, while the scene is made, asks for the heap of the scene's objects.
    if (heap == heaps->mSceneHeapNapa && gxbIsSceneFile(name)) {
        gxb_log("[load] nobody asked for %s before an object needed it", name);
        heap = files;
    }
    if (heap != files) return nullptr;
    JKRHeap* scene = heaps->mSceneHeapGDDR;
    uint32_t waiting[kRequests];
    const u32 wait = look_at_waiting(waiting);
    const u32 alignment = static_cast<u32>(align < 0 ? -align : align);
    files->lock();  // the game's thread allocates there too
    if (scene) scene->lock();
    JKRHeap* objects = heaps->mSceneHeapNapa;  // ends with the scene, as scene.gddr does
    if (objects) objects->lock();
    const u32 in_files = room_in(files, alignment), in_scene = room_in(scene, alignment), in_objects = room_in(objects, alignment);
    if (files->getTotalFreeSize() == static_cast<s32>(files->mSize)) files_there = 0;  // a new one: the last went with its stage
    // A ninth of each is for what the game makes of these files. The Wii's game kept 3% of the heap.
    const Room room = {in_files, in_scene, in_objects, static_cast<u32>(files->mSize) / 9, scene ? static_cast<u32>(scene->mSize) / 9 : 0, kObjectsOfAFile, files_there};
    const u32 least = room.least(1);
    const Place where = place(room, bytes, bytes_in_scene, waiting, wait), alone = place(room, bytes, bytes_in_scene, waiting, 0);
    JKRHeap* const heap_of[] = {files, scene, objects, nullptr};
    heap = heap_of[where];
    if (heap == scene) bytes = bytes_in_scene;
    u8* block = heap ? static_cast<u8*>(JKRHeap::alloc(bytes, align, heap)) : nullptr;
    if (objects) objects->unlock();
    if (scene) scene->unlock();
    files->unlock();
    if (!block) gxb_fatal("out of memory: %s needs %lu bytes, scene.files has %lu free, scene.gddr %lu and scene.napa %lu; %lu files wait", name, bytes, in_files, in_scene, in_objects, wait);
    snprintf(last, sizeof last, "%s", name);
    if (heap == files) ++files_there;
    if (where != alone) gxb_log("[load] %s makes room for %lu files that wait, the largest of up to %lu bytes", name, wait, static_cast<u32>(waiting[0]));
    if (heap == files && in_files - bytes < least) gxb_log("[load] %s takes room that scene.files keeps for objects: %lu bytes of %lu, scene.gddr has %lu", name, bytes, in_files, in_scene);
    if (heap == scene) gxb_log("[load] %s goes to scene.gddr: %lu bytes, scene.files has %lu free with %lu files", name, bytes, in_files, files_there);
    if (heap == objects) gxb_log("[load] %s goes to scene.napa: %lu bytes of %lu, scene.files has %lu free, scene.gddr %lu", name, bytes, in_objects, in_files, in_scene);
    return block;
}

}  // namespace gxb::dvd

void* FileHolderFileEntry::operator new(size_t) {
    if (!made) {
        made = true;  // the first file is asked for by the thread that starts the game, alone
        Slot* all = static_cast<Slot*>(JKRHeap::alloc(kEntries * sizeof(Slot), 4, SingletonHolder<HeapMemoryWatcher>::get()->mStationedHeapNapa));
        for (u32 i = 0; i < kEntries; ++i) {
            all[i].next = slots;
            slots = &all[i];
        }
    }
    const BOOL level = OSDisableInterrupts();
    Slot* slot = slots;
    if (slot) slots = slot->next;
    OSRestoreInterrupts(level);
    if (!slot) gxb_fatal("more than %lu files are loaded at once", kEntries);
    return slot;
}

void FileHolderFileEntry::operator delete(void* entry) {
    Slot* slot = static_cast<Slot*>(entry);
    if (!slot) return;
    const BOOL level = OSDisableInterrupts();
    slot->next = slots;
    slots = slot;
    OSRestoreInterrupts(level);
}
