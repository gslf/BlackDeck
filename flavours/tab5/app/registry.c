#include "core/bd.h"

/* The built-in apps, in the order the launcher lists them. */
const app_t apps[] = {
    { "FILES", "browse SD and internal storage",  ACT_FILES, app_files },
    { "MAP",   "offline maps and landmarks",      ACT_MAP,   app_map },
    { "EDIT",  "full-width text editor",          ACT_EDIT,  app_editor },
    { "NOTES", "autosaving notepad",              ACT_NOTES, app_notes },
    { "CAMERA", "take photos and record video",    ACT_CAMERA, app_camera },
    { "VOICE", "record and play voice memos",     ACT_VOICE, app_voice },
    { "CW",    "Morse trainer and microphone decoder", ACT_CW, app_cw },
    { "CHESS", "play the machine",                ACT_CHESS, app_chess },
    { "GAMES", "retro arcade",                    ACT_GAMES, app_games },
    { "APPS",  "installed programs",              ACT_APPS,  app_apps },
    { "SETUP", "hardware settings",               ACT_SETUP, app_settings },
    { "KEYS",  "shortcuts",                       ACT_KEYS,  app_keys },
};
const int n_apps = ARRAY_N(apps);
