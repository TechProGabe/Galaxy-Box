// What the synthetic Remote asks of the game (I02). Only in the Xbox build: the host build has no game yet.
#ifndef GXB_HOST
#include "Game/AudioLib/AudSystem.hpp"
#include "Game/AudioLib/AudWrap.hpp"
#include "Game/MapObj/GCapture.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/System/GameSequenceDirector.hpp"
#include "Game/System/GameSequenceProgress.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemFunction.hpp"
#include "Game/System/StarPointerOnOffController.hpp"
#include "Game/Util/SingletonHolder.hpp"

// L + R + Back + Black: as "Wii Menu" in the HOME menu did. The game finishes a save that is being written,
// stops sound and rumble, and ends in gxb_leave_game(). Called every step while the buttons are held.
void gxbRemoteQuit() {
    if (GameSystemFunction::isResetProcessing()) return;
    if (AudWrap::getSystem()) AudWrap::getSystem()->preProcessToReset();
    GameSystemFunction::requestGoWiiMenu(true);
}

// Whether B spins. The star pointer's mode is the game's own word for what the player is doing: menus, question boxes, the
// galaxy map, the picture book and cutscenes each have theirs, and so has the cannon, where B means getting out.
static int pointer_mode() {  // -1 while the game has none
    GameSystem* system = SingletonHolder<GameSystem>::get();
    if (!system || !system->mSequenceDirector || !system->mSequenceDirector->mGameSequenceProgress) return -1;
    const StarPointerOnOffController* pointer = system->mSequenceDirector->mGameSequenceProgress->mStarPointerOnOffController;
    return pointer ? pointer->mMode : -1;
}

bool gxbRemoteInPlay() {
    switch (pointer_mode()) {
        case StarPointerMode_Game:
        case StarPointerMode_BlueStar:  // held by a pull star
        case StarPointerMode_BlueStarReady:
        case StarPointerMode_StarPieceTarget:
        case StarPointerMode_BigBubble:
        case StarPointerMode_CommandStream:
        case StarPointerMode_1PInvalid2PValid:  // on a ray
            return true;
        default:
            return false;
    }
}

// Whether A would take hold of something with the pointer. Right trigger and A are then the same, and no star bit is lost by it: nobody
// shoots at a pull star, and in the bubble the game doesn't let player 1 shoot.
bool gxbRemoteGrabs() {
    switch (pointer_mode()) {
        case StarPointerMode_BlueStarReady:  // the pointer is on a pull star or a pod
        case StarPointerMode_BigBubble:
            return true;
        case StarPointerMode_BlueStar: {  // held by a pull star: only on the next one, and elsewhere it shoots
            if (!MR::isExistSceneObj(SceneObj_GCapture)) return false;
            const GCapture* capture = MR::getSceneObj<GCapture>(SceneObj_GCapture);
            return capture && capture->mTarget;
        }
        default:
            return false;
    }
}

// Whether the left stick moves the pointer: where the player chooses something and Mario can't be moved.
bool gxbRemoteInMenu() {
    switch (pointer_mode()) {
        case StarPointerMode_SaveLoad:
        case StarPointerMode_Title:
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
#endif
