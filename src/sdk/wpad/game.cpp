// What the synthetic Remote asks of the game (I02). Only in the Xbox build: the host build has no game yet.
#ifndef GXB_HOST
#include "Game/AudioLib/AudSystem.hpp"
#include "Game/AudioLib/AudWrap.hpp"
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
bool gxbRemoteInPlay() {
    GameSystem* system = SingletonHolder<GameSystem>::get();
    if (!system || !system->mSequenceDirector || !system->mSequenceDirector->mGameSequenceProgress) return false;
    const StarPointerOnOffController* pointer = system->mSequenceDirector->mGameSequenceProgress->mStarPointerOnOffController;
    if (!pointer) return false;
    switch (pointer->mMode) {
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
#endif
