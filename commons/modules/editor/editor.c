/* BlackDeck - text editor. Gap buffer, UTF-8 aware, soft word wrap.
 * The gap always sits at the cursor, so typing is O(1).
 *
 * This file is the editor as the user sees it: drawing, the commands and the
 * key loop. The buffer and the wrapping are in ed_text.c, loading and saving
 * in ed_file.c, undo/redo in ed_undo.c, selection and clipboard in ed_clip.c.
 * The same editor runs as the EDIT app, as the viewer FILES opens text with
 * (edit_file) and, with silent autosave, under NOTES (edit_note).
 *
 * Keys (^ is the modifier, CHORD): ^s save, ^w save as, ^z undo, ^y redo,
 * ^m start/end a selection (then every cursor movement extends it), ^a select
 * all, ^c copy, ^x cut, ^v paste, ^f find, ^n find next, ^t top, ^b end,
 * ^u / ^d page up / down, ^k delete line, ^i info, ^q close. The trackball
 * click or microphone tap opens the command menu. */
#include <ctype.h>
#include "modules/ui.h"
#include "modules/editor/editor_i.h"

#define AUTOSAVE_IDLE_MS    5000             /* a note is saved after this long without a key... */
#define AUTOSAVE_EVERY_MS   30000            /* ...and at least this often while typing */

/* Moves the first visible line so that the cursor is on screen, scrolling as little as possible. */
static void scroll_to_cursor(ed_t *e)
{
    size_t len = ED_LEN(e);
    if (e->top > len)
        e->top = len;
    e->top = ed_vstart(e, e->top);                /* an edit above may have moved the line start */
    size_t cursor_line = ed_vstart(e, e->gs);
    if (cursor_line <= e->top) {
        e->top = cursor_line;
        return;
    }
    int count = 0;                                /* visual lines between top and cursor */
    bool nl;
    for (size_t s = e->top; s < cursor_line; count++) {
        size_t n = ed_vnext(e, s, &nl);
        if (n <= s)
            break;
        s = n;
    }
    for (; count >= ED_VROWS; count--)
        e->top = ed_vnext(e, e->top, &nl);
}

/* The display charset fits in a byte. A normal blank is a zero cell. */
static void paint(uint16_t *cells, int r, int col, int ch, int attr)
{
    if (cells) {
        uint16_t *old = &cells[r * COLS + col];
        uint16_t cell = (ch == ' ' && attr == A_NORM) ? 0 : (attr << 8) | ch;
        if (*old == cell)
            return;
        *old = cell;
    }
    tui_char(col, BODY_ROW + r, ch, attr);
}

/* Draws the frame (file name, "*" if modified, position in percent) and the visible text;
 * the cursor is the highlighted cell and the selection is drawn inverted, line breaks included. */
static void draw(ed_t *e, const char *controls, uint16_t *cells, bool refresh)
{
    char title[64], hints[80];
    size_t len = ED_LEN(e), sel_a = 0, sel_b = 0;
    ed_sel_range(e, &sel_a, &sel_b);              /* stays empty if nothing is selected */
    snprintf(title, sizeof title, "%s%s", e->path[0] ? fs_base(e->path) : "untitled", e->dirty ? " *" : "");
    snprintf(hints, sizeof hints, "%s %3d%%",
             e->sel ? "^c:copy ^x:cut ^v:paste ^m:end" : controls,
             len ? (int)((uint64_t)e->gs * 100 / len) : 0);
    scroll_to_cursor(e);
    if (refresh || !cells) {
        ui_frame(title, hints);
        if (cells)
            memset(cells, 0, ED_VROWS * COLS * sizeof *cells);
    } else {
        ui_bars(title, hints);
    }
    bool ended = false;
    size_t s = e->top;
    for (int r = 0; r < ED_VROWS; r++) {
        int col = 0;
        bool nl = false;
        size_t n = (s < len) ? ed_vnext(e, s, &nl) : len;
        for (size_t i = s; i < n; col++) {
            char tmp[4];
            int cl = ed_clen(e, i), adv;
            for (int k = 0; k < cl; k++)
                tmp[k] = ed_at(e, i + k);
            int ch = tmp[0] == '\n' ? ' ' : utf8_dec(tmp, tmp + cl, &adv);
            if (col < COLS)
                paint(cells, r, col, ch, i == e->gs ? A_HINV : (i >= sel_a && i < sel_b) ? A_INV : A_NORM);
            i += cl;
        }
        if (n >= len && !nl) {                    /* the text ends on this row */
            if (!ended && e->gs == len && col < COLS)
                paint(cells, r, col++, ' ', A_HINV);
            if (!cells)
                break;
            ended = true;
        }
        if (cells)
            while (col < COLS)
                paint(cells, r, col++, ' ', A_NORM);
        s = n;
    }
}

/* ---- commands ---------------------------------------------------------- */

/* Moves the cursor to the next match of e->find after it, ignoring case and wrapping
 * around the end of the text. */
static void find_next(ed_t *e)
{
    size_t len = ED_LEN(e), find_len = strlen(e->find);
    if (!find_len || len < find_len)
        return;
    for (size_t k = 1; k <= len; k++) {
        size_t i = (e->gs + k) % len;
        if (i + find_len > len)
            continue;
        size_t j = 0;
        while (j < find_len && tolower((unsigned char)ed_at(e, i + j)) == tolower((unsigned char)e->find[j]))
            j++;
        if (j == find_len) {
            ed_move_gap(e, i);
            return;
        }
    }
    ui_toast("not found");
}

/* Deletes the paragraph (real line) the cursor is in, with its line break. */
static void del_line(ed_t *e)
{
    size_t len = ED_LEN(e), a = ed_para_start(e, e->gs), b = e->gs;
    while (b < len && ed_at(e, b) != '\n')
        b++;
    if (b < len)
        b++;
    e->sel = false;
    ed_edit(e, a, b - a, NULL, 0, ED_EDIT_OTHER);
}

/* Cursor one visual line up, keeping the sticky column. False if it is on the first line. */
static bool line_up(ed_t *e)
{
    size_t vs = ed_vstart(e, e->gs);
    if (vs == 0)
        return false;
    ed_move_gap(e, ed_at_col(e, ed_vstart(e, vs - 1), e->want));
    return true;
}

/* Cursor one visual line down, keeping the sticky column; from the last line it goes to the
 * end of the text. False if it was on the last line. */
static bool line_down(ed_t *e)
{
    bool nl;
    size_t len = ED_LEN(e), vs = ed_vstart(e, e->gs), n = ed_vnext(e, vs, &nl);
    if (n >= len && !nl) {
        ed_move_gap(e, len);
        return false;
    }
    ed_move_gap(e, n >= len ? len : ed_at_col(e, n, e->want));
    return true;
}

/* Cursor one screen up (dir < 0) or down. */
static void page(ed_t *e, int dir)
{
    for (int i = 0; i < ED_VROWS - 1; i++) {
        if (!(dir < 0 ? line_up(e) : line_down(e)))
            break;
    }
}

/* Puts the cursor where the screen was touched. */
static void touch_cursor(ed_t *e)
{
    int row = in_ty / FH - BODY_ROW, col = (in_tx - OX) / FW;
    size_t len = ED_LEN(e);
    if (row < 0 || row >= ED_VROWS)
        return;
    size_t s = e->top;                            /* start of the visual line on that row */
    bool nl;
    for (int i = 0; i < row && s < len; i++) {
        size_t n = ed_vnext(e, s, &nl);
        if (n >= len && !nl)
            break;
        s = n;
    }
    ed_move_gap(e, s >= len ? len : ed_at_col(e, s, col));
}

/* Before closing: with unsaved changes asks what to do (a note is just saved).
 * 0 = stay, 1 = leave */
static int ask_leave(ed_t *e)
{
    if (!e->dirty)
        return 1;
    if (e->autosave) {
        ed_save(e);
        return 1;
    }
    static const char *const it[] = { "Save and close", "Discard changes", "Keep editing" };
    int r = ui_menu("UNSAVED CHANGES", it, 3, 0);
    if (r == 0)
        return ed_save(e) ? 1 : 0;
    return r == 1 ? 1 : 0;
}

/* The command menu: returns the key chord of the command chosen, -1 if none. */
static int command_menu(void)
{
    static const char *const it[] = {
        "Save         ^s", "Save as      ^w", "Undo         ^z", "Redo         ^y", "Select       ^m",
        "Select all   ^a", "Copy         ^c", "Cut          ^x", "Paste        ^v", "Find         ^f",
        "Find next    ^n", "Top          ^t", "End          ^b", "Page up      ^u", "Page down    ^d",
        "Delete line  ^k", "Info         ^i", "Close        ^q" };
    static const char keys[] = "swzymacxvfntbudkiq";      /* the chord of each item, in order */
    int r = ui_menu("EDIT", it, ARRAY_N(it), 0);
    return r < 0 ? -1 : CHORD(keys[r]);
}

/* True for the keys that type or erase text: the ones consecutive presses of which are
 * grouped in one undo step. */
static bool is_typing(int k)
{
    return (k >= 0x20 && k < 0x7F) || k == K_TAB || k == K_BKSP;
}

/* The editor: opens vpath (NULL = a new untitled text) and runs until the user closes it.
 * With autosave the text is saved without asking: when idle, every 30 s and on leaving. */
void ed_run(const char *vpath, bool autosave, const char *controls)
{
    ed_t *e = calloc(1, sizeof *e);
    if (!e)
        return;
    e->autosave = autosave;
    if (!ed_load(e, vpath)) {
        free(e);
        return;
    }
    uint16_t *cells = calloc(ED_VROWS * COLS, sizeof *cells);
    bool refresh = true;
    bool keep_want = false;                       /* after a vertical move: keep the sticky column */
    uint32_t last_save = hal_ms();
    for (;;) {
        if (!keep_want)
            e->want = ed_col_of(e, ed_vstart(e, e->gs), e->gs);
        keep_want = false;
#ifdef ED_SELFCHECK
        ed_selfcheck(e);
#endif
        draw(e, controls, cells, refresh);
        int k = in_get_ex(e->autosave ? AUTOSAVE_IDLE_MS : -1, IN_MIC_MENU);
        /* Menus, commands and close prompts may have covered the text. */
        refresh = k == K_MENU || k == K_OK || IS_BACK(k) || (k & K_CHORD);
        size_t len = ED_LEN(e);
        if (e->autosave && e->dirty && (k == K_NONE || hal_ms() - last_save > AUTOSAVE_EVERY_MS)) {
            ed_save(e);
            last_save = hal_ms();
        }
        if (k == K_NONE)
            continue;
        if (k == K_QUIT) {
            if (e->dirty && !e->autosave) {       /* a global app switch must not eat unsaved text */
                int target = sys_take_pending();
                if (!ask_leave(e))
                    continue;
                sys_goto(target);
            } else if (e->dirty) {
                ed_save(e);
            }
            break;
        }
        if (k == K_OK || k == K_MENU) {
            k = command_menu();
            if (k < 0)
                continue;
        }
        if (!is_typing(k))                        /* anything else ends a run of typing: see ed_undo.c */
            ed_undo_seal(e);
        if (k == K_ESC && e->sel) {               /* "back" first gives up the selection */
            e->sel = false;
            continue;
        }
        if (k == K_ESC || k == CHORD('q')) {
            if (ask_leave(e))
                break;
            continue;
        }
        switch (k) {
        case K_LEFT:
            if (e->gs > 0)
                ed_move_gap(e, ed_prev_char(e, e->gs));
            break;
        case K_RIGHT:
            if (e->gs < len)
                ed_move_gap(e, e->gs + ed_clen(e, e->gs));
            break;
        case K_UP:
            line_up(e);
            keep_want = true;
            break;
        case K_DOWN:
            line_down(e);
            keep_want = true;
            break;
        case K_ENTER:
            ed_put(e, "\n", 1, ED_EDIT_OTHER);
            break;
        case K_TAB:
            ed_put(e, "  ", 2, ED_EDIT_TYPE);
            break;
        case K_BKSP:                              /* erases the selection, or the character before */
            if (!ed_put(e, NULL, 0, ED_EDIT_OTHER) && e->gs > 0) {
                size_t prev = ed_prev_char(e, e->gs);
                ed_edit(e, prev, e->gs - prev, NULL, 0, ED_EDIT_BKSP);
            }
            break;
        case K_TOUCH:
            touch_cursor(e);
            break;
        case CHORD('s'):
            ed_save(e);
            break;
        case CHORD('w'):
            ed_save_as(e);
            break;
        case CHORD('z'):
            ed_undo(e);
            break;
        case CHORD('y'):
            ed_redo(e);
            break;
        case CHORD('m'):
            ed_sel_toggle(e);
            break;
        case CHORD('a'):
            ed_sel_all(e);
            break;
        case CHORD('c'):
            ed_copy(e);
            break;
        case CHORD('x'):
            ed_cut(e);
            break;
        case CHORD('v'):
            ed_paste(e);
            break;
        case CHORD('f'):
            if (ui_input("FIND", e->find, sizeof e->find))
                find_next(e);
            break;
        case CHORD('n'):
            find_next(e);
            break;
        case CHORD('t'):
            ed_move_gap(e, 0);
            break;
        case CHORD('b'):
            ed_move_gap(e, len);
            break;
        case CHORD('u'):
            page(e, -1);
            keep_want = true;
            break;
        case CHORD('d'):
            page(e, 1);
            keep_want = true;
            break;
        case CHORD('k'):
            del_line(e);
            break;
        case CHORD('i'):
            ed_info(e);
            break;
        default:
            if (k >= 0x20 && k < 0x7F) {          /* printable ASCII is typed */
                char c = (char)k;
                ed_put(e, &c, 1, ED_EDIT_TYPE);
            }
        }
    }
    free(cells);
    ed_undo_free(e);
    free(e->buf);
    free(e);
}
