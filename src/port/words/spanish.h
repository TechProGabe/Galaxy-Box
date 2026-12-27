// SPDX-License-Identifier: GPL-3.0-or-later
//
// Included by ../words.cpp, which explains the notation. Our own words, a careful best effort: no native speaker has read them.
// Spanish for Latin America. Everybody is familiar with the player but the butler, who says "usted".
// The pages aren't cut as in English, so some lines hold more or less than theirs.
namespace spanish {
constexpr Pair kVerbs[] = {{"agita", "pulsa"}, {"agitar", "pulsar"}, {"agitando", "pulsando"}, {"agitas", "pulsas"}, {"agites", "pulses"}, {"agite", "pulse"},
                           {"sacude", "pulsa"}, {"sacudir", "pulsar"}, {"sacudiendo", "pulsando"}, {"sacudes", "pulsas"}, {"sacudas", "pulses"}};
constexpr const char* kArticles[] = {"el", "tu", "su"};

#define BALL_REST "Para pasar hace falta una {c3}bola{c0}.\nCuando est\u00E9s encima, empieza\npor {c1}no tocar{c0} " LEFT_STICK "."
#define BALL_ROLL "Empuja " LEFT_STICK " y la {c3}bola{c0} ir\u00E1 {c1}hacia all\u00E1{c0}.\nCon " A " das un {c1}salto{c0}. \u00A1Cuidado\ncon los agujeros, son muy hondos!"
#define BALL_BOTH "Al principio, {c1}no toques{c0} " LEFT_STICK ".\nLuego emp\u00FAjalo y la {c3}bola{c0} ir\u00E1 {c1}hacia all\u00E1{c0}.\nCon " A " das un {c1}salto{c0}."
#define POINT "Mueve el puntero con " RIGHT_STICK "."

constexpr Line kLines[] = {
    {"2PGuidance001", kWhole, kRemote,
     "Para jugar con un amigo, conecta otro\ncontrol " PAD ". Cuando veas " POINTER_2 ",\nmu\u00E9velo con " RIGHT_STICK "."},
    {"2PGuidance003", kWhole, kCoin,
     "Pon " POINTER_2 " sobre un enemigo y mant\u00E9n " A "\npara detenerlo o apartarlo. P\u00E1salo as\u00ED\npor un arbusto: a veces cae " STAR_BIT " o " COIN "."},
    {"AstroDome_Butler012", 1, kRemote, "Gu\u00EDe " POINTER " con " RIGHT_STICK ", por favor.\nTodo lo que {c1}toque{c0} ser\u00E1 suyo."},
    {"DiskGardenZone_Tico001", 1, kRemote,
     "\u00A1Con {c1}50{c0} te dan otra {c2}vida{c0}!\n" RIGHT_STICK " mueve " POINTER ": recoge {c1}todos{c0}\nlos que puedas."},
    {"PeachCastleGardenGalaxy_Kinopio013", kWhole, kRemote,
     "\u00BFTe gustan {c1}" STAR_BIT "{c0}? " RIGHT_STICK " mueve " POINTER ":\np\u00E1salo por encima y ser\u00E1n tuyos."},
    {"Layout_PointerGuidanceFrame1", kWhole, kRemote, POINT},
    {"Layout_PointerGuidanceFrame2", kWhole, kRemote, POINT},
    {"Layout_BlueStarGuidanceBSGuide1", kWhole, kNoPicture, "\u00A1Apunta con " RIGHT_STICK "!"},
    {"HellBallZone_SignBoard001", 1, kRemote, BALL_REST},
    {"HellBallZone_SignBoard001", 2, kRemote, BALL_ROLL},
    {"HellBallZone_SignBoard002", 0, kRemote, BALL_REST},
    {"HellBallZone_SignBoard002", 1, kRemote, BALL_ROLL},
    {"TamakoroExBZone_SignBoard001", 2, kRemote, BALL_BOTH},
    {"TamakoroExBZone_SignBoard002", 1, kRemote, BALL_BOTH},
    {"Common_TamakoroTutorial004", kWhole, kRemote, "\u00A1Ya est\u00E1s de pie! Ahora {c1}espera{c0}\n{c1}sin tocar{c0} " LEFT_STICK "."},
    {"Common_TamakoroTutorial006", 0, kRemote,
     "\u00A1Bien! Ahora empuja " LEFT_STICK " y la\n{c3}bola{c0} rodar\u00E1 {c1}hacia ese lado{c0}.\nCon " A " das un {c1}salto{c0}."},
    {"Common_SurfingTutorial001", kWhole, kRemote, "Espera un poco sin tocar " LEFT_STICK "."},
    {"Common_SurfingTutorial003", kWhole, kRemote, "Ahora empuja " LEFT_STICK " a la {c1}izquierda{c0}\ny {c3}no lo sueltes{c0}."},
    {"Common_SurfingTutorial005", kWhole, kRemote, "Y ahora {c3}al otro lado{c0}: empuja " LEFT_STICK "\na la {c1}derecha{c0} y espera."},
    {"SurfingLv2Galaxy_Penguin007", kWhole, kRemote, "\u00A1{c1}Empuja{c0} " LEFT_STICK " para girar!"},
    {"PeachCastleFinalGalaxy_Kinopio061", kWhole, kNoPicture,
     "Todos te escribimos una {c3}carta{c0}, pero\naqu\u00ED no llega el correo.\nAs\u00ED que... \u00A1{c1}gracias{c0}!"},
    {"CONT_10", kWhole, kRemote, "{1.3}No hay ning\u00FAn control conectado.\nConecta uno para seguir."},
};
#undef BALL_REST
#undef BALL_ROLL
#undef BALL_BOTH
#undef POINT
}  // namespace spanish
