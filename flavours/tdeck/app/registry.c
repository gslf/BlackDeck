#include "core/bd.h"

/* The built-in apps, in the order the launcher lists them. */
const app_t apps[] = {
    { "FILES", "browse storage",     ACT_FILES, app_files },
    { "MESH",  "LoRa chat and map",  ACT_MESH,  app_mesh },
    { "MAP",   "offline maps and GPS", ACT_MAP, app_map },
    { "EDIT",  "text editor",        ACT_EDIT,  app_editor },
    { "NOTES", "quick notepad",      ACT_NOTES, app_notes },
    { "VOICE", "record and play voice memos",     ACT_VOICE, app_voice },
    { "CW",    "Morse trainer + decoder", ACT_CW, app_cw },
    { "CHESS", "play the machine",   ACT_CHESS, app_chess },
    { "GAMES", "retro arcade",       ACT_GAMES, app_games },
    { "APPS",  "installed programs", ACT_APPS,  app_apps },
    { "SETUP", "hardware settings",  ACT_SETUP, app_settings },
    { "KEYS",  "shortcuts",          ACT_KEYS,  app_keys },
};
const int n_apps = ARRAY_N(apps);
