/* BlackDeck - text editor: selection and clipboard.
 *
 * The selection is the text between the mark (where it was started) and the
 * cursor; it grows and shrinks as the cursor moves and ends at the first
 * edit. The clipboard is a single block of bytes that belongs to the editor
 * module, not to one open file: it stays when the editor closes, so text can
 * be copied from one file or note and pasted into another, until reboot.
 * It holds at most ED_CLIP_MAX bytes (malloc() puts a block that large in
 * PSRAM on the device). */
#include "modules/editor/editor_i.h"

static char *clip;                           /* the clipboard, NULL while empty */
static size_t clip_len;                      /* bytes in it */

/* Puts a copy of the n bytes at s in the clipboard, in place of what was there. Returns
 * false, keeping the old content, if n is 0 or over ED_CLIP_MAX or there is no memory. */
bool ed_clip_set(const char *s, size_t n)
{
    if (n == 0 || n > ED_CLIP_MAX)
        return false;
    char *copy = malloc(n);
    if (!copy)
        return false;
    memcpy(copy, s, n);
    free(clip);
    clip = copy;
    clip_len = n;
    return true;
}

/* The clipboard: returns its bytes (not 0-terminated; NULL if empty) and sets *n to how many. */
const char *ed_clip_get(size_t *n)
{
    *n = clip_len;
    return clip;
}

/* The selected range [*a, *b) in text positions. False if nothing is selected. */
bool ed_sel_range(const ed_t *e, size_t *a, size_t *b)
{
    if (!e->sel || e->mark == e->gs)
        return false;
    *a = MIN(e->mark, e->gs);
    *b = MAX(e->mark, e->gs);
    return true;
}

/* Starts a selection at the cursor, or ends the one in progress. */
void ed_sel_toggle(ed_t *e)
{
    e->sel = !e->sel;
    e->mark = e->gs;
}

/* Selects the whole text: mark at the start, cursor at the end. */
void ed_sel_all(ed_t *e)
{
    ed_move_gap(e, ED_LEN(e));
    e->mark = 0;
    e->sel = e->gs > 0;
}

/* Copies the selection to the clipboard and ends it. Returns false, with a toast, if there
 * is no selection or it does not fit. */
bool ed_copy(ed_t *e)
{
    size_t a, b;
    if (!ed_sel_range(e, &a, &b)) {
        ui_toast("no selection (^m starts one)");
        return false;
    }
    /* the cursor (the gap) is at one end of the selection, so its bytes are in one piece */
    const char *s = a < e->gs ? e->buf + a : e->buf + e->ge;
    if (!ed_clip_set(s, b - a)) {
        if (b - a > ED_CLIP_MAX)
            ui_toast("too large to copy (max %u KB)", ED_CLIP_MAX / 1024);
        else
            ui_toast("out of memory");
        return false;
    }
    e->sel = false;
    ui_toast("copied %u bytes", (unsigned)(b - a));
    return true;
}

/* Moves the selection to the clipboard: nothing is deleted if it could not be copied. */
void ed_cut(ed_t *e)
{
    size_t a, b;
    if (!ed_sel_range(e, &a, &b)) {
        ui_toast("no selection (^m starts one)");
        return;
    }
    if (ed_copy(e))
        ed_edit(e, a, b - a, NULL, 0, ED_EDIT_OTHER);
}

/* Puts the n bytes at s at the cursor, or in place of the selection if there is one (with
 * n = 0 it just deletes the selection). kind is the ED_EDIT_* of the undo step. Returns false
 * if the text is full, or if there was nothing to do. */
bool ed_put(ed_t *e, const char *s, size_t n, int kind)
{
    size_t a = e->gs, b = e->gs;
    ed_sel_range(e, &a, &b);
    e->sel = false;
    if (a == b && n == 0)
        return false;
    return ed_edit(e, a, b - a, s, n, kind);
}

/* Pastes the clipboard at the cursor (over the selection, if there is one); the cursor ends
 * after the pasted text. */
void ed_paste(ed_t *e)
{
    if (!clip_len) {
        ui_toast("clipboard is empty");
        return;
    }
    ed_put(e, clip, clip_len, ED_EDIT_OTHER);
}
