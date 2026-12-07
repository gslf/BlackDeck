/* BlackDeck - KEYS: the shortcut reference, with re-assignable global keys.
 *
 * One scrolling list: first a row per global action (cfg.act_key[], the
 * letter that triggers it together with the microphone key), which Enter
 * lets the user re-assign, then a fixed help text about the keys of every app. */
#include <ctype.h>
#include "apps/apps.h"

#define HELP_HEADING '\x01'                  /* first byte of a help line that is a section heading */

/* The help text, one list row per string. */
static const char *const help[] = {
    "",
    "\x01" "EVERYWHERE",
    "^ is the microphone key: hold it",
    "  and press another key",
    "  (old keyboards: hold \xE2\x80\xA2 instead)",
    "hold \xE2\x80\xA2 half a second    back",
    "^q                     back / close",
    "^space                 GO menu, then letter",
    "^Shift+letter          jump straight there",
    "roll \xE2\x80\xA2                  move, \xE2\x80\xA2 click: select",
    "",
    "\x01" "EDITOR / NOTES",
    "\xE2\x80\xA2 click                 menu",
    "^s save   ^w save as",
    "^f find   ^n find next",
    "^t top    ^b bottom",
    "^u/d page up/down",
    "^k delete line  ^i info",
    "",
    "\x01" "FILES",
    "enter open   bksp parent folder",
    "space actions   a-z jump to name",
    "",
    "\x01" "IMAGES",
    "+ - zoom   roll pan / next image",
    "n p next/previous   i info bar",
    "",
    "\x01" "VIDEO",
    "space pause   left/right seek 5 s",
    "i info bar",
    "",
    "\x01" "APPS (.bda programs)",
    "^q stop a running program",
};

/* Draw list entry idx on screen row r: an action with its key for the first
 * N_ACT entries, a line of the help text for the rest. */
static void keys_draw_row(int idx, int r, bool sel)
{
    if (idx < N_ACT) {
        char key[24];

        if (cfg.act_key[idx])
            snprintf(key, sizeof key, "^%c", toupper((unsigned char)cfg.act_key[idx]));
        else
            snprintf(key, sizeof key, "none");
        tui_textn(0, r, COLS, "", sel ? A_INV : A_NORM);
        tui_textn(1, r, 8, key, sel ? A_INV : A_HI);
        tui_textn(10, r, COLS - 11, act_names[idx], sel ? A_INV : A_NORM);
    } else {
        const char *s = help[idx - N_ACT];
        bool heading = s[0] == HELP_HEADING;

        tui_textn(0, r, COLS, "", sel ? A_DINV : A_NORM);
        tui_textn(1, r, COLS - 2, heading ? s + 1 : s, sel ? A_DINV : heading ? A_HI : A_DIM);
    }
}

/* Ask for the new key of action `act` and store it in cfg.act_key[].
 * A letter assigns it (if another action had that letter, that one takes this
 * action's old letter); backspace removes the shortcut; anything else leaves
 * it alone. Returns the key that was pressed; *changed is set when cfg was
 * modified. */
static int keys_assign(int act, bool *changed)
{
    char msg[64];
    int c;

    snprintf(msg, sizeof msg, "press a letter for \"%s\"", act_names[act]);
    ui_frame("KEYS", msg);
    c = in_get(-1);
    if (c == K_QUIT)
        return c;
    if (c == K_BKSP) {
        cfg.act_key[act] = 0;
        *changed = true;
        return c;
    }
    if (c < 0x100 && isalpha(c)) {
        c = tolower(c);
        for (int i = 0; i < N_ACT; i++) {    /* swap with whoever had it */
            if (i != act && cfg.act_key[i] == c)
                cfg.act_key[i] = cfg.act_key[act];
        }
        cfg.act_key[act] = (char)c;
        *changed = true;
    }
    return c;
}

/* The KEYS app: show the list until the user goes back, then save the
 * shortcuts if any was changed. */
void app_keys(void)
{
    int n = N_ACT + ARRAY_N(help);
    ui_list_t l = { n, 0, 0 };
    bool changed = false;

    for (;;) {
        int rows = ui_tall_rows(BODY_ROWS);
        int k;

        ui_list_fix(&l, rows);
        ui_frame("KEYS", "enter:change key  ^q:back");
        tui_tall(BODY_ROW);
        for (int i = 0; i < rows && l.top + i < n; i++)
            keys_draw_row(l.top + i, BODY_ROW + i, l.top + i == l.sel);
        ui_scrollbar(BODY_ROW, rows, n, l.top);
        tui_tall(-1);

        k = in_get(-1);
        if (k == K_QUIT || IS_BACK(k) || k == K_BKSP)
            break;
        if (ui_list_key(&l, k, rows))
            continue;
        if ((k == K_ENTER || k == K_OK) && l.sel < N_ACT) {
            if (keys_assign(l.sel, &changed) == K_QUIT)
                break;
        }
    }
    if (changed)
        cfg_save();
}
