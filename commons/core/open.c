/* BlackDeck - "open this file": picks the app for a file from its extension.
 *
 * Used by the file browser and by anything else that lets the user pick a file. */
#include "core/bd.h"

/* Open a file with the app that handles its type: scripts run, pictures and
 * videos go to the viewers, text goes to the editor. Returns when that app is
 * left; false (without doing anything) if the extension is not known. */
bool open_path(const char *vpath)
{
    /* extensions opened in the text editor; the last entry, "", is a file with no extension */
    static const char *const text[] = { "txt", "md", "log", "ini", "cfg", "conf", "json", "csv", "c", "h",
        "py", "js", "sh", "xml", "htm", "html", "yml", "yaml", "toml", "bas", "asm", "lua", "nfo", "" };
    const char *e = fs_ext(vpath);
    if (!strcmp(e, "wav")) {
        voice_play(vpath);
        return true;
    }
    if (!strcmp(e, "bda")) {
        script_run(vpath);
        return true;
    }
    if (!strcmp(e, "bmp") || !strcmp(e, "jpg") || !strcmp(e, "jpeg")) {
        view_image(vpath);
        return true;
    }
    if (!strcmp(e, "avi") || !strcmp(e, "mjpeg") || !strcmp(e, "mjpg")) {
        view_video(vpath);
        return true;
    }
    for (int i = 0; i < ARRAY_N(text); i++) {
        if (!strcmp(e, text[i])) {
            edit_file(vpath);
            return true;
        }
    }
    return false;
}
