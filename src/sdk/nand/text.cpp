// SPDX-License-Identifier: GPL-3.0-only
//
// What the player reads when saving goes wrong, in the disc's three languages. save.h says when each is shown. Plain words,
// at most four lines of about 36 letters, as the game's window has room for. The translations are a careful best effort: no native speaker has read
// them. French says "vous" here and Spanish the familiar form.
#include <revolution/sc.h>

#include "sdk/nand/save.h"

extern "C" int strcmp(const char*, const char*);

namespace {

struct Text {
    const char* name;
    const wchar_t* words[3];  // English, French, Spanish
};

#define RETRY {L"Try again", L"R\u00E9essayer", L"Reintentar"}
#define PLAY_ON {L"Don't save", L"Ne pas sauvegarder", L"No guardar"}

const Text texts[] = {
    {"NAND_02",
     {L"The Xbox hard drive is full.\nSaving needs 24 free blocks.\nQuit to the dashboard to make room?",
      L"Le disque dur de la Xbox est plein.\nIl faut 24 blocs libres pour sauvegarder.\nQuitter pour lib\u00E9rer de la place ?",
      L"El disco duro de la consola est\u00E1 lleno.\nPara guardar hacen falta 24 bloques.\n\u00BFSalir para liberar espacio?"}},
    {"NAND_02_Yes", {L"Quit", L"Quitter", L"Salir"}},
    {"NAND_02_No", PLAY_ON},
    {"NAND_07",
     {L"The saved game is damaged\nand can't be read.\nDelete it and start again?",
      L"La sauvegarde est endommag\u00E9e\net ne peut pas \u00EAtre lue.\nL'effacer et recommencer ?",
      L"La partida guardada est\u00E1 da\u00F1ada\ny no se puede leer.\n\u00BFBorrarla y empezar de nuevo?"}},
    {"NAND_07_Yes", {L"Delete", L"Effacer", L"Borrar"}},
    {"NAND_07_No", {L"Keep it", L"Conserver", L"Conservar"}},
    {"System_Save01", {L"Saving.\nDon't turn off the Xbox.", L"Sauvegarde en cours.\nN'\u00E9teignez pas la Xbox.", L"Guardando.\nNo apagues la consola."}},
    {"System_Save04",
     {L"Go on without saving?\nWhat you do now will be lost\nwhen you quit.",
      L"Continuer sans sauvegarder ?\nVotre progression sera perdue\nquand vous quitterez.",
      L"\u00BFSeguir sin guardar?\nLo que hagas ahora se perder\u00E1\ncuando salgas."}},
    {"System_Save04_Yes", {L"Go on", L"Continuer", L"Seguir"}},
    {"System_Save04_No", {L"Back", L"Retour", L"Volver"}},
    {"System_Save05", {L"The damaged save was deleted.", L"La sauvegarde endommag\u00E9e\na \u00E9t\u00E9 effac\u00E9e.", L"Se borr\u00F3 la partida da\u00F1ada."}},
    {"GXB_Save",
     {L"The game could not be saved.\nYour last save is still there.\nTry again?",
      L"La partie n'a pas pu \u00EAtre sauvegard\u00E9e.\nLa derni\u00E8re sauvegarde est intacte.\nR\u00E9essayer ?",
      L"No se pudo guardar la partida.\nLa \u00FAltima que guardaste sigue ah\u00ED.\n\u00BFIntentarlo de nuevo?"}},
    {"GXB_Save_Yes", RETRY},
    {"GXB_Save_No", PLAY_ON},
    {"GXB_Drive",
     {L"The Xbox hard drive can't be used,\nso nothing can be loaded or saved.\nTry again?",
      L"Le disque dur de la Xbox est inutilisable.\nImpossible de charger ou de sauvegarder.\nR\u00E9essayer ?",
      L"El disco duro de la consola no responde.\nNo es posible cargar ni guardar.\n\u00BFIntentarlo de nuevo?"}},
    {"GXB_Drive_Yes", RETRY},
    {"GXB_Drive_No", PLAY_ON},
    {"GXB_Newer",
     {L"The saved game was made by a newer\nGalaxy-Box. Install that version\nto go on with it. Try again?",
      L"La sauvegarde vient d'une version plus\nr\u00E9cente de Galaxy-Box. Installez-la\npour continuer. R\u00E9essayer ?",
      L"La partida guardada es de una versi\u00F3n\nm\u00E1s nueva de Galaxy-Box. Inst\u00E1lala\npara seguir. \u00BFReintentar?"}},
    {"GXB_Newer_Yes", RETRY},
    {"GXB_Newer_No", PLAY_ON},
    {"GXB_Older",
     {L"Your newest save was damaged.\nThe one before it was loaded.",
      L"La derni\u00E8re sauvegarde \u00E9tait endommag\u00E9e.\nLa pr\u00E9c\u00E9dente a \u00E9t\u00E9 charg\u00E9e.",
      L"La \u00FAltima partida guardada estaba da\u00F1ada.\nSe carg\u00F3 la anterior."}},
};

}  // namespace

extern "C" const wchar_t* gxb_save_text(const char* name) {
    const u8 chosen = SCGetLanguage();
    const int language = chosen == 3 ? 1 : chosen == 4 ? 2 : 0;
    for (const Text& text : texts) {
        if (!strcmp(text.name, name)) return text.words[language];
    }
    return nullptr;
}
