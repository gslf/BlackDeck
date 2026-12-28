/* BlackDeck - text editor: undo and redo.
 *
 * Every change to the text is one call of ed_edit(): "at pos, n_del bytes go
 * and n_ins bytes come". The history keeps a step for each (ed_step_t in
 * editor_i.h) holding only the bytes that went away: the ones that came are
 * in the buffer. Undoing a step puts the old bytes back and keeps, in their
 * place, the ones it takes out, so the same step then serves the redo, and
 * undo and redo are one operation (swap_step).
 *
 * Typing joins the step before it one word at a time and a run of backspaces
 * is a single step, as long as nothing else happens in between
 * (ed_undo_seal). Memory is bounded by ED_UNDO_MAX: when the history passes
 * it the oldest steps are forgotten.
 *
 * The history also knows at which depth the text equals the saved file, so
 * that undoing back to it clears the "modified" mark. */
#include "modules/editor/editor_i.h"
#ifdef ED_SELFCHECK
#include <assert.h>
#endif

#define STEPS_FIRST   64                          /* steps allocated at first; doubled when full */
#define TEXT_FIRST    16                          /* smallest block for the text of a growing step */
/* When the history is over ED_UNDO_MAX the oldest steps are dropped down to this, several at
 * a time, so that not every key typed afterwards has to shift the whole array. */
#define UNDO_LOW      (ED_UNDO_MAX - ED_UNDO_MAX / 8)

/* Memory a step accounts for. */
static size_t step_cost(const ed_step_t *t)
{
    return sizeof *t + t->cap;
}

/* Frees the text of steps v[from .. to) and takes them off the memory count. */
static void free_steps(ed_undo_t *u, int from, int to)
{
    for (int i = from; i < to; i++) {
        u->bytes -= step_cost(&u->v[i]);
        free(u->v[i].text);
    }
}

/* Forgets the steps that could be redone. */
static void drop_redo(ed_undo_t *u)
{
    free_steps(u, u->depth, u->n);
    u->n = u->depth;
    if (u->saved > u->depth)                      /* the saved text was among them */
        u->saved = -1;
}

/* Forgets the k oldest steps (k <= depth). */
static void drop_oldest(ed_undo_t *u, int k)
{
    if (k <= 0)
        return;
    free_steps(u, 0, k);
    memmove(u->v, u->v + k, (size_t)(u->n - k) * sizeof *u->v);
    u->n -= k;
    u->depth -= k;
    u->saved = u->saved >= k ? u->saved - k : -1;
}

/* Forgets everything: used when a step cannot be stored, since the steps before it would no
 * longer describe the text. The saved state cannot be reached by undoing any more. */
static void drop_all(ed_undo_t *u)
{
    free_steps(u, 0, u->n);
    u->n = 0;
    u->depth = 0;
    u->saved = -1;
    u->open = false;
}

/* Brings the history back under ED_UNDO_MAX without touching step v[keep]: first the oldest
 * steps go, then, if that is not enough, the redo steps farthest away. */
static void trim(ed_undo_t *u, int keep)
{
    if (u->bytes <= ED_UNDO_MAX)
        return;
    int k = 0;
    size_t bytes = u->bytes;
    while (k < keep && k < u->depth && bytes > UNDO_LOW) {
        bytes -= step_cost(&u->v[k]);
        k++;
    }
    drop_oldest(u, k);
    keep -= k;
    while (u->bytes > ED_UNDO_MAX && u->n > keep + 1) {
        free_steps(u, u->n - 1, u->n);
        u->n--;
        if (u->saved > u->n)
            u->saved = -1;
    }
}

/* Appends an empty step after the applied ones (the redo steps are forgotten).
 * Returns NULL if there is no memory. */
static ed_step_t *push_step(ed_undo_t *u)
{
    drop_redo(u);
    if (u->n == u->cap) {
        int cap = u->cap ? u->cap * 2 : STEPS_FIRST;
        ed_step_t *v = realloc(u->v, (size_t)cap * sizeof *v);
        if (!v)
            return NULL;
        u->v = v;
        u->cap = cap;
    }
    ed_step_t *t = &u->v[u->n++];
    memset(t, 0, sizeof *t);
    u->depth = u->n;
    u->bytes += step_cost(t);
    return t;
}

/* Puts the n bytes at s in front of the text of step t (a backspace step growing backwards).
 * False if there is no memory. */
static bool prepend(ed_undo_t *u, ed_step_t *t, const char *s, size_t n)
{
    if (t->n_del + n > t->cap) {
        size_t cap = MAX(t->cap * 2, MAX(t->n_del + n, TEXT_FIRST));
        char *text = malloc(cap);
        if (!text)
            return false;
        if (t->n_del)
            memcpy(text + n, t->text, t->n_del);
        free(t->text);
        t->text = text;
        u->bytes += cap - t->cap;
        t->cap = cap;
    } else {
        memmove(t->text + n, t->text, t->n_del);
    }
    memcpy(t->text, s, n);
    t->n_del += n;
    t->pos -= n;
    return true;
}

/* True if the edit about to happen (the gap is at pos, the bytes to delete right after it)
 * was taken into the last step instead of needing a step of its own. */
static bool join_last(ed_t *e, size_t pos, size_t n_del, const char *s, size_t n_ins, int kind)
{
    ed_undo_t *u = &e->undo;
    if (!u->open || u->depth != u->n || u->depth == 0)
        return false;
    ed_step_t *t = &u->v[u->depth - 1];
    if (kind != t->kind)
        return false;
    if (kind == ED_EDIT_TYPE && n_del == 0 && pos == t->pos + t->n_ins) {
        /* a word typed after a space is a step of its own: undo goes back word by word */
        if (s[0] != ' ' && pos > 0 && ed_at(e, pos - 1) == ' ')
            return false;
        t->n_ins += n_ins;
        return true;
    }
    if (kind == ED_EDIT_BKSP && n_ins == 0 && t->n_ins == 0 && pos + n_del == t->pos)
        return prepend(u, t, e->buf + e->ge, n_del);
    return false;
}

/* Records the edit about to happen (the gap is at pos) in the history. If there is no memory
 * for it the history is emptied and the edit cannot be undone. */
static void record(ed_t *e, size_t pos, size_t n_del, const char *s, size_t n_ins, int kind)
{
    ed_undo_t *u = &e->undo;
    if (!join_last(e, pos, n_del, s, n_ins, kind)) {
        char *text = n_del ? malloc(n_del) : NULL;
        ed_step_t *t = (n_del && !text) ? NULL : push_step(u);
        if (!t) {
            free(text);
            drop_all(u);
            return;
        }
        if (n_del)
            memcpy(text, e->buf + e->ge, n_del);
        t->pos = pos;
        t->n_ins = n_ins;
        t->n_del = n_del;
        t->cap = n_del;
        t->text = text;
        t->kind = (uint8_t)kind;
        u->bytes += n_del;
        u->open = kind != ED_EDIT_OTHER;
    }
    trim(u, u->depth - 1);
}

/* Replaces the n_del bytes at pos with the n_ins bytes at s (not inside the buffer), leaving
 * the cursor after them, and records it as an undo step. kind (ED_EDIT_*) says whether it may
 * join the step before. Returns false, with a toast and nothing changed, if the text is full. */
bool ed_edit(ed_t *e, size_t pos, size_t n_del, const char *s, size_t n_ins, int kind)
{
    if (!n_del && !n_ins)
        return true;
    ed_move_gap(e, pos);
    if (n_ins > n_del && !ed_grow(e, n_ins - n_del)) {
        ui_toast("file is full");
        return false;
    }
    record(e, pos, n_del, s, n_ins, kind);
    ed_replace(e, pos, n_del, s, n_ins);          /* cannot fail: the room is there */
    e->sel = false;
    e->dirty = true;
    return true;
}

/* Ends the step being built: the next typing or backspace starts a new one. Called for
 * every key that is not typing, so that only uninterrupted runs are grouped. */
void ed_undo_seal(ed_t *e)
{
    e->undo.open = false;
}

/* Swaps what step t put in the text with what it took out, and turns t into the opposite
 * step. The cursor ends after the bytes put back. False, with a toast, if memory is missing. */
static bool swap_step(ed_t *e, ed_step_t *t)
{
    ed_undo_t *u = &e->undo;
    char *out = NULL;                             /* the bytes that leave the text now */
    if (t->n_ins) {
        out = malloc(t->n_ins);
        if (!out) {
            ui_toast("out of memory");
            return false;
        }
    }
    ed_move_gap(e, t->pos);
    if (t->n_del > t->n_ins && !ed_grow(e, t->n_del - t->n_ins)) {
        free(out);
        ui_toast("out of memory");
        return false;
    }
    if (t->n_ins)
        memcpy(out, e->buf + e->ge, t->n_ins);
    ed_replace(e, t->pos, t->n_ins, t->text, t->n_del);
    free(t->text);
    u->bytes += t->n_ins;
    u->bytes -= t->cap;
    t->text = out;
    t->cap = t->n_ins;
    t->n_ins = t->n_del;
    t->n_del = t->cap;
    return true;
}

/* After an undo or a redo: no selection, no open step, and the text counts as modified
 * unless this is the depth the file was saved at. */
static void after_swap(ed_t *e)
{
    e->sel = false;
    e->undo.open = false;
    e->dirty = e->undo.depth != e->undo.saved;
}

/* Takes back the last step. */
void ed_undo(ed_t *e)
{
    ed_undo_t *u = &e->undo;
    if (u->depth == 0) {
        ui_toast("nothing to undo");
        return;
    }
    if (!swap_step(e, &u->v[u->depth - 1]))
        return;
    u->depth--;
    trim(u, u->depth);
    after_swap(e);
}

/* Does again the step undone last. */
void ed_redo(ed_t *e)
{
    ed_undo_t *u = &e->undo;
    if (u->depth == u->n) {
        ui_toast("nothing to redo");
        return;
    }
    if (!swap_step(e, &u->v[u->depth]))
        return;
    u->depth++;
    trim(u, u->depth - 1);
    after_swap(e);
}

/* Notes that the text as it is now is what the file holds (after a save). The step being
 * built is closed, so that later typing cannot change the step the mark stands on. */
void ed_undo_saved(ed_t *e)
{
    e->undo.open = false;
    e->undo.saved = e->undo.depth;
}

/* Releases the history (when the editor closes). */
void ed_undo_free(ed_t *e)
{
    ed_undo_t *u = &e->undo;
    free_steps(u, 0, u->n);
    free(u->v);
    memset(u, 0, sizeof *u);
}

#ifdef ED_SELFCHECK
/* Test builds only (-DED_SELFCHECK): stops the program if the buffer, the selection or the
 * history are not consistent. The editor calls it after every key. */
void ed_selfcheck(const ed_t *e)
{
    const ed_undo_t *u = &e->undo;
    size_t bytes = 0;
    assert(e->gs <= e->ge && e->ge <= e->cap && ED_LEN(e) <= ED_MAX);
    assert(!e->sel || e->mark <= ED_LEN(e));
    assert(u->depth >= 0 && u->depth <= u->n && u->n <= u->cap && u->saved <= u->n);
    for (int i = 0; i < u->n; i++) {
        const ed_step_t *t = &u->v[i];
        assert(t->n_del <= t->cap && (t->cap == 0) == (t->text == NULL));
        bytes += sizeof *t + t->cap;
    }
    assert(bytes == u->bytes);
    if (u->depth > 0)                             /* what the last step put is in the text */
        assert(u->v[u->depth - 1].pos + u->v[u->depth - 1].n_ins <= ED_LEN(e));
    assert(e->dirty || u->saved == u->depth);
}
#endif
