/* BlackDeck - APPS: manager for installable script apps (.bda files in
 * /sd/apps and /int/apps, see docs/APPS.md). Run, inspect, edit, copy,
 * delete, or start a new one from a template. */
#include <ctype.h>
#include "modules/ui.h"
#include "core/bd.h"
#include "vm/script.h"

#define MAX_APPS        64                   /* apps listed at most */
#define NAME_LEN_MAX    60                   /* longest file name accepted (it must fit bda_t.path) */
#define TEMPLATE_MAX    512                  /* room for the source of a new app */

/* one installed app */
typedef struct {
    char path[96];
    script_meta_t m;                         /* m.name falls back to the file name */
    uint32_t size;                           /* of the file, bytes */
    uint8_t internal;                        /* index in dirs[]: 0 = SD card, 1 = internal flash */
} bda_t;

static const char *const dirs[] = { "/sd/apps", "/int/apps" };

/* what can be done with an app: the order is that of the "m" menu */
enum { DO_NONE = -1, DO_RUN, DO_INFO, DO_EDIT, DO_COPY, DO_DELETE, DO_NEW, DO_HELP };

/* Fills apps[] (MAX_APPS entries) with the .bda files of both folders, reading the
 * "# name:" style header of each. Returns how many were found. */
static int scan(bda_t *apps)
{
    int n = 0;
    for (int d = 0; d < 2; d++) {
        fs_ent_t *v = NULL;
        int count = fs_list(dirs[d], &v);
        for (int i = 0; i < count && n < MAX_APPS; i++) {
            if (v[i].dir || strcmp(fs_ext(v[i].name), "bda") || strlen(v[i].name) > NAME_LEN_MAX)
                continue;
            fs_join(apps[n].path, sizeof apps[n].path, dirs[d], v[i].name);
            apps[n].size = v[i].size;
            apps[n].internal = (uint8_t)d;
            script_meta_load(apps[n].path, &apps[n].m);
            if (!apps[n].m.name[0]) {             /* no name in the file: the file name without extension */
                bd_strlcpy(apps[n].m.name, v[i].name, sizeof apps[n].m.name);
                char *dot = strrchr(apps[n].m.name, '.');
                if (dot && dot != apps[n].m.name)
                    *dot = 0;
            }
            n++;
        }
        if (count >= 0)
            free(v);
    }
    return n;
}

/* The "how to install" page. */
static void help(void)
{
    ui_msg("INSTALL AN APP",
           "An app is one text file ending in .bda\n"
           "\n"
           "1. Copy it to the apps folder of the SD card (/sd/apps), or\n"
           "2. open any .bda in FILES and choose Install app, or\n"
           "3. press n here and write one on the device.\n"
           "\n"
           "Installed apps are also in the home screen: type the name, then enter.\n"
           "While an app runs, ^q stops it.\n"
           "Language guide: docs/APPS.md");
}

/* Shows the header fields and the file of an app. */
static void info(const bda_t *a)
{
    ui_msg("APP INFO", "Name: %s\nAbout: %s\nAuthor: %s\nVersion: %s\nFile: %s\nSize: %u bytes",
           a->m.name, a->m.desc[0] ? a->m.desc : "-", a->m.author[0] ? a->m.author : "-",
           a->m.version[0] ? a->m.version : "-", a->path, (unsigned)a->size);
}

/* Asks for a name, writes a small template app to HOME/apps and opens it in the editor.
 * The file name is the name in lower case, with spaces as underscores and other signs dropped. */
static void new_app(void)
{
    char name[24] = "", file[32], dir[32], path[96], *src;
    if (!ui_input("NEW APP NAME", name, sizeof name) || !name[0])
        return;
    int n = 0;
    for (const char *p = name; *p; p++) {
        int ch = tolower((unsigned char)*p);
        if (isalnum(ch) || ch == '-' || ch == '_')
            file[n++] = (char)ch;
        else if (ch == ' ' && n)
            file[n++] = '_';
    }
    file[n] = 0;
    if (!n) {
        ui_msg("NEW APP", "Use letters or digits in the name.");
        return;
    }
    strcat(file, ".bda");
    snprintf(dir, sizeof dir, "%s/apps", fs_home());
    fs_mkdir(dir);
    fs_join(path, sizeof path, dir, file);
    if (fs_stat(path, NULL, NULL)) {
        ui_msg("NEW APP", "%s already exists.", path);
        return;
    }
    src = malloc(TEMPLATE_MAX);
    if (!src)
        return;
    int len = snprintf(src, TEMPLATE_MAX,
        "# name: %s\n"
        "# desc: My new app\n"
        "# author: me\n"
        "# version: 0.1\n"
        "\n"
        "cls()\n"
        "print(\"Hello from %s!\")\n"
        "name = input(\"Your name? \")\n"
        "color(2)\n"
        "print(\"Nice to meet you, \", name)\n"
        "color(0)\n"
        "print(\"Press a key\")\n"
        "key()\n", name, name);
    bool ok = fs_write_all(path, src, (size_t)len);
    free(src);
    if (!ok) {
        ui_msg("NEW APP", "Cannot write %s", path);
        return;
    }
    edit_file(path);
}

/* Copies an app to the other storage (SD card <-> internal flash). */
static void copy_app(const bda_t *a)
{
    char path[96];
    const char *to = dirs[!a->internal];
    fs_mkdir(to);
    fs_join(path, sizeof path, to, fs_base(a->path));
    if (fs_stat(path, NULL, NULL) && !ui_confirm("%s exists. Replace it?", path))
        return;
    if (fs_copy(a->path, path))
        ui_toast("copied to %s", to);
    else
        ui_msg("COPY", "Cannot copy to %s\n(is the storage present and not full?)", to);
}

/* Draws the list: name, description, where the app is stored; or a short guide if there is none. */
static void draw_list(int name_width, const bda_t *apps, const ui_list_t *l, int rows, int prev)
{
    if (prev < 0)
        ui_frame("APPS", l->n ? "enter:run  m:menu  n:new  ?:help  ^q:back" : "n:new app  ?:help  ^q:back");
    tui_tall(BODY_ROW);
    for (int i = 0; i < rows && l->top + i < l->n; i++) {
        if (prev >= 0 && l->top + i != prev && l->top + i != l->sel)
            continue;
        const bda_t *a = &apps[l->top + i];
        bool sel = l->top + i == l->sel;
        int r = BODY_ROW + i, name_w = name_width;
        if (sel || prev >= 0)
            tui_textn(0, r, COLS, "", sel ? A_INV : A_NORM);
        tui_char(1, r, sel ? CH_TRI_R : ' ', sel ? A_INV : A_NORM);
        tui_textn(3, r, name_w, a->m.name, sel ? A_INV : A_HI);
        tui_textn(4 + name_w, r, COLS - name_w - 10, a->m.desc, sel ? A_INV : A_DIM);
        tui_textn(COLS - 5, r, 3, a->internal ? "int" : " sd", sel ? A_INV : A_DIM);
    }
    ui_scrollbar(BODY_ROW, rows, l->n, l->top);
    tui_tall(-1);
    if (!l->n) {
        static const char *const msg[] = {
            "No apps installed yet.", "",
            "An app is a single .bda text file:",
            " \xE2\x80\xA2 copy it to /sd/apps",
            " \xE2\x80\xA2 or open it in FILES > Install",
            " \xE2\x80\xA2 or press n to write a new one", "",
            "Press ? to know more."
        };
        for (int i = 0; i < ARRAY_N(msg) && i < rows - 1; i++)
            tui_text(2, BODY_ROW + 1 + i, msg[i], i ? A_NORM : A_HI);
    }
}

/* The "m" menu. Returns the DO_* chosen, DO_NONE if it was closed. */
static int action_menu(const bda_t *apps, const ui_list_t *l)
{
    if (l->n) {
        const char *items[] = { "Run", "Info", "Edit source",
                                apps[l->sel].internal ? "Copy to SD card" : "Copy to internal", "Delete",
                                "New app...", "How to install" };
        return ui_menu(apps[l->sel].m.name, items, ARRAY_N(items), 0);
    }
    const char *items[] = { "New app...", "How to install" };
    int act = ui_menu("APPS", items, 2, 0);
    if (act >= 0)
        act += DO_NEW;
    return act;
}

/* The APPS screen. */
void scripts_run(int name_width)
{
    bda_t *apps = malloc(MAX_APPS * sizeof *apps);
    ui_list_t l = { 0, 0, 0 };
    ui_list_t before = {.sel = -1};
    bool rescan = true;
    if (!apps) {
        ui_msg("APPS", "Not enough memory");
        return;
    }
    for (;;) {
        if (rescan) {
            l.n = scan(apps);
            rescan = false;
        }
        int rows = ui_tall_rows(BODY_ROWS);
        ui_list_fix(&l, rows);
        draw_list(name_width, apps, &l, rows, ui_list_previous(before, l));
        before = l;

        int k = in_get(-1);
        if (k == K_QUIT)
            break;
        if (ui_list_key(&l, k, rows))
            continue;
        before.sel = -1;
        int act = DO_NONE;
        if (IS_BACK(k))
            break;
        if (k == K_TOUCH) {                       /* a tap runs the app on that row */
            int row = ui_tall_hit(BODY_ROW, in_ty);
            if (row >= 0 && row < rows && l.top + row < l.n) {
                l.sel = l.top + row;
                act = DO_RUN;
            }
        } else if ((k == K_ENTER || k == K_OK) && l.n) {
            act = DO_RUN;
        } else if (k == 'n') {
            act = DO_NEW;
        } else if (k == '?' || k == 'h') {
            act = DO_HELP;
        } else if (k == 'm' || ((k == K_ENTER || k == K_OK) && !l.n)) {
            act = action_menu(apps, &l);
        }
        const bda_t *a = l.n ? &apps[l.sel] : NULL;
        switch (act) {
        case DO_RUN:
            script_run(a->path);
            break;
        case DO_INFO:
            info(a);
            break;
        case DO_EDIT:
            edit_file(a->path);
            rescan = true;
            break;
        case DO_COPY:
            copy_app(a);
            rescan = true;
            break;
        case DO_DELETE:
            if (ui_confirm("Delete %s?\n%s", a->m.name, a->path)) {
                if (fs_remove(a->path))
                    ui_toast("deleted");
                else
                    ui_msg("DELETE", "Cannot delete %s", a->path);
                rescan = true;
            }
            break;
        case DO_NEW:
            new_app();
            rescan = true;
            break;
        case DO_HELP:
            help();
            break;
        }
    }
    free(apps);
}
