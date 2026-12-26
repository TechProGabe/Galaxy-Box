// SPDX-License-Identifier: GPL-3.0-only
//
// The star pointer (I04): what it has to know of the game. Interfaces: gxb/pointer.h and gxb/pointer_game.h. Only in the Xbox build.
//
// The star pointer's mode is the game's own word for what the player is doing, see StarPointerOnOffController.
#ifndef GXB_HOST
#include "gxb/pointer.h"

#include "gxb/pointer_game.h"

#include "Game/LiveActor/LiveActor.hpp"
#include "Game/Screen/LayoutActor.hpp"
#include "Game/Screen/LayoutCoreUtil.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Screen/StarPointerDirector.hpp"
#include "Game/Screen/StarPointerGuidance.hpp"
#include "Game/Screen/StarPointerTarget.hpp"
#include "Game/System/GameSequenceDirector.hpp"
#include "Game/System/GameSequenceProgress.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemObjHolder.hpp"
#include "Game/System/StarPointerOnOffController.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MapUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include "Game/Util/StarPointerUtil.hpp"

#include <nw4r/lyt/bounding.h>

// Classes are known by their tables, so that they need no patch.
extern "C" const char _ZTV9StarPiece[], _ZTV14GCaptureTarget[], _ZTV17AstroDomeBlueStar[], _ZTV21BlueStarCupsulePlanet[];

namespace {

bool keeps_x, keeps_y;

bool is(const LiveActor* actor, const char* table) { return *reinterpret_cast<const char* const*>(actor) == table + 8; }

int mode() {  // -1 while the game has none
    const GameSystem* system = SingletonHolder<GameSystem>::get();
    if (!system || !system->mSequenceDirector || !system->mSequenceDirector->mGameSequenceProgress) return -1;
    const StarPointerOnOffController* pointer = system->mSequenceDirector->mGameSequenceProgress->mStarPointerOnOffController;
    return pointer ? pointer->mMode : -1;
}

bool is_menu(int mode) {
    switch (mode) {
        case StarPointerMode_SaveLoad:
        case StarPointerMode_FileSelect:
        case StarPointerMode_ScenarioSelectScene:
        case StarPointerMode_PauseMenu:
        case StarPointerMode_ChooseYesNo:
        case StarPointerMode_PictureBook:
        case StarPointerMode_DemoWithHandPointerFinger:  // the galaxy map
        case StarPointerMode_SphereSelectorOnReaction:   // a dome
        case StarPointerMode_SphereSelectorFinger:
            return true;
        default:
            return false;
    }
}

bool guided() {  // the game shows how to use the pointer, or asks to have it back on the screen
    const GameSystem* system = SingletonHolder<GameSystem>::get();
    if (!system || !system->mObjHolder || !system->mObjHolder->mStarPointerDirector) return false;
    StarPointerGuidance* guidance = system->mObjHolder->mStarPointerDirector->mGuidance;
    return guidance && guidance->isExistGuidanceOrFrame();
}

bool visible(const nw4r::lyt::Pane* pane) {
    // An area for the pointer alone is never drawn, so whether it is hidden says nothing; what it lies in does
    const bool area = nw4r::ut::DynamicCast<const nw4r::lyt::Bounding*>(pane) != nullptr;
    for (const nw4r::lyt::Pane* p = area ? pane->mpParent : pane; p; p = p->mpParent) {
        if (!p->IsVisible()) return false;
    }
    return true;
}

// A wall between the camera and the target, by the game's collision and not by the depth of the picture: that one comes with the
// pictures, and this has to be the same at every picture rate.
bool behind_wall(const StarPointerTarget* target) {
    TVec3f at, hit;
    target->calcPosition(&at);
    const TVec3f from = MR::getCamPos(), way = at - from;
    return MR::getFirstPolyOnLineToMap(&hit, nullptr, from, way) && hit.distance(from) + target->mRadius3d + 60.0f < way.length();
}

unsigned key_of(const void* actor, const void* part) {
    const unsigned key = reinterpret_cast<unsigned>(actor) * 31 + reinterpret_cast<unsigned>(part);
    return key ? key : 1;
}

}  // namespace

float gxb_pointer_ask(const LiveActor* actor, const StarPointerTarget* target, long channel, bool touch) {
    if (is(actor, _ZTV9StarPiece)) return gxb::pointer_bit_reach(channel);
    if (!touch) return 0;
    const int now = mode();
    unsigned flags = gxb::kTargetRound | gxb::kTargetPull;
    // The objects among a menu's buttons are the files and a dome's galaxies. A dead one is a helper: a comet has several around its galaxy
    if (channel == 0 && !MR::isDead(actor) && (now == StarPointerMode_FileSelect || now == StarPointerMode_SphereSelectorOnReaction ||
                                               now == StarPointerMode_SphereSelectorFinger)) {
        flags |= gxb::kTargetJump;
    }
    if (is(actor, _ZTV14GCaptureTarget) || is(actor, _ZTV17AstroDomeBlueStar) || is(actor, _ZTV21BlueStarCupsulePlanet)) flags |= gxb::kTargetStar;

    TVec3f world, view;
    TVec2f screen;
    target->calcPosition(&world);
    PSMTXMultVec(MR::getStarPointerViewMtx(), &world, &view);
    if (view.z >= 0.0f || !target->calcScreenPositionFromView(&screen, view)) return 0;
    const f32 radius = target->calcRadius2d(target->mRadius3d, 0.0f, -view.z);
    if (!(flags & gxb::kTargetJump)) {
        if (!gxb::pointer_near(channel, screen.x, screen.y, radius, flags)) return 0;
        if (!is_menu(now) && behind_wall(target)) return 0;
    }
    gxb::pointer_offer(channel, key_of(actor, nullptr), screen.x, screen.y, radius, radius, flags);
    return 0;
}

void gxb_pointer_ask(const LayoutActor* actor, const char* name, long channel, bool touch) {
    if (channel != 0 || !touch || MR::isHiddenLayout(actor)) return;
    const nw4r::lyt::Pane* pane = actor->getLayoutManager()->findPaneByName(name);
    if (!pane || !visible(pane)) return;
    // The area as LayoutManager::isPointing() has it: which of its nine points the pane is placed by
    const f32 w = pane->mSize.width, h = pane->mSize.height;
    const f32 x = (static_cast<f32>(pane->mBasePosition % 3) - 1.0f) * -0.5f * w, y = (static_cast<f32>(pane->mBasePosition / 3) - 1.0f) * 0.5f * h;
    TVec2f middle, corner[2];
    MR::convertPaneLocalPosToScreenPos(&middle, pane, TVec2f(x, y));
    MR::convertPaneLocalPosToScreenPos(&corner[0], pane, TVec2f(x + 0.5f * w, y + 0.5f * h));
    MR::convertPaneLocalPosToScreenPos(&corner[1], pane, TVec2f(x + 0.5f * w, y - 0.5f * h));
    const f32 half_w = __builtin_fmaxf(__builtin_fabsf(corner[0].x - middle.x), __builtin_fabsf(corner[1].x - middle.x));
    const f32 half_h = __builtin_fmaxf(__builtin_fabsf(corner[0].y - middle.y), __builtin_fabsf(corner[1].y - middle.y));
    if (middle.x < 0.0f || middle.y < 0.0f || middle.x > MR::getScreenWidth() || middle.y > MR::getScreenHeight()) return;
    gxb::pointer_offer(channel, key_of(actor, pane), middle.x, middle.y, half_w, half_h, gxb::kTargetJump | gxb::kTargetPull);
}

void gxb_pointer_ask(const LayoutActor* actor, const StarPointerLayoutTarget* target, long channel) {
    if (channel != 0 || MR::isHiddenLayout(actor)) return;
    if (target->mPaneName && !visible(MR::getPane(actor, target->mPaneName))) return;
    TVec2f at;
    target->calcBasePos(&at);
    const f32 radius = target->mRadius;
    gxb::pointer_offer(channel, key_of(actor, target), at.x, at.y, radius, radius, gxb::kTargetJump | gxb::kTargetPull | gxb::kTargetRound);
}

void gxb_pointer_keeps(bool left_right) { (left_right ? keeps_x : keeps_y) = true; }

bool gxb_pointer_shown(long channel) { return !gxb::pointer_hidden(channel); }

void gxb_pointer_scene(int player, gxb::PointerScene* scene) {
    const int now = mode();
    scene->width = MR::getScreenWidth(), scene->height = MR::getScreenHeight();
    scene->magnet = true;
    switch (now) {
        case StarPointerMode_Game:
        case StarPointerMode_1PInvalid2PValid:
        case StarPointerMode_DemoWithStarPointer:
        case StarPointerMode_Base:
            scene->shown = player == 0 && guided();
            break;
        case StarPointerMode_SphereSelectorOnReaction:
        case StarPointerMode_SphereSelectorFinger:
        case StarPointerMode_CommandStream:  // a sling pod, a cocoon, a web
        case StarPointerMode_BigBubble:
            scene->shown = scene->drag = true;
            break;
        case StarPointerMode_MarioLauncher:
            scene->shown = scene->left = true;
            scene->magnet = false;
            break;
        default:
            scene->shown = true;
            break;
    }
    if (player == 1) scene->left = false;
    if (player != 0) return;
    scene->jump = is_menu(now);
    scene->own_x = keeps_x, scene->own_y = keeps_y;
    keeps_x = keeps_y = false;
}
#endif
