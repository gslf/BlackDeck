/* BlackDeck - the launcher: the home screen.
 *
 * Lists the built-in apps (the apps[] table in the flavour registry) followed by the
 * script apps installed as *.bda files in /sd/apps and /int/apps. Typing
 * filters the list; enter, the trackball or a tap starts the selected entry.
 * bd_main() shows it whenever no other app has been requested. */
#include <ctype.h>
#include "core/bd.h"
#if BD_TOUCH_KEYS
#include "app/softkeys.h"
#endif

#define MAX_ENT        48                    /* most entries listed (built-in + scripts) */
#define SCRIPT_NAME_MAX 40                   /* longer script file names are ignored */

/* Screen layout, in grid cells */
#define LIST_ROW       (BODY_ROW + 1)        /* first row of the list */
#define LIST_ROWS      ui_tall_rows(BODY_ROWS - 3)   /* tall rows of the list */
#define NAME_COL       3
#include "app/launcher.h"

/* One line of the launcher. */
typedef struct {
    char name[28];                           /* shown, and matched against the filter */
    const char *desc;
    int app;                                 /* index into apps[], or -1 for a script */
    char path[80];                           /* script file (scripts only) */
} lent_t;

/* Does `name` match the filter `flt`, ignoring case? With `prefix` the name
 * must start with the filter, otherwise the filter may appear anywhere in it.
 * An empty filter matches everything. */
static bool match(const char *name, const char *flt, bool prefix)
{
    size_t n = strlen(flt);
    if (!n)
        return true;
    for (const char *p = name; *p; p++) {
        size_t i = 0;
        while (i < n && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)flt[i]))
            i++;
        if (i == n)
            return true;
        if (prefix)
            break;
    }
    return false;
}

/* Append the installed script apps to e[], which already holds n entries.
 * Returns the new number of entries. */
static int scan_apps(lent_t *e, int n)
{
    static const char *const dirs[] = { "/sd/apps", "/int/apps" };
    for (int d = 0; d < 2; d++) {
        fs_ent_t *v;
        int c = fs_list(dirs[d], &v);
        for (int i = 0; i < c && n < MAX_ENT; i++) {
            if (v[i].dir || strcmp(fs_ext(v[i].name), "bda") || strlen(v[i].name) > SCRIPT_NAME_MAX)
                continue;
            /* display name: the file name without extension, in capitals */
            bd_strlcpy(e[n].name, v[i].name, sizeof e[n].name);
            char *dot = strrchr(e[n].name, '.');
            if (dot)
                *dot = 0;
            for (char *p = e[n].name; *p; p++)
                *p = (char)toupper((unsigned char)*p);
            e[n].desc = d ? "app \xE2\x80\xA2 int" : "app \xE2\x80\xA2 sd";   /* \xE2\x80\xA2 = bullet */
            e[n].app = -1;
            fs_join(e[n].path, sizeof e[n].path, dirs[d], v[i].name);
            n++;
        }
        free(v);
    }
    return n;
}

/* The home screen. Returns when a built-in app has been chosen (after asking
 * for it with sys_goto()) or when a global shortcut requested a switch;
 * scripts are run from here and come back to the list. */
void app_launcher(void)
{
    static lent_t ent[MAX_ENT];
    int vis[MAX_ENT], nvis, n = 0;            /* vis[]: indexes of the entries that pass the filter */
    char flt[20] = "";                        /* what the user has typed so far */
    ui_list_t l = { 0, 0, 0 };

    for (int i = 0; i < n_apps; i++) {
        bd_strlcpy(ent[n].name, apps[i].name, sizeof ent[n].name);
        ent[n].desc = apps[i].desc;
        ent[n].app = i;
        n++;
    }
    n = scan_apps(ent, n);
    int prev_sel = -1, prev_top = -1;

    for (;;) {
        /* Filter: if any name starts with the typed text, show only those;
         * otherwise fall back to names that contain it. */
        bool any_prefix = false;
        nvis = 0;
        for (int i = 0; i < n; i++) {
            if (match(ent[i].name, flt, true))
                any_prefix = true;
        }
        for (int i = 0; i < n; i++) {
            if (match(ent[i].name, flt, any_prefix))
                vis[nvis++] = i;
        }

        int rows = LIST_ROWS;
        l.n = nvis;
        ui_list_fix(&l, rows);
        bool moved = prev_top == l.top && prev_sel >= 0;
        if (!moved)
            ui_frame(LAUNCHER_TITLE, LAUNCHER_KEYS);
        tui_tall(LIST_ROW);
        for (int i = 0; i < rows && l.top + i < nvis; i++) {
            if (moved && l.top + i != prev_sel && l.top + i != l.sel)
                continue;
            lent_t *e = &ent[vis[l.top + i]];
            bool sel = l.top + i == l.sel;
            int r = LIST_ROW + i;
            char key = e->app >= 0 ? cfg.act_key[apps[e->app].act] : 0;   /* its global shortcut, if any */
            if (sel || moved)
                gfx_fill(0, LIST_ROW * FH + i * tui_tall_h(), LCD_W, tui_tall_h(), sel ? T.fg : T.bg);                         /* selection bar */
            tui_char(1, r, sel ? CH_TRI_R : ' ', sel ? A_INV : A_NORM);
            tui_textn(NAME_COL, r, NAME_W, e->name, sel ? A_INV : A_HI);
            tui_textn(DESC_COL, r, COLS - DESC_COL - SHORTCUT_W, e->desc, sel ? A_INV : A_DIM);
            if (key)
                launcher_shortcut(r, toupper((unsigned char)key), sel);
        }
        ui_scrollbar(LIST_ROW, rows, nvis, l.top);
        if (!nvis)
            tui_text(NAME_COL, LIST_ROW, "no match", A_DIM);
        tui_tall(-1);

        /* prompt line with the filter and a block cursor */
        int pr = ROWS - 2;
        tui_text(1, pr, ">", A_HI);
        tui_text(3, pr, flt, A_NORM);
        tui_char(3 + (int)strlen(flt), pr, ' ', A_HINV);

        int k = in_get_ex(-1, IN_HOME);
        if (k == K_QUIT)
            return;
        prev_sel = l.sel;
        prev_top = l.top;
        if (ui_list_key(&l, k, rows))
            continue;
        prev_sel = -1;
        int pick = -1;                        /* entry to start, as an index into ent[] */
        if ((k == K_ENTER || k == K_OK) && nvis) {
            pick = vis[l.sel];
        } else if (k == K_TOUCH) {
            int row = ui_tall_hit(LIST_ROW, in_ty);
            if (row >= 0 && row < rows && l.top + row < nvis)
                pick = vis[l.top + row];
        } else if (k == K_BKSP) {
            size_t fl = strlen(flt);
            if (fl)
                flt[fl - 1] = 0;
            l.sel = 0;
        } else if (k == K_ESC) {
            flt[0] = 0;
            l.sel = 0;
        } else if (k > 0x20 && k < 0x7F && strlen(flt) < sizeof flt - 1) {   /* printable, not a space */
            size_t fl = strlen(flt);
            flt[fl] = (char)k;
            flt[fl + 1] = 0;
            l.sel = 0;
        }
        if (pick >= 0) {
            if (ent[pick].app >= 0) {
                sys_goto(apps[ent[pick].app].act);
                return;
            }
#if BD_TOUCH_KEYS
            softkeys_close();
#endif
            script_run(ent[pick].path);
            flt[0] = 0;
        }
    }
}
