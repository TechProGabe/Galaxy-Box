// SPDX-License-Identifier: GPL-3.0-only
//
// What the options screen says, in both of its looks (gxb/options.h), and the port's few words inside the game, in the disc's three
// languages. English labels, help and choices are in the table in settings.cpp, because the file has them too.
//
// The room, which tests/options/ checks: a label has 18 letters, a line of the plain look 33, and there a label and its value share 30. Help has 66
// and breaks into two of these lines. Space for the game's look: python3 tests/options/run.py --pack.
// In French, \u00A0 is the space that no line breaks at. It says "vous" where it can't do without; Spanish says "tú".
#include <stdio.h>

#include "gxb/language.h"
#include "gxb/options.h"

namespace gxb {
namespace {

struct Row {
    int id;  // of the setting, which is also its place in the table
    const char *label, *help;
    const char* choices[4];  // as many as the setting has. A range may have one: for its max
};

// Each language by its own name, so that whoever can't read the rest finds theirs
#define LANGUAGE_NAMES "English", "Français", "Español"

constexpr const char* kEnglishLanguages[] = {"Xbox setting", LANGUAGE_NAMES};

constexpr Row kFrench[] = {
    {GXB_SET_OUTPUT, "Sortie vidéo", "Le 480p exige un câble composante et le réglage de la console.", {"480p", "480i"}},
    {GXB_SET_WIDESCREEN, "Écran large", "auto suit le réglage de la console.", {"auto", "oui", "non"}},
    {GXB_SET_PICTURE_WIDTH, "Largeur d'image", "Jusqu'à voir tout le cadre vert. auto\u00A0: comme sur Wii.", {"auto"}},
    {GXB_SET_PICTURE_HEIGHT, "Hauteur d'image", "Jusqu'à voir tout le cadre vert.", {"auto"}},
    {GXB_SET_PICTURE_ACROSS, "Vers la droite", "Négatif\u00A0: vers la gauche. Selon la place disponible.", {}},
    {GXB_SET_PICTURE_DOWN, "Vers le bas", "Négatif\u00A0: vers le haut. Selon la place disponible.", {}},
    {GXB_SET_FRAME_RATE, "Images/seconde", "60 quand c'est possible.", {"30", "60"}},
    {GXB_SET_BLOOM, "Halo lumineux", "La lueur autour de ce qui brille.", {"complet", "simple", "non"}},
    {GXB_SET_FLICKER_FILTER, "Anti-scintillement", "Calme les lignes fines sur les écrans entrelacés.", {"non", "oui"}},
    {GXB_SET_FPS_COUNTER, "Compteur d'images", "Images par seconde, dans un coin. La vitesse normale est 30.", {"non", "oui"}},
    {GXB_SET_RIGHT_STICK, "Stick droit", "caméra\u00A0: tirez un peu la gâchette droite pour viser.", {"pointeur", "caméra"}},
    {GXB_SET_POINTER_SPEED, "Vitesse pointeur", "La vitesse de l'étoile qui sert de pointeur.", {}},
    {GXB_SET_POINTER_MAGNET, "Aimant du pointeur", "Le pointeur est attiré par les cibles.", {"non", "oui"}},
    {GXB_SET_AUTO_STAR_BITS, "Ramassage auto", "Les fragments d'étoile proches viennent tout seuls.", {"non", "oui"}},
    {GXB_SET_INVERT_X, "Caméra X inversée", "Inverse la caméra à gauche et à droite.", {"non", "oui"}},
    {GXB_SET_INVERT_Y, "Caméra Y inversée", "Inverse la caméra en haut et en bas.", {"non", "oui"}},
    {GXB_SET_RUMBLE, "Vibration", "Force des moteurs. À 0%, pas de vibration.", {}},
    {GXB_SET_DEAD_ZONE, "Zone morte", "Course ignorée du stick. À augmenter s'il bouge tout seul.", {}},
    {GXB_SET_TILT_STRENGTH, "Inclinaison", "L'effet du stick quand il faut incliner.", {}},
    {GXB_SET_MUSIC, "Musique", "Volume de la musique.", {}},
    {GXB_SET_EFFECTS, "Effets", "Volume des effets sonores.", {}},
    {GXB_SET_REMOTE_SOUNDS, "Sons télécommande", "Le haut-parleur de la télécommande Wii, sur la télé.", {}},
    {GXB_SET_LANGUAGE, "Langue/Language", "Langue Xbox\u00A0: celle de la console.", {"Langue Xbox", LANGUAGE_NAMES}},
    {GXB_SET_DEBUG_MODE, "Mode débogage", "X et Y ensemble à l'écran titre\u00A0: la liste des niveaux.", {"non", "oui"}},
    {GXB_SET_LOG_FILE, "Journal", "Écrit boot.log.", {"non", "oui"}},
};

constexpr Row kSpanish[] = {
    {GXB_SET_OUTPUT, "Salida de video", "480p pide cable por componentes y el ajuste de la consola.", {"480p", "480i"}},
    {GXB_SET_WIDESCREEN, "Pantalla ancha", "auto sigue el ajuste de la consola.", {"auto", "sí", "no"}},
    {GXB_SET_PICTURE_WIDTH, "Ancho de imagen", "Hasta ver todo el marco verde. auto: como en Wii.", {"auto"}},
    {GXB_SET_PICTURE_HEIGHT, "Alto de imagen", "Hasta ver todo el marco verde.", {"auto"}},
    {GXB_SET_PICTURE_ACROSS, "Hacia la derecha", "Negativo: hacia la izquierda. Según el espacio que haya.", {}},
    {GXB_SET_PICTURE_DOWN, "Hacia abajo", "Negativo: hacia arriba. Según el espacio que haya.", {}},
    {GXB_SET_FRAME_RATE, "Cuadros/segundo", "60 cuando sea posible.", {"30", "60"}},
    {GXB_SET_BLOOM, "Resplandor", "El halo alrededor de lo que brilla.", {"completo", "simple", "no"}},
    {GXB_SET_FLICKER_FILTER, "Antiparpadeo", "Calma las líneas finas en pantallas entrelazadas.", {"no", "sí"}},
    {GXB_SET_FPS_COUNTER, "Contador de FPS", "Cuadros por segundo, en una esquina. Lo normal es 30.", {"no", "sí"}},
    {GXB_SET_RIGHT_STICK, "Palanca derecha", "cámara: aprieta un poco el gatillo derecho para apuntar.", {"puntero", "cámara"}},
    {GXB_SET_POINTER_SPEED, "Vel. del puntero", "Qué tan rápido se mueve la estrella que sirve de puntero.", {}},
    {GXB_SET_POINTER_MAGNET, "Imán del puntero", "Los objetivos atraen el puntero.", {"no", "sí"}},
    {GXB_SET_AUTO_STAR_BITS, "Recolección auto", "Los trozos de estrella cercanos vienen solos.", {"no", "sí"}},
    {GXB_SET_INVERT_X, "Invertir cámara X", "Invierte la cámara a izquierda y derecha.", {"no", "sí"}},
    {GXB_SET_INVERT_Y, "Invertir cámara Y", "Invierte la cámara arriba y abajo.", {"no", "sí"}},
    {GXB_SET_RUMBLE, "Vibración", "Fuerza de los motores. Con 0% no vibra.", {}},
    {GXB_SET_DEAD_ZONE, "Zona muerta", "Recorrido que se ignora. Auméntala si algo se mueve solo.", {}},
    {GXB_SET_TILT_STRENGTH, "Inclinación", "El efecto de la palanca cuando hay que inclinar.", {}},
    {GXB_SET_MUSIC, "Música", "Volumen de la música.", {}},
    {GXB_SET_EFFECTS, "Efectos", "Volumen de los efectos de sonido.", {}},
    {GXB_SET_REMOTE_SOUNDS, "Sonidos del Remote", "El altavoz del control de Wii, en el televisor.", {}},
    {GXB_SET_LANGUAGE, "Idioma/Language", "Idioma Xbox: el de la consola.", {"Idioma Xbox", LANGUAGE_NAMES}},
    {GXB_SET_DEBUG_MODE, "Modo depuración", "X e Y juntos en el título: la lista de niveles.", {"no", "sí"}},
    {GXB_SET_LOG_FILE, "Registro", "Escribe boot.log.", {"no", "sí"}},
};

template <unsigned N>
constexpr bool whole(const Row (&rows)[N]) {
    for (unsigned i = 0; i < N; ++i) {
        if (rows[i].id != static_cast<int>(i) || !rows[i].label || !rows[i].help) return false;
    }
    return N == GXB_SETTINGS;
}
static_assert(whole(kFrench) && whole(kSpanish), "each setting, in the order of GxbSetting");

struct Action {
    const char *label, *help, *asked;  // asked: its value after the first A
};
constexpr Action kActions[GXB_LANGUAGES][kRowsMost - GXB_SETTINGS] = {
    {{"Check game files", "Reads every byte of the game files.", "next start"},
     {"Defaults", "All settings as at first.", "A again?"},
     {"Quit to dashboard", "Leaves Galaxy-Box.", "A again?"}},
    {{"Vérifier le jeu", "Relit chaque octet des fichiers du jeu.", "au démarrage"},
     {"Valeurs par défaut", "Remet tous les réglages d'origine.", "A encore\u00A0?"},
     {"Quitter", "Ferme Galaxy-Box et retourne au menu de la console.", "A encore\u00A0?"}},
    {{"Verificar el juego", "Lee cada byte de los archivos del juego.", "al iniciar"},
     {"Restablecer", "Todos los ajustes como al principio.", "¿A otra vez?"},
     {"Salir", "Cierra Galaxy-Box y vuelve al menú de la consola.", "¿A otra vez?"}},
};

struct When {
    const char *at_once, *restart, *twice;
};
constexpr When kWhen[GXB_LANGUAGES] = {
    {"Takes effect at once.", "Takes effect after a restart.", "A asks again first."},
    {"Prend effet tout de suite.", "Prend effet après un redémarrage.", "Appuyez deux fois sur A."},
    {"Se aplica de inmediato.", "Se aplica al reiniciar.", "Presiona A dos veces."},
};

constexpr OptionsWords kWords[GXB_LANGUAGES] = {
    {"Port Options", "OPTIONS", {"Video", "Controls", "Sound", "System"}, "%d of %d", "Saving", "settings.ini repaired: see log",
     "L R  page     A  change     B  back", "A, LEFT/RIGHT change    B back",
     {"Thanks to Petari, Prime-X, RXDK", "and Nebula Engine by keepvaibin.", "GPL-3.0. Details: NOTICE"}, "Hold", "to skip"},
    {"Options Xbox", "OPTIONS", {"Vidéo", "Commandes", "Son", "Système"}, "%d sur %d", "Sauvegarde", "settings.ini réparé\u00A0: voir le log",
     "L R  page     A  changer     B  retour", "A, < > changer    B retour",
     {"Merci à Petari, Prime-X, RXDK", "et Nebula Engine de keepvaibin.", "GPL-3.0. Détails\u00A0: NOTICE"}, "Maintenir", "pour passer"},
    {"Opciones Xbox", "OPCIONES", {"Video", "Controles", "Sonido", "Sistema"}, "%d de %d", "Guardando", "settings.ini reparado: ver el log",
     "L R  página     A  cambiar     B  volver", "A, < > cambiar    B volver",
     {"Gracias a Petari, Prime-X, RXDK", "y Nebula Engine de keepvaibin.", "GPL-3.0. Detalles: NOTICE"}, "Mantén", "para omitir"},
};

const Row* row_in(int language, int row) { return language == GXB_FRENCH ? &kFrench[row] : language == GXB_SPANISH ? &kSpanish[row] : nullptr; }

}  // namespace

const OptionsWords& options_words(int language) { return kWords[language]; }

const char* options_label(int row) {
    const int language = gxb_language();
    if (row >= GXB_SETTINGS) return kActions[language][row - GXB_SETTINGS].label;
    const Row* const ours = row_in(language, row);
    return ours ? ours->label : setting_info(row).label;
}

void options_value(char* out, unsigned size, const Options& options, int row) {
    const int language = gxb_language();
    if (row < GXB_SETTINGS) {
        const SettingInfo& s = setting_info(row);
        const int value = gxb_setting(row);
        const Row* const ours = row_in(language, row);
        const char* const* const choices = ours ? ours->choices : row == GXB_SET_LANGUAGE ? kEnglishLanguages : s.choices;
        const bool range = s.kind == SettingKind::kRange;
        if (range && !(s.choices[0] && value == s.max)) snprintf(out, size, "%d%s", value, s.unit);
        else snprintf(out, size, "%s", choices[range ? 0 : value]);
        return;
    }
    const bool asked = row == kRowCheckFiles ? options.check_asked() : options.asking() && options.row(options.cursor()) == row;
    snprintf(out, size, "%s", asked ? kActions[language][row - GXB_SETTINGS].asked : "");
}

const char* options_help(int row, const char*& when) {
    const int language = gxb_language();
    const When& whens = kWhen[language];
    if (row >= GXB_SETTINGS) {
        when = row == kRowCheckFiles ? whens.restart : whens.twice;
        return kActions[language][row - GXB_SETTINGS].help;
    }
    when = setting_info(row).restart ? whens.restart : whens.at_once;
    const Row* const ours = row_in(language, row);
    return ours ? ours->help : setting_info(row).help;
}

unsigned char options_letter(const char*& at) {
    const unsigned char c = static_cast<unsigned char>(*at++);
    if (c < 0x80) return c;
    return static_cast<unsigned char>((c & 0x03) << 6 | (static_cast<unsigned char>(*at++) & 0x3F));
}

}  // namespace gxb
