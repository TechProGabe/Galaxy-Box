// SPDX-License-Identifier: GPL-3.0-only
//
// Where a file of the scene goes (card M10). The game has two heaps for them: scene.files, which outlives the scene when the same stage
// starts again, and scene.gddr, for what no longer fits. The Wii's game chose when it asked for a file, by how full scene.files was then.
// But the memory is taken later, when the file's turn comes, and by then the files before it have taken theirs. So a file could be sent to
// a heap without room for it. Here the choice is made when the memory is taken, by the file's size.
//
// So nobody knows a file's heap before that, and its entry in the game's list can't lie in either: it would be lost in scene.files each
// time the same stage starts again. The entries have a place of their own, for as many as the list can hold.
//
// And which files are the scene's. The Wii's game keeps about 180 loaded from the start to the end (StationedFileInfo.cpp), a third of them
// for the observatory and its domes alone. Those are loaded with the scenes that have them: nearly all are in the lists of
// NameObjFactory.cpp, which the stage's file asks for while the screen is black, and the few others are asked for here.
#include <Game/System/FileHolder.hpp>
#include <Game/System/HeapMemoryWatcher.hpp>
#include <Game/Util/FileUtil.hpp>
#include <Game/Util/MemoryUtil.hpp>
#include <Game/Util/SingletonHolder.hpp>
#include <JSystem/JKernel/JKRExpHeap.hpp>
#include <JSystem/JKernel/JKRSolidHeap.hpp>
#include <revolution.h>

#include <cstring>

#include "gxb/crash.h"
#include "gxb/log.h"
#include "sdk/dvd/scene_files.h"

namespace {

constexpr u32 kEntries = 0x180;  // FileHolder::FileHolder

union Slot {
    Slot* next;
    alignas(FileHolderFileEntry) u8 entry[sizeof(FileHolderFileEntry)];
};
Slot* slots;  // free ones
bool made;

u32 room_in(JKRHeap* heap, u32 align) {
    const u32 most = heap ? heap->getMaxAllocatableSize(static_cast<int>(align)) : 0;
    return most > align ? most - align : 0;  // from the back, the alignment comes on top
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
};

// In no list of the game's, since they were always there.
struct Extra {
    const char* stage;
    const char* path;
};
const Extra kExtra[] = {
    {"AstroGalaxy", "/ObjectData/AstroNamePlateData.arc"},
};

bool matches(const char* pattern, const char* path) {
    const char* star = strchr(pattern, '*');
    return star ? strncmp(pattern, path, static_cast<size_t>(star - pattern)) == 0 : strcmp(pattern, path) == 0;
}

}  // namespace

// StationedArchiveLoader.cpp asks: is this file left to the scenes?
bool gxbIsSceneFile(const char* path) {
    for (const char* pattern : kOfTheScene) {
        if (matches(pattern, path)) return true;
    }
    return false;
}

// SceneDataInitializer.cpp, while the screen is black.
void gxbRequestSceneFiles(const char* stage) {
    for (const Extra& extra : kExtra) {
        if (strcmp(extra.stage, stage) == 0) MR::mountAsyncArchive(extra.path, MR::getAproposHeapForSceneArchive(0.0f));
    }
}

namespace gxb::dvd {

u8* take_for_scene(const char* name, u32 bytes, int align, JKRHeap*& heap) {
    HeapMemoryWatcher* heaps = SingletonHolder<HeapMemoryWatcher>::get();
    JKRHeap* files = heaps ? heaps->mFileCacheHeap : nullptr;
    if (!files || heap != files) return nullptr;
    JKRHeap* scene = heaps->mSceneHeapGDDR;
    const u32 alignment = static_cast<u32>(align < 0 ? -align : align);
    files->lock();  // the game's thread allocates there too
    if (scene) scene->lock();
    const u32 in_files = room_in(files, alignment), in_scene = room_in(scene, alignment);
    const u32 keep = files->mSize / 100 * 3;  // for the objects that the game makes from these files. Its own number
    if (in_files >= bytes && in_files - bytes >= keep) heap = files;
    else if (in_scene >= bytes) heap = scene;
    else if (in_files >= bytes) heap = files;
    else heap = nullptr;
    u8* block = heap ? static_cast<u8*>(JKRHeap::alloc(bytes, align, heap)) : nullptr;
    if (scene) scene->unlock();
    files->unlock();
    if (!block) gxb_fatal("out of memory: %s needs %lu bytes, scene.files has %lu free and scene.gddr %lu", name, bytes, in_files, in_scene);
    if (heap == scene) gxb_log("[load] %s goes to scene.gddr: %lu bytes, scene.files has %lu free", name, bytes, in_files);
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
