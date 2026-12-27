// SPDX-License-Identifier: GPL-3.0-or-later
//
// Included by ../words.cpp, which explains the notation. Our own words, never the game's or close to them.
namespace english {
constexpr Pair kVerbs[] = {{"shake", "press"}, {"shaking", "pressing"}, {"shakes", "presses"}};
constexpr const char* kArticles[] = {"the", "your"};

#define BALL_REST "The way across takes a {c3}ball{c0}.\nOnce you're up on one, start by\n{c1}leaving{c0} " LEFT_STICK " alone."
#define BALL_ROLL "Push " LEFT_STICK ", and the ball {c1}follows{c0}.\n" A " makes it {c1}hop{c0}. "
#define HOLES "Mind the holes,\nthey go a long way down!"
#define FLATTEN "Is something\nin the way? Roll right {c1}over{c0} it!"
#define POINT "Move the pointer with " RIGHT_STICK "."

constexpr Line kLines[] = {
    {"2PGuidance001", kWhole, kRemote,
     "A friend can join in at any time: plug in\na second " PAD ". As soon as " POINTER_2 " appears,\nit can be moved with " RIGHT_STICK "."},
    {"2PGuidance003", kWhole, kCoin,
     "Put " POINTER_2 " on an enemy and hold " A " to stop\nit or shove it aside. Sweep over a bush\nthat way, and " STAR_BIT " or " COIN " may drop out."},
    {"AstroDome_Butler012", 1, kRemote, "Kindly steer " POINTER " with " RIGHT_STICK ". Each one\nthat it {c1}touches{c0} is yours to keep."},
    {"DiskGardenZone_Tico001", 2, kRemote, RIGHT_STICK " moves " POINTER " around.\nSee how {c1}many{c0} you can grab!"},
    {"PeachCastleGardenGalaxy_Kinopio013", kWhole, kRemote,
     "Want some {c1}" STAR_BIT " Star Bits{c0}? " RIGHT_STICK "\nmoves " POINTER ". Just sweep over them!"},
    {"Layout_PointerGuidanceFrame1", kWhole, kRemote, POINT},
    {"Layout_PointerGuidanceFrame2", kWhole, kRemote, POINT},
    {"Layout_BlueStarGuidanceBSGuide1", kWhole, kNoPicture, "Aim with " RIGHT_STICK "!"},
    {"HellBallZone_SignBoard001", 1, kRemote, BALL_REST},
    {"HellBallZone_SignBoard001", 2, kRemote, BALL_ROLL HOLES},
    {"HellBallZone_SignBoard002", 0, kRemote, BALL_REST},
    {"HellBallZone_SignBoard002", 1, kRemote, BALL_ROLL HOLES},
    {"TamakoroExBZone_SignBoard001", 1, kRemote, BALL_REST},
    {"TamakoroExBZone_SignBoard001", 2, kRemote, BALL_ROLL FLATTEN},
    {"TamakoroExBZone_SignBoard002", 0, kRemote, BALL_REST},
    {"TamakoroExBZone_SignBoard002", 1, kRemote, BALL_ROLL FLATTEN},
    {"Common_TamakoroTutorial004", kWhole, kRemote, "There, you're standing! Now {c1}wait{c0},\nand leave " LEFT_STICK " {c1}alone{c0}."},
    {"Common_TamakoroTutorial006", 0, kRemote, "Good! Now give " LEFT_STICK " a push:\nthe {c3}ball{c0} rolls {c1}the same way{c0}.\n" A " makes you {c1}jump{c0}."},
    {"Common_SurfingTutorial001", kWhole, kRemote, "Wait a bit, and leave " LEFT_STICK " alone."},
    {"Common_SurfingTutorial003", kWhole, kRemote, "Next, push " LEFT_STICK " to the {c1}left{c0},\nand {c3}keep it there{c0}."},
    {"Common_SurfingTutorial005", kWhole, kRemote, "And the {c3}other side{c0}: push " LEFT_STICK "\nto the {c1}right{c0}, and wait."},
    {"SurfingLv2Galaxy_Penguin007", kWhole, kRemote, "{c1}Push{c0} " LEFT_STICK " to turn!"},
    {"PeachCastleFinalGalaxy_Kinopio061", kWhole, kNoPicture, "We all wrote you a {c3}letter{c0}, but no\nmail gets this far. So: {c1}thank you{c0}!"},
    {"CONT_10", kWhole, kRemote, "{1.3}There is no controller.\nPlug one in, and the game goes on."},
};
#undef BALL_REST
#undef BALL_ROLL
#undef HOLES
#undef FLATTEN
#undef POINT
}  // namespace english
