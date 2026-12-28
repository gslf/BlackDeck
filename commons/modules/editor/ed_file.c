/* BlackDeck - text editor: files. Loading a file into the gap buffer, saving
 * it back (asking for a name when the text has none yet), "save as" and the
 * info box with the size of the text. */
#include <ctype.h>
#include "modules/editor/editor_i.h"

/* Allocates the buffer and reads the file into it, cursor at the start. vpath may be NULL
 * (untitled) or name a file that does not exist yet (empty text, created at the first save).
 * Returns false, after telling why, if the file cannot be edited. */
bool ed_load(ed_t *e, const char *vpath)
{
    uint32_t sz = 0;
    bool dir = false;
    if (vpath && fs_stat(vpath, &sz, &dir)) {
        if (dir)
            return false;
        if (sz > ED_MAX) {
            ui_msg("EDIT", "File too large for the editor (max %u KB).", ED_MAX / 1024);
            return false;
        }
    } else {
        sz = 0;
    }
    e->cap = sz + ED_SLACK;
    e->buf = malloc(e->cap);
    if (!e->buf) {
        ui_msg("EDIT", "Out of memory.");
        return false;
    }
    size_t n = 0;
    if (sz) {
        FILE *f = fs_open(vpath, "rb");
        if (!f) {
            free(e->buf);
            e->buf = NULL;
            ui_msg("EDIT", "Cannot open file.");
            return false;
        }
        /* the text goes at the end of the buffer: the gap (the cursor) is at the start */
        n = fread(e->buf + e->cap - sz, 1, sz, f);
        fclose(f);
        if (n < sz)                               /* short read: keep what came against the end */
            memmove(e->buf + e->cap - n, e->buf + e->cap - sz, n);
    }
    e->gs = 0;
    e->ge = e->cap - n;
    if (vpath)
        bd_strlcpy(e->path, vpath, sizeof e->path);
    return true;
}

/* Writes the text to e->path, asking for a name (a new file in the home folder) if there is
 * none. Returns false if the user gave up or the write failed. */
bool ed_save(ed_t *e)
{
    if (!e->path[0]) {
        char name[48] = "";
        if (!ui_input("SAVE AS (in home folder)", name, sizeof name) || !name[0])
            return false;
        if (strchr(name, '/') || strstr(name, "..")) {
            ui_toast("bad name");
            return false;
        }
        if (!*fs_ext(name) && strlen(name) < sizeof name - 5)
            strcat(name, ".txt");
        char p[PATH_MAX_BD];
        fs_join(p, sizeof p, fs_home(), name);
        if (fs_stat(p, NULL, NULL) && !ui_confirm("%s exists. Overwrite?", name))
            return false;
        bd_strlcpy(e->path, p, sizeof e->path);
    }
    FILE *f = fs_open(e->path, "wb");
    bool ok = f != NULL;
    if (ok && e->gs)                              /* the two halves around the gap */
        ok = fwrite(e->buf, 1, e->gs, f) == e->gs;
    if (ok && e->cap > e->ge)
        ok = fwrite(e->buf + e->ge, 1, e->cap - e->ge, f) == e->cap - e->ge;
    if (f && fclose(f) != 0)
        ok = false;
    if (ok) {
        e->dirty = false;
        ed_undo_saved(e);
        if (!e->autosave)
            ui_toast("saved %u bytes", (unsigned)ED_LEN(e));
    } else {
        ui_msg("ERROR", "Could not write %s", e->path);
    }
    return ok;
}

/* "Save as": forgets the path so that ed_save() asks for a name; puts it back if nothing was saved. */
void ed_save_as(ed_t *e)
{
    char old[PATH_MAX_BD];
    bd_strlcpy(old, e->path, sizeof old);
    e->path[0] = 0;
    if (!ed_save(e) && !e->path[0])
        bd_strlcpy(e->path, old, sizeof e->path);
}

/* Shows the size of the text in bytes, lines and words. */
void ed_info(ed_t *e)
{
    size_t len = ED_LEN(e), lines = 1, words = 0;
    bool in_word = false;
    for (size_t i = 0; i < len; i++) {
        char c = ed_at(e, i);
        if (c == '\n')
            lines++;
        bool w = !isspace((unsigned char)c);
        if (w && !in_word)
            words++;
        in_word = w;
    }
    ui_msg("INFO", "%s\n%u bytes, %u lines, %u words", e->path[0] ? e->path : "untitled", (unsigned)len,
           (unsigned)lines, (unsigned)words);
}
