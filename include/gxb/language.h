/* SPDX-License-Identifier: GPL-3.0-only
 *
 * The disc's three languages, and which one is spoken (U08). src/port/language.cpp. The row "Language" of the options chooses; without a choice
 * it is the dashboard's. */
#ifndef GXB_LANGUAGE_H
#define GXB_LANGUAGE_H

#ifdef __cplusplus
extern "C" {
#endif

/* In the order of gxb/words.h and of the setting's choices behind the first */
enum GxbLanguage { GXB_ENGLISH, GXB_FRENCH, GXB_SPANISH, GXB_LANGUAGES };

/* As the settings are now: the options screen speaks this one, so that whoever changes it sees at once what it is. */
int gxb_language(void);

/* The one that the game's files are read in, and everything of ours in the game's own places. It stays the same until the program ends: decided
 * when somebody asks for the first time, which has to be after gxb_settings_load(). */
int gxb_language_of_game(void);

/* The dashboard's, or English if the disc doesn't have that. src/port/wii_stubs/system_settings.cpp */
int gxb_language_of_dashboard(void);

#ifdef __cplusplus
}
#endif
#endif
