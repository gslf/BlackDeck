/* BlackDeck - text editor internals, shared by editor.c (screen, commands, key loop),
 * ed_text.c (the gap buffer and the word-wrapped view of it), ed_file.c (loading and
 * saving), ed_undo.c (the undo history) and ed_clip.c (selection and clipboard).
 *
 * The text is one UTF-8 byte array with a gap at the cursor:
 *
 *     buf: [ text before the cursor | gap ............ | text after the cursor ]
 *          0                        gs                 ge                     cap
 *
 * so typing and deleting at the cursor never move the text. A "position" is
 * an offset in the text as if the gap were not there (0 .. ED_LEN). */
#ifndef BD_EDITOR_I_H
#define BD_EDITOR_I_H
#include "apps/apps.h"
#include "hal/hal.h"

#define ED_MAX   (512u * 1024u)              /* largest editable file */
#define ED_SLACK 4096u                       /* smallest gap made when the buffer is (re)allocated */

/* Memory the undo history may use, in bytes (removed text plus one ed_step_t per step). It is
 * larger than ED_MAX so that any single step, even "select all, cut" on the largest file, fits.
 * malloc() serves blocks this large from PSRAM on the device. A test build may set it lower. */
#ifndef ED_UNDO_MAX
#define ED_UNDO_MAX (ED_MAX + 64u * 1024u)
#endif
#define ED_CLIP_MAX (64u * 1024u)            /* largest text the clipboard takes, in bytes */

/* How an edit may join the undo step before it (see ed_edit). */
enum {
    ED_EDIT_OTHER,                           /* always a step of its own */
    ED_EDIT_TYPE,                            /* typing: joins the typing just before it, word by word */
    ED_EDIT_BKSP                             /* backspace: joins the backspaces just before it */
};

/* One undo step: at `pos` the edit removed n_del bytes (kept in text) and put n_ins bytes,
 * which are in the buffer. Undoing swaps the two, and the step then describes the redo. */
typedef struct {
    size_t pos, n_ins, n_del;
    size_t cap;                              /* bytes allocated for text */
    char *text;                              /* the removed bytes (NULL if cap is 0) */
    uint8_t kind;                            /* ED_EDIT_* */
} ed_step_t;

/* The undo history: steps v[0 .. depth) can be undone (v[depth - 1] first), v[depth .. n) redone. */
typedef struct {
    ed_step_t *v;
    int n, depth, cap;                       /* steps stored, steps applied, steps allocated */
    int saved;                               /* depth at which the text is what the file holds, -1 = never */
    size_t bytes;                            /* memory in use, compared with ED_UNDO_MAX */
    bool open;                               /* the last step may still take more typing / backspaces */
} ed_undo_t;

typedef struct {
    char *buf;
    size_t cap, gs, ge;                      /* gap = [gs, ge), cursor = gs */
    size_t top;                              /* first visible visual line */
    int want;                                /* sticky column for up/down */
    bool dirty, autosave;                    /* unsaved changes; note mode: saves by itself */
    bool sel;                                /* selecting: the text between mark and the cursor */
    size_t mark;                             /* where the selection started (valid while sel) */
    ed_undo_t undo;
    char path[PATH_MAX_BD];                  /* "" = untitled */
    char find[32];                           /* last search text */
} ed_t;

#define ED_LEN(e)  ((e)->cap - ((e)->ge - (e)->gs))   /* bytes of text */
#define ED_WRAPW   (COLS - 1)                /* characters per visual line (the last column stays free) */
#define ED_VROWS   BODY_ROWS                 /* visual lines on screen */

/* The byte at position i. */
static inline char ed_at(const ed_t *e, size_t i)
{
    return i < e->gs ? e->buf[i] : e->buf[i + (e->ge - e->gs)];
}

/* Bytes of the UTF-8 character at position i. A sequence that is cut short or malformed
 * counts as single bytes, so the editor can walk through any file. */
static inline int ed_clen(const ed_t *e, size_t i)
{
    uint8_t c = (uint8_t)ed_at(e, i);
    int n = c < 0xC0 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : c < 0xF8 ? 4 : 1;
    size_t len = ED_LEN(e);
    for (int k = 1; k < n; k++) {
        if (i + k >= len || ((uint8_t)ed_at(e, i + k) & 0xC0) != 0x80)
            return 1;
    }
    return n;
}

/* ---- gap buffer (ed_text.c) ---- */
size_t ed_prev_char(const ed_t *e, size_t i);           /* start of the character before position i */
void   ed_move_gap(ed_t *e, size_t pos);                /* moves the cursor to pos */
bool   ed_grow(ed_t *e, size_t need);                   /* makes room for `need` more bytes of text */
/* Replaces the n_del bytes at pos with the n_ins bytes at s, cursor after them; no undo step
 * (the editor's commands go through ed_edit). False, text untouched, if it cannot grow. */
bool   ed_replace(ed_t *e, size_t pos, size_t n_del, const char *s, size_t n_ins);

/* ---- visual lines (ed_text.c): the text as it is word-wrapped on screen ---- */
size_t ed_vnext(const ed_t *e, size_t s, bool *nl);     /* start of the visual line after the one at s */
size_t ed_para_start(const ed_t *e, size_t i);          /* start of the paragraph (real line) holding i */
size_t ed_vstart(const ed_t *e, size_t pos);            /* start of the visual line holding pos */
int    ed_col_of(const ed_t *e, size_t vs, size_t pos); /* column of pos in the visual line starting at vs */
size_t ed_at_col(const ed_t *e, size_t vs, int col);    /* position closest to column col in that line */

/* ---- undo history (ed_undo.c) ---- */
/* The edit every command uses: ed_replace() recorded as an undo step (kind: ED_EDIT_*). It
 * ends the selection and marks the text modified. False, with a toast, if the text is full. */
bool   ed_edit(ed_t *e, size_t pos, size_t n_del, const char *s, size_t n_ins, int kind);
void   ed_undo_seal(ed_t *e);                           /* the next edit starts a new undo step */
void   ed_undo(ed_t *e);                                /* takes back the last step */
void   ed_redo(ed_t *e);                                /* does again the step last undone */
void   ed_undo_saved(ed_t *e);                          /* the text as it is now is what the file holds */
void   ed_undo_free(ed_t *e);                           /* releases the history */
#ifdef ED_SELFCHECK
void   ed_selfcheck(const ed_t *e);                     /* test builds: asserts that all is consistent */
#endif

/* ---- selection and clipboard (ed_clip.c) ---- */
/* The clipboard is one block of bytes owned by the editor module. It outlives the editor
 * screen, so text can be carried from one file or note to another, and is lost at reboot. */
bool   ed_clip_set(const char *s, size_t n);            /* copies n bytes in; false if it cannot */
const char *ed_clip_get(size_t *n);                     /* the bytes held (no terminator), *n = how many */

bool   ed_sel_range(const ed_t *e, size_t *a, size_t *b);   /* the selection [a, b); false if empty */
void   ed_sel_toggle(ed_t *e);                          /* starts a selection at the cursor, or ends it */
void   ed_sel_all(ed_t *e);                             /* selects the whole text */
bool   ed_copy(ed_t *e);                                /* selection to the clipboard; false if it did not */
void   ed_cut(ed_t *e);                                 /* the same, then deletes it */
void   ed_paste(ed_t *e);                               /* clipboard at the cursor, replacing the selection */
/* Puts n bytes at the cursor (n = 0: nothing), in place of the selection if there is one. */
bool   ed_put(ed_t *e, const char *s, size_t n, int kind);

/* ---- files (ed_file.c) ---- */
bool   ed_load(ed_t *e, const char *vpath);             /* allocates the buffer and reads the file */
bool   ed_save(ed_t *e);                                /* writes the file, asking for a name if untitled */
void   ed_save_as(ed_t *e);                             /* writes it under a new name */
void   ed_info(ed_t *e);                                /* shows bytes, lines and words */

#endif
