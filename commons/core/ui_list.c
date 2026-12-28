/* BlackDeck - UI: scrolling list helpers and the pop-up menu.
 *
 * ui_list_t is the state every scrolling list in the firmware shares (item
 * count, selection, first visible item); the helpers here move the selection
 * and draw the scrollbar, the caller draws the items. ui_menu() is a complete
 * widget built on them: a centred box with tall rows drawn over the current screen, which is
 * put back when the menu closes. */
#include "core/bd.h"
#include "core/sys_i.h"

#define MENU_MIN_W 12                        /* narrowest menu box, in cells */

/* ------------------------------------------------------------------ list */

/* Clamp the selection to the items that exist and scroll the window of `rows`
 * visible items so that it contains the selection and does not run past the end. */
void ui_list_fix(ui_list_t *l, int rows)
{
    if (l->sel >= l->n)
        l->sel = l->n - 1;
    if (l->sel < 0)
        l->sel = 0;
    if (l->sel < l->top)
        l->top = l->sel;
    if (l->sel >= l->top + rows)
        l->top = l->sel - rows + 1;
    if (l->top > l->n - rows)
        l->top = l->n - rows;
    if (l->top < 0)
        l->top = 0;
}

/* Handle a navigation key for a list with `rows` visible items: up/down move
 * by one, left/right by a page. Returns false, leaving the list alone, for any
 * other key. */
bool ui_list_key(ui_list_t *l, int key, int rows)
{
    switch (key) {
    case K_UP:    l->sel--; break;
    case K_DOWN:  l->sel++; break;
    case K_LEFT:  l->sel -= rows; break;
    case K_RIGHT: l->sel += rows; break;
    default: return false;
    }
    ui_list_fix(l, rows);
    return true;
}

/* Number of tall rows (tui_tall) that fit in the height of `grid_rows` plain rows. */
int ui_tall_rows(int grid_rows)
{
    return grid_rows * FH / tui_tall_h();
}

/* Index of the tall row at pixel height y, for a list whose first tall row is
 * grid row `first_row`. Above the list the plain rows count backwards: -1 is
 * the row just above it. */
int ui_tall_hit(int first_row, int y)
{
    int y0 = first_row * FH;
    if (y < y0)
        return -1 - (y0 - 1 - y) / FH;
    return (y - y0) / tui_tall_h();
}

/* Draw a vertical scrollbar in the last column, `rows` cells tall starting at
 * `row`, for a list of `total` items of which `rows` are visible from `top`.
 * Draws nothing when all the items fit. */
void ui_scrollbar(int row, int rows, int total, int top)
{
    if (total <= rows || rows <= 0)
        return;
    int thumb_h = MAX(1, rows * rows / total);
    int thumb_pos = (int)((long)top * (rows - thumb_h) / MAX(1, total - rows));
    for (int i = 0; i < rows; i++)
        tui_char(COLS - 1, row + i, (i >= thumb_pos && i < thumb_pos + thumb_h) ? CH_FULL : CH_VLINE, A_DIM);
}

/* ------------------------------------------------------------------ menu */

/* Pop-up menu. Shows the n strings of items[] in a centred box, with `sel`
 * selected at first, and waits for a choice:
 *   arrows        move the selection (ui_list_key)
 *   enter, click  choose the selected item
 *   tap           choose the item tapped; a tap outside the box closes the menu
 *   a character   with `hot` (one key per item): choose the item with that hot key;
 *                 without: select the next item that starts with that letter
 *   back keys     close the menu
 * Returns the index chosen, or -1 if the menu was closed, n <= 0 or there was
 * no memory to save the screen. */
int ui_menu_hot(const char *title, const char *const *items, int n, int sel, const char *hot)
{
    if (n <= 0)
        return -1;
    uint16_t *snap = gfx_save();
    if (!snap)
        return -1;

    /* box as wide as the title or the longest item, as tall as the screen allows */
    int w = title ? utf8_len(title) + 6 : 0;
    for (int i = 0; i < n; i++)
        w = MAX(w, utf8_len(items[i]) + 4);
    w = CLAMP(w, MENU_MIN_W, COLS - 2);
    /* The items and the bottom edge are tall rows, the top edge a plain one;
     * the box is centred and leaves the two bars free. */
    int vis = MIN(n, (LCD_H - 3 * FH) / tui_tall_h() - 1), h = vis + 2;
    int c0 = (COLS - w) / 2, r0 = (LCD_H - FH - (vis + 1) * tui_tall_h()) / 2 / FH, res = -1;
    ui_list_t l = { n, CLAMP(sel, 0, n - 1), 0 };
    ui_list_fix(&l, vis);

    int drawn_top = -1, drawn_sel = -1;
    for (;;) {
        tui_tall(r0 + 1);
        if (l.top != drawn_top)
            tui_box(c0, r0, w, h, title, A_DIM);
        for (int i = 0; i < vis; i++) {
            int idx = l.top + i;
            if (drawn_top == l.top && drawn_sel != idx && l.sel != idx)
                continue;
            tui_char(c0 + 1, r0 + 1 + i, ' ', idx == l.sel ? A_INV : A_NORM);
            tui_textn(c0 + 2, r0 + 1 + i, w - 3, items[idx], idx == l.sel ? A_INV : A_NORM);
        }
        if (n > vis) {                        /* arrows on the right edge: more items above / below */
            if (l.top > 0)
                tui_char(c0 + w - 1, r0 + 1, CH_TRI_U, A_HI);
            if (l.top + vis < n)
                tui_char(c0 + w - 1, r0 + h - 2, CH_TRI_D, A_HI);
        }
        tui_tall(-1);
        drawn_top = l.top;
        drawn_sel = l.sel;

        int k = in_get(-1);
        if (ui_list_key(&l, k, vis))
            continue;
        if (k == K_ENTER || k == K_OK) {
            res = l.sel;
            break;
        }
        if (IS_BACK(k) || k == K_BKSP)
            break;
        if (k == K_TOUCH) {
            int col = (in_tx - OX) / FW, row = ui_tall_hit(r0 + 1, in_ty);
            if (col > c0 && col < c0 + w - 1 && row >= 0 && row < vis) {      /* on an item */
                res = l.top + row;
                break;
            }
            if (col < c0 || col >= c0 + w || row < -1 || row > vis)           /* outside the box */
                break;
            continue;                                                         /* on the frame */
        }
        if (k > 0x20 && k < 0x7F) {           /* a printable character */
            if (hot) {
                const char *p = strchr(hot, k);
                if (p && p - hot < n) {
                    res = (int)(p - hot);
                    break;
                }
            } else {                          /* jump to the next item starting with this letter */
                for (int i = 1; i <= n; i++) {
                    int idx = (l.sel + i) % n;
                    int a = items[idx][0], b = k;
                    if (a >= 'A' && a <= 'Z')     /* compare ignoring case */
                        a += 32;
                    if (b >= 'A' && b <= 'Z')
                        b += 32;
                    if (a == b) {
                        l.sel = idx;
                        ui_list_fix(&l, vis);
                        break;
                    }
                }
            }
        }
    }
    gfx_restore(snap);
    return res;
}

/* Plain pop-up menu: ui_menu_hot() without hot keys. */
int ui_menu(const char *title, const char *const *items, int n, int sel)
{
    return ui_menu_hot(title, items, n, sel, NULL);
}
