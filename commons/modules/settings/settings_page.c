/* BlackDeck - SETUP: the generic settings page runner.
 *
 * A page is an array of settings_item_t rows (see settings_i.h). The runner
 * draws them as a list, lets the user move and edit, applies every change at
 * once (cfg_apply() plus the row's own callback) and saves the configuration
 * when the page is left. */
#include "modules/ui.h"
#include "modules/settings/settings_i.h"

#define PAGE_MAX_ROWS   32                   /* rows a page can show at once (after the visibility filter) */
#define RANGE_BAR_CELLS 10                   /* width of the bar drawn for an IT_RANGE value */
#define INFO_LABEL_W    12                   /* IT_INFO rows: width of the label... */
#define INFO_VALUE_COL  14                   /* ...and column where the value starts */

/* True when cfg was changed and still has to be written to flash. Set by the
 * runner and, through settings_mark_changed(), by actions that edit cfg
 * themselves; cleared when a page closes and saves. */
static bool changed;

/* Note that cfg was modified by an action (not through a row's value), so the
 * page that is open saves it when it closes. */
void settings_mark_changed(void)
{
    changed = true;
}

/* Write the text shown on the right of row `it` into buf (n bytes): the row's
 * own info text if it has one, otherwise "[on]" / "[off]", the choice name
 * between arrows, a bar with the number, or an arrow for actions. */
static void value_text(const settings_item_t *it, char *buf, int n)
{
    buf[0] = 0;
    if (it->info) {
        it->info(buf, n);
        return;
    }
    switch (it->type) {
    case IT_TOGGLE:
        snprintf(buf, n, "%s", *it->val ? "[on] " : "[off]");
        break;
    case IT_CHOICE:
        /* the name between a left and a right triangle */
        snprintf(buf, n, "\xE2\x97\x80 %s \xE2\x96\xB6", it->choices[*it->val]);
        break;
    case IT_RANGE: {
        int w = RANGE_BAR_CELLS;
        int fill = (it->max > it->min) ? (*it->val - it->min) * w / (it->max - it->min) : 0;
        int p = 0;

        for (int i = 0; i < w && p < n - 8; i++)       /* full block / light shade, 3 bytes each */
            p += snprintf(buf + p, n - p, "%s", i < fill ? "\xE2\x96\x88" : "\xE2\x96\x91");
        snprintf(buf + p, n - p, " %2d", *it->val);
        break;
    }
    case IT_ACTION:
        snprintf(buf, n, "\xE2\x96\xB6");   /* right triangle */
        break;
    }
}

/* Draw row `it` on screen row r. Info rows are dim "label  value" lines (still
 * selectable, with a dimmer highlight); the others show the label on the left
 * and the value right-aligned. */
static void page_draw_row(const settings_item_t *it, int r, bool sel)
{
    char value[64];
    int value_cells;

    value_text(it, value, sizeof value);
    value_cells = utf8_len(value);
    if (it->type == IT_INFO) {
        tui_textn(0, r, COLS, "", sel ? A_DINV : A_NORM);
        tui_textn(1, r, MIN(utf8_len(it->label), INFO_LABEL_W), it->label, sel ? A_DINV : A_DIM);
        tui_textn(INFO_VALUE_COL, r, COLS - INFO_VALUE_COL - 1, value, sel ? A_DINV : A_NORM);
        return;
    }
    tui_textn(0, r, COLS, "", sel ? A_INV : A_NORM);
    tui_textn(1, r, COLS - value_cells - 3, it->label, sel ? A_INV : A_NORM);
    tui_textn(COLS - value_cells - 1, r, value_cells, value, sel ? A_INV : A_HI);
}

/* Show a settings page and let the user edit it until they go back.
 * Rows whose `visible` test fails are skipped; the test runs on every pass, so
 * changing one setting (e.g. the mesh network) can reveal or hide other rows.
 * refresh_ms: how often to redraw live values (-1 = only on key presses). */
void settings_page_run(const char *title, const settings_item_t *all, int n_all, int refresh_ms)
{
    const settings_item_t *items[PAGE_MAX_ROWS];       /* the rows visible on this pass */
    const settings_item_t *cur = NULL;       /* selected row, by identity: rows above it may come and go */
    ui_list_t l = { 0, 0, 0 };

    for (;;) {
        int n = 0;
        int rows = ui_tall_rows(BODY_ROWS);
        int k, dir, old;
        bool enter;
        const settings_item_t *it;

        for (int i = 0; i < n_all && n < PAGE_MAX_ROWS; i++) {
            if (all[i].visible && !all[i].visible())
                continue;
            if (&all[i] == cur)
                l.sel = n;
            items[n++] = &all[i];
        }
        l.n = n;
        if (!cur) {                          /* first pass: start on the first editable row */
            while (l.sel < n - 1 && items[l.sel]->type == IT_INFO)
                l.sel++;
        }
        ui_list_fix(&l, rows);
        cur = n ? items[l.sel] : NULL;

        ui_frame(title, "\xE2\x86\x90\xE2\x86\x92:change enter:select ^q:back");
        tui_tall(BODY_ROW);
        for (int i = 0; i < rows && l.top + i < n; i++)
            page_draw_row(items[l.top + i], BODY_ROW + i, l.top + i == l.sel);
        ui_scrollbar(BODY_ROW, rows, n, l.top);
        tui_tall(-1);

        k = in_get(refresh_ms);
        if (k == K_NONE)
            continue;
        if (k == K_QUIT || IS_BACK(k) || k == K_BKSP)
            break;
        if (!n)
            continue;
        if (k == K_UP || k == K_DOWN) {
            ui_list_key(&l, k, rows);
            cur = items[l.sel];
            continue;
        }
        if (k == K_TOUCH) {                  /* a tap on a row acts like Enter on it */
            int row = ui_tall_hit(BODY_ROW, in_ty);
            if (row < 0 || row >= rows || l.top + row >= n)
                continue;
            l.sel = l.top + row;
            k = BD_TOUCH_KEYS && (items[l.sel]->type == IT_RANGE || items[l.sel]->type == IT_CHOICE)
                  ? (in_tx < LCD_W / 2 ? K_LEFT : K_RIGHT) : K_ENTER;
        }
        it = cur = items[l.sel];
        dir = (k == K_LEFT) ? -1 : (k == K_RIGHT) ? 1 : 0;
        enter = (k == K_ENTER || k == K_OK || k == ' ');
        if (!dir && !enter)
            continue;

        old = it->val ? *it->val : 0;
        switch (it->type) {
        case IT_TOGGLE:
            *it->val = !*it->val;
            break;
        case IT_RANGE:
            if (dir)
                *it->val = (uint8_t)CLAMP(old + dir, it->min, it->max);
            break;
        case IT_CHOICE:                      /* enter steps forward like right; wraps around */
            *it->val = (uint8_t)((old + (dir ? dir : 1) + it->max) % it->max);
            break;
        case IT_ACTION:
            if (enter && it->fn) {
                it->fn();
                if (sys_pending())           /* the action asked for another app: unwind */
                    goto out;
            }
            continue;
        default:
            continue;
        }
        if (*it->val != old) {
            changed = true;
            cfg_apply();
            if (it->fn)
                it->fn();
        }
    }
out:
    if (changed) {
        cfg_save();
        changed = false;
    }
}
