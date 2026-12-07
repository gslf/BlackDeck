/* BlackDeck - FILES: the file explorer. Browses the virtual tree whose root
 * holds the mounted volumes (/sd, /int). Enter opens, backspace goes up, a
 * letter jumps to the next entry starting with it, space opens the action
 * menu (rename, copy/cut/paste, delete, new folder or file, install a .bda
 * app, storage info, remount the card).
 *
 * The root itself is read-only: its entries are the volumes, shown with their
 * free space, and nothing can be created, renamed or deleted there. */
#include <ctype.h>
#include "apps/apps.h"
#include "hal/hal.h"

#define TEXT_MAX_BYTES  (512u * 1024u)       /* largest file offered to the text editor */
#define SIZE_COL        7                    /* width of the size column, in characters */
#define SIZE_COL_ROOT   13                   /* same at the root, where it reads "1.2G free" */

static char cwd[PATH_MAX_BD] = "/";          /* folder being shown; kept between visits */
static char clip[PATH_MAX_BD];               /* copy/cut source, "" = nothing */
static bool clip_cut;                        /* the clipboard entry is to be moved, not copied */

/* Writes a byte count in short form: 950B, 12K, 3.4M, 1.2G. */
static void human(uint64_t b, char *out, size_t n)
{
    if (b < 1024)
        snprintf(out, n, "%uB", (unsigned)b);
    else if (b < 1024ull * 1024)
        snprintf(out, n, "%uK", (unsigned)((b + 512) / 1024));
    else if (b < 1024ull * 1024 * 1024)
        snprintf(out, n, "%u.%uM", (unsigned)(b >> 20), (unsigned)((b & 0xFFFFF) * 10 >> 20));
    else
        snprintf(out, n, "%u.%uG", (unsigned)(b >> 30), (unsigned)((b & 0x3FFFFFFF) * 10 >> 30));
}

/* True when the current folder is the root (the list of volumes). */
static bool at_root(void)
{
    return !strcmp(cwd, "/");
}

/* True if s can be used as a file or folder name on every volume (FAT rules included). */
static bool valid_name(const char *s)
{
    if (!*s || !strcmp(s, ".") || strstr(s, "..") || strlen(s) >= NAME_MAX_BD)
        return false;
    for (; *s; s++) {
        if (strchr("/\\:*?\"<>|", *s))
            return false;
    }
    return true;
}

/* Builds in out (n bytes) the path of `name` inside the current folder.
 * Returns false, with a toast, if it would be too long. */
static bool child(char *out, size_t n, const char *name)
{
    if (strlen(cwd) + strlen(name) + 2 > MIN(n, (size_t)PATH_MAX_BD)) {
        ui_toast("path too long");
        return false;
    }
    fs_join(out, n, cwd, name);
    return true;
}

/* Shows total and free space of the two volumes. */
static void storage_info(void)
{
    char msg[200] = "", total[12], avail[12];
    static const char *const mounts[] = { "/sd", "/int" };
    for (int i = 0; i < 2; i++) {
        uint64_t tot, fr;
        size_t l = strlen(msg);
        if (hal_fs_usage(mounts[i], &tot, &fr)) {
            human(tot, total, sizeof total);
            human(fr, avail, sizeof avail);
            snprintf(msg + l, sizeof msg - l, "%-5s %s total, %s free\n", mounts[i], total, avail);
        } else {
            snprintf(msg + l, sizeof msg - l, "%-5s not mounted\n", mounts[i]);
        }
    }
    ui_msg("STORAGE", "%s", msg);
}

/* Pastes the clipboard entry into the current folder: a move for "cut" (a rename when source
 * and destination are on the same volume, copy + delete otherwise), a copy for "copy".
 * Folders can be moved inside a volume but not copied. */
static void paste(void)
{
    char dst[PATH_MAX_BD];
    bool dir = false;
    if (!clip[0] || at_root())
        return;
    if (!fs_stat(clip, NULL, &dir)) {
        ui_toast("source is gone");
        clip[0] = 0;
        return;
    }
    if (!child(dst, sizeof dst, fs_base(clip)))
        return;
    if (!strcmp(dst, clip)) {
        ui_toast("same folder");
        return;
    }
    size_t clip_len = strlen(clip);
    if (dir && !strncmp(dst, clip, clip_len) && dst[clip_len] == '/') {
        ui_toast("cannot paste into itself");
        return;
    }
    if (fs_stat(dst, NULL, NULL)) {
        if (!ui_confirm("%s already exists here. Replace it?", fs_base(dst)))
            return;
        if (!fs_remove(dst)) {
            ui_toast("cannot replace");
            return;
        }
    }
    bool ok;
    if (clip_cut && fs_rename(clip, dst)) {       /* same volume: instant */
        ok = true;
    } else if (dir) {
        ui_msg("FILES", "Folders can only be moved inside the same volume.");
        return;
    } else {
        ui_busy("copying...");
        ok = fs_copy(clip, dst);
        if (ok && clip_cut)
            fs_remove(clip);
    }
    if (ok) {
        ui_toast(clip_cut ? "moved" : "copied");
        if (clip_cut)
            clip[0] = 0;
    } else {
        ui_msg("FILES", "Copy failed (disk full?).");
    }
}

/* Copies a .bda program into HOME/apps, where the launcher and APPS look for them. */
static void install_app(const char *src)
{
    char dir[32], dst[PATH_MAX_BD];
    snprintf(dir, sizeof dir, "%s/apps", fs_home());
    if (!fs_mkdir(dir)) {
        ui_msg("INSTALL", "Cannot create %s", dir);
        return;
    }
    fs_join(dst, sizeof dst, dir, fs_base(src));
    if (!strcmp(dst, src)) {
        ui_toast("already installed");
        return;
    }
    if (fs_stat(dst, NULL, NULL) && !ui_confirm("%s is already installed. Replace?", fs_base(src)))
        return;
    if (fs_copy(src, dst))
        ui_msg("INSTALL", "%s installed.\nIt is now listed in the launcher and in APPS.", fs_base(src));
    else
        ui_msg("INSTALL", "Install failed.");
}

/* Opens a file with the viewer for its type; unknown types can be opened as text if small. */
static void open_entry(const char *path, const fs_ent_t *e)
{
    if (open_path(path))
        return;
    if (e->size > TEXT_MAX_BYTES) {
        ui_msg("FILES", "No viewer for this file type.");
        return;
    }
    if (ui_confirm("Unknown file type. Open as text?"))
        edit_file(path);
}

/* the entries of the action menu, in display order */
enum {
    M_OPEN, M_TEXT, M_INSTALL, M_RENAME, M_COPY, M_CUT, M_PASTE, M_DELETE, M_NEWDIR, M_NEWFILE, M_INFO,
    M_STORAGE, M_REMOUNT, M_COUNT
};

/* "Rename": asks for the new name of entry e, whose path is p. */
static bool action_rename(const fs_ent_t *e, const char *p)
{
    char name[NAME_MAX_BD] = "", new_path[PATH_MAX_BD];
    bd_strlcpy(name, e->name, sizeof name);
    if (!ui_input("RENAME", name, sizeof name) || !strcmp(name, e->name))
        return false;
    if (!valid_name(name)) {
        ui_toast("invalid name");
        return false;
    }
    if (!child(new_path, sizeof new_path, name))
        return false;
    if (fs_stat(new_path, NULL, NULL) || !fs_rename(p, new_path))
        ui_toast("rename failed");
    return true;
}

/* "New folder" / "New text file": asks for a name and creates it in the current folder.
 * A new file gets the .txt extension if none was typed, and is opened in the editor. */
static bool action_new(bool isdir)
{
    char p[PATH_MAX_BD] = "", name[NAME_MAX_BD] = "";
    if (!ui_input(isdir ? "NEW FOLDER" : "NEW FILE", name, 48) || !name[0])
        return false;
    if (!valid_name(name)) {
        ui_toast("invalid name");
        return false;
    }
    if (!isdir && !*fs_ext(name))
        strcat(name, ".txt");
    if (!child(p, sizeof p, name))
        return false;
    if (fs_stat(p, NULL, NULL)) {
        ui_toast("already exists");
        return false;
    }
    if (isdir) {
        if (!fs_mkdir(p))
            ui_toast("cannot create folder");
    } else if (fs_write_all(p, "", 0)) {
        edit_file(p);
    } else {
        ui_toast("cannot create file");
    }
    return true;
}

/* The action menu for entry e (NULL in an empty folder): only the actions that make sense
 * are listed. Returns true when the listing must be reloaded. */
static bool action_menu(const fs_ent_t *e)
{
    static const char *const names[M_COUNT] = {
        "Open", "Open as text", "Install app", "Rename", "Copy", "Cut", "Paste here", "Delete", "New folder",
        "New text file", "Info", "Storage", "Remount SD card"
    };
    const char *items[M_COUNT];
    int ids[M_COUNT], n = 0;
    bool root = at_root();
#define ADD(id, cond)               \
    if (cond) {                     \
        items[n] = names[id];       \
        ids[n++] = id;              \
    }
    ADD(M_OPEN, e != NULL)
    ADD(M_TEXT, e && !e->dir && !root)
    ADD(M_INSTALL, e && !e->dir && !strcmp(fs_ext(e->name), "bda"))
    ADD(M_RENAME, e && !root)
    ADD(M_COPY, e && !root)
    ADD(M_CUT, e && !root)
    ADD(M_PASTE, clip[0] && !root)
    ADD(M_DELETE, e && !root)
    ADD(M_NEWDIR, !root)
    ADD(M_NEWFILE, !root)
    ADD(M_INFO, e && !root)
    ADD(M_STORAGE, true)
    ADD(M_REMOUNT, true)
#undef ADD
    int r = ui_menu(e ? e->name : "FILES", items, n, 0);
    if (r < 0)
        return false;
    char p[PATH_MAX_BD] = "";                     /* path of the entry */
    if (e && !child(p, sizeof p, e->name))
        return false;
    switch (ids[r]) {
    case M_OPEN:
        if (e->dir) {
            bd_strlcpy(cwd, p, sizeof cwd);
            return true;
        }
        open_entry(p, e);
        return true;
    case M_TEXT:
        if (e->size > TEXT_MAX_BYTES)
            ui_msg("FILES", "Too large for the editor.");
        else
            edit_file(p);
        return true;
    case M_INSTALL:
        install_app(p);
        return false;
    case M_RENAME:
        return action_rename(e, p);
    case M_COPY:
    case M_CUT:
        bd_strlcpy(clip, p, sizeof clip);
        clip_cut = ids[r] == M_CUT;
        ui_toast("%s: go to a folder, space, Paste", clip_cut ? "cut" : "copied");
        return false;
    case M_PASTE:
        paste();
        return true;
    case M_DELETE:
        if (!ui_confirm(e->dir ? "Delete folder %s and everything in it?" : "Delete %s?", e->name))
            return false;
        if (e->dir)
            ui_busy("deleting...");
        if (!fs_remove(p))
            ui_toast("delete failed");
        if (!strcmp(clip, p))
            clip[0] = 0;
        return true;
    case M_NEWDIR:
    case M_NEWFILE:
        return action_new(ids[r] == M_NEWDIR);
    case M_INFO: {
        char sz[12];
        human(e->size, sz, sizeof sz);
        if (e->dir)
            ui_msg("INFO", "%s\nfolder", p);
        else
            ui_msg("INFO", "%s\n%s (%u bytes)", p, sz, (unsigned)e->size);
        return false;
    }
    case M_STORAGE:
        storage_info();
        return false;
    case M_REMOUNT:
        ui_busy("mounting SD...");
        ui_toast(hal_sd_mount() ? "SD card mounted" : "no SD card");
        if (!strncmp(cwd, "/sd", 3))              /* the folder we were in may not exist on the new card */
            strcpy(cwd, "/");
        return true;
    }
    return false;
}

/* Draws the frame and the visible part of the listing: name on the left (folders with a
 * trailing slash), size on the right; at the root the free space of each volume instead. */
static void draw_listing(const fs_ent_t *v, int n, const ui_list_t *l, int rows)
{
    ui_frame(cwd, "enter:open bksp:up space:menu a-z:jump ^q:back");
    if (!n)
        tui_text(2, BODY_ROW + 1, at_root() ? "no storage mounted" : "(empty folder)", A_DIM);
    tui_tall(BODY_ROW);
    for (int i = 0; i < rows && l->top + i < n; i++) {
        const fs_ent_t *e = &v[l->top + i];
        bool sel = l->top + i == l->sel;
        char sz[12] = "", nm[NAME_MAX_BD + 2];
        if (e->dir) {
            snprintf(nm, sizeof nm, "%s/", e->name);
            if (!at_root())
                strcpy(sz, "dir");
        } else {
            bd_strlcpy(nm, e->name, sizeof nm);
            human(e->size, sz, sizeof sz);
        }
        if (at_root()) {
            uint64_t tot, fr;
            char mount[NAME_MAX_BD + 2];
            snprintf(mount, sizeof mount, "/%s", e->name);
            if (hal_fs_usage(mount, &tot, &fr)) {
                human(fr, sz, sizeof sz - 5);     /* leave room for " free" */
                strcat(sz, " free");
            }
        }
        int size_w = at_root() ? SIZE_COL_ROOT : SIZE_COL;
        tui_char(0, BODY_ROW + i, ' ', sel ? A_INV : A_NORM);
        tui_textn(1, BODY_ROW + i, COLS - size_w - 2, nm, sel ? A_INV : e->dir ? A_HI : A_NORM);
        char pad[16];
        snprintf(pad, sizeof pad, "%*s", size_w, sz);     /* right aligned */
        tui_textn(COLS - size_w - 1, BODY_ROW + i, size_w, pad, sel ? A_INV : A_DIM);
        tui_char(COLS - 1, BODY_ROW + i, ' ', sel ? A_INV : A_NORM);
    }
    ui_scrollbar(BODY_ROW, rows, n, l->top);
    tui_tall(-1);
}

/* The FILES app. The outer loop reads the current folder, the inner one shows it until
 * something changes it (another folder, a file operation). */
void app_files(void)
{
    char came_from[NAME_MAX_BD] = "";             /* folder we just left: select it in its parent */
    ui_list_t l = { 0, 0, 0 };
    for (;;) {
        fs_ent_t *v = NULL;
        int n = fs_list(cwd, &v);
        if (n < 0) {                              /* folder vanished (card pulled?) */
            free(v);
            if (at_root()) {
                ui_msg("FILES", "No storage available.");
                return;
            }
            strcpy(cwd, "/");
            continue;
        }
        l.n = n;
        if (came_from[0]) {
            for (int i = 0; i < n; i++) {
                if (!strcmp(v[i].name, came_from))
                    l.sel = i;
            }
            came_from[0] = 0;
        }
        bool reload = false;
        while (!reload) {
            int rows = ui_tall_rows(BODY_ROWS);
            ui_list_fix(&l, rows);
            draw_listing(v, n, &l, rows);

            int k = in_get(-1);
            if (k == K_QUIT || IS_BACK(k)) {
                free(v);
                return;
            }
            if (ui_list_key(&l, k, rows))
                continue;
            if (k == K_TOUCH) {
                int row = ui_tall_hit(BODY_ROW, in_ty);
                if (row < 0 || row >= rows || l.top + row >= n)
                    continue;
                if (l.sel != l.top + row) {
                    l.sel = l.top + row;
                    continue;
                }
                k = K_ENTER;                      /* second tap on the same row opens it */
            }
            if (k == K_BKSP) {                    /* up one folder; from the root, leave */
                if (at_root()) {
                    free(v);
                    return;
                }
                char *s = strrchr(cwd, '/');
                bd_strlcpy(came_from, s + 1, sizeof came_from);
                if (s == cwd)
                    cwd[1] = 0;
                else
                    *s = 0;
                l.sel = l.top = 0;
                reload = true;
            } else if ((k == K_ENTER || k == K_OK) && n) {
                char p[PATH_MAX_BD];
                fs_ent_t *e = &v[l.sel];
                if (!child(p, sizeof p, e->name))
                    continue;
                if (e->dir) {
                    bd_strlcpy(cwd, p, sizeof cwd);
                    l.sel = l.top = 0;
                } else {
                    open_entry(p, e);
                }
                reload = true;
            } else if (k == ' ') {
                char before[PATH_MAX_BD];
                bd_strlcpy(before, cwd, sizeof before);
                reload = action_menu(n ? &v[l.sel] : NULL);
                if (strcmp(before, cwd))
                    l.sel = l.top = 0;
            } else if (k > 0x20 && k < 0x7F) {    /* jump to the next entry starting with this letter */
                for (int i = 1; i <= n; i++) {
                    int idx = (l.sel + i) % n;
                    if (tolower((unsigned char)v[idx].name[0]) == tolower(k)) {
                        l.sel = idx;
                        break;
                    }
                }
            }
        }
        free(v);
        if (sys_pending())
            return;
    }
}
