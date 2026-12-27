// SPDX-License-Identifier: GPL-3.0-only
//
// Which of the scene's heaps a file goes to. Numbers only, so that tests/dvd/test_place.cpp can try it with any sizes in any order.
//
// The files of a stage are asked for at once and loaded one after another, in an order that nobody decides. Placed one by one, they can
// split the room: a middling one goes to the heap that the largest would have needed, and then that one fits nowhere, with twice its size
// free in all. So before a file is placed, the ones that still wait are looked at too: it goes where it would go anyway, unless they
// wouldn't fit then.
#pragma once

#include <stdint.h>

namespace gxb::dvd {

enum Place { kInFiles, kInScene, kInObjects, kNowhere };  // scene.files, scene.gddr, scene.napa

struct Room {
    uint32_t files, scene, objects;    // free, in one piece
    uint32_t files_most, scene_most;   // that stay free for what the game makes of the files, while the other heap has room
    uint32_t each;                     // if not: this much for each file in scene.files, but not more than files_most
    uint32_t files_there;              // files in scene.files

    uint32_t least(uint32_t more) const {
        const uint64_t all = static_cast<uint64_t>(files_there + more) * each;
        return all < files_most ? static_cast<uint32_t>(all) : files_most;
    }
};

// How much has to be given up to get the files in: nothing; what scene.files keeps for objects; room among the objects themselves.
enum Strain { kEasy, kTight, kLast, kStrains };

// Would these fit, the largest first, each where it leaves the least?
inline bool fit(Room room, const uint32_t* waiting, uint32_t count, Strain strain) {
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t bytes = waiting[i], keep = strain == kEasy ? room.least(1) : 0;
        const bool files = room.files >= bytes && room.files - bytes >= keep, scene = room.scene >= bytes;
        if (files && (!scene || room.files - keep <= room.scene)) room.files -= bytes, ++room.files_there;
        else if (scene) room.scene -= bytes;
        else if (strain == kLast && room.objects >= bytes) room.objects -= bytes;
        else return false;
    }
    return true;
}

// A file of `bytes`, or `bytes_in_scene` in scene.gddr, where it may find more pictures to share. `waiting`: at most what those that are
// still to come will take, the largest first.
inline Place place(const Room& room, uint32_t bytes, uint32_t bytes_in_scene, const uint32_t* waiting, uint32_t count) {
    // The order in which the places are taken when nothing waits. scene.files is the only one that no other helps out, so it keeps the
    // larger part while scene.gddr has room.
    const bool files = room.files >= bytes, scene = room.scene >= bytes_in_scene;
    const uint32_t in_files = files ? room.files - bytes : 0, in_scene = scene ? room.scene - bytes_in_scene : 0;
    const struct { bool can; Place place; Strain from; } wishes[] = {
        {files && in_files >= room.files_most, kInFiles, kEasy},
        {scene && in_scene >= room.scene_most, kInScene, kEasy},
        {files && in_files >= room.least(1), kInFiles, kEasy},
        {scene, kInScene, kEasy},
        {files, kInFiles, kTight},
        {room.objects >= bytes, kInObjects, kLast},
    };
    // If they don't all fit whatever this one does, at least as many of the largest as can
    for (uint32_t some = count;; some /= 2) {
        for (int strain = kEasy; strain < kStrains; ++strain) {
            for (const auto& wish : wishes) {
                if (!wish.can || wish.from > strain) continue;
                Room left = room;
                if (wish.place == kInFiles) left.files = in_files, ++left.files_there;
                else if (wish.place == kInScene) left.scene = in_scene;
                else left.objects -= bytes;
                if (fit(left, waiting, some, static_cast<Strain>(strain))) return wish.place;
            }
        }
        if (!some) return kNowhere;
    }
}

}  // namespace gxb::dvd
