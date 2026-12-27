// SPDX-License-Identifier: GPL-3.0-or-later
//
// Included by ../words.cpp, which explains the notation. Our own words, a careful best effort: no native speaker has read them.
// Characters and signs say "tu", the system, its guides and the butler "vous".
// The pages aren't cut as in English, so some lines hold more or less than theirs.
namespace french {
constexpr Pair kVerbs[] = {{"secoue", "appuie sur"}, {"secouez", "appuyez sur"}, {"secouer", "appuyer sur"}, {"secouant", "appuyant sur"}, {"secoues", "appuies sur"},
                           {"agite", "appuie sur"}, {"agitez", "appuyez sur"}, {"agiter", "appuyer sur"}, {"agitant", "appuyant sur"}};
// No wider than the game's own, for the one message whose line has no room for the usual ones
constexpr Pair kShortVerbs[] = {{"secoue", "presse"}, {"secouez", "pressez"}, {"secouer", "presser"}, {"secouant", "pressant"}, {"secoues", "presses"},
                                {"agite", "presse"}, {"agitez", "pressez"}, {"agiter", "presser"}, {"agitant", "pressant"}};
constexpr char kTight[] = "PuffballZone_Rabbit000";
constexpr const char* kArticles[] = {"la", "ta", "votre", "le", "ton"};

#define BALL_REST "Une fois dessus, commence par\nne {c1}pas toucher{c0} " LEFT_STICK "."
#define BALL_ROLL "Pousse " LEFT_STICK " et la {c3}boule{c0} {c1}suit{c0}.\n{c1}Saute{c0} avec " A "."
#define POINT "Pointez avec " RIGHT_STICK "."

constexpr Line kLines[] = {
    {"2PGuidance001", kWhole, kRemote,
     "Pour jouer \u00E0 deux, branchez une seconde\nmanette " PAD " quand vous voulez.\nD\u00E8s que " POINTER_2 " appara\u00EEt, " RIGHT_STICK " le d\u00E9place."},
    {"2PGuidance003", kWhole, kCoin,
     "Placez " POINTER_2 " sur un ennemi et maintenez " A "\npour l'arr\u00EAter ou le pousser. Passez ainsi\nsur un buisson : il en tombe parfois\n" STAR_BIT " ou " COIN "."},
    {"AstroDome_Butler012", 1, kRemote, "Dirigez " POINTER " avec " RIGHT_STICK ", je vous prie.\nTout ce qu'il {c1}touche{c0} est \u00E0 vous."},
    {"DiskGardenZone_Tico001", 2, kRemote, RIGHT_STICK " fait bouger " POINTER ".\nAttrapes-en le {c1}plus{c0} possible !"},
    {"PeachCastleGardenGalaxy_Kinopio013", 1, kRemote, RIGHT_STICK " d\u00E9place " POINTER ". Passe simplement\ndessus pour les ramasser !"},
    {"Layout_PointerGuidanceFrame1", kWhole, kRemote, POINT},
    {"Layout_PointerGuidanceFrame2", kWhole, kRemote, POINT},
    {"Layout_BlueStarGuidanceBSGuide1", kWhole, kNoPicture, "Visez avec " RIGHT_STICK " !"},
    {"HellBallZone_SignBoard001", 2, kRemote, BALL_REST},
    {"HellBallZone_SignBoard001", 3, kRemote, BALL_ROLL " Attention\naux trous, ils sont profonds !"},
    {"HellBallZone_SignBoard002", 1, kRemote, BALL_REST},
    {"HellBallZone_SignBoard002", 2, kRemote, BALL_ROLL " Attention\naux trous, ils sont profonds !"},
    {"TamakoroExBZone_SignBoard001", 2, kRemote,
     "D'abord, ne touche {c1}pas{c0} " LEFT_STICK ".\nEnsuite, pousse-le et la {c3}boule{c0} {c1}suit{c0}.\n{c1}Saute{c0} avec " A "."},
    {"TamakoroExBZone_SignBoard002", 0, kRemote, "Pour passer, il faut une {c3}boule{c0}.\n" BALL_REST},
    {"TamakoroExBZone_SignBoard002", 1, kRemote, BALL_ROLL},
    {"Common_TamakoroTutorial004", kWhole, kRemote, "Te voil\u00E0 debout ! Maintenant, {c1}attends{c0}\n{c1}sans toucher{c0} " LEFT_STICK "."},
    {"Common_TamakoroTutorial006", 0, kRemote, "Bien ! Maintenant, pousse " LEFT_STICK " :\nla {c3}boule{c0} roule {c1}du m\u00EAme c\u00F4t\u00E9{c0}."},
    {"Common_SurfingTutorial001", kWhole, kRemote, "Attends un peu sans toucher " LEFT_STICK "."},
    {"Common_SurfingTutorial003", kWhole, kRemote, "Ensuite, pousse " LEFT_STICK " vers la {c1}gauche{c0}\net {c3}ne le l\u00E2che plus{c0}."},
    {"Common_SurfingTutorial005", kWhole, kRemote, "Et {c3}de l'autre c\u00F4t\u00E9{c0} : pousse " LEFT_STICK "\nvers la {c1}droite{c0}, et attends."},
    {"SurfingLv2Galaxy_Penguin007", kWhole, kRemote, "{c1}Pousse{c0} " LEFT_STICK " pour tourner !"},
    {"PeachCastleFinalGalaxy_Kinopio061", kWhole, kNoPicture,
     "On t'a tous \u00E9crit une {c3}lettre{c0}, mais\naucun courrier n'arrive ici.\nAlors, tout simplement : {c1}merci{c0} !"},
    {"CONT_10", kWhole, kRemote, "{1.3}Aucune manette n'est branch\u00E9e.\nBranchez-en une pour continuer."},
};
#undef BALL_REST
#undef BALL_ROLL
#undef POINT
}  // namespace french
