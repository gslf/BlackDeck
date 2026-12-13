/* BlackDeck - notepad: quick notes kept on the internal flash (/int/notes),
 * so they survive without an SD card. Notes autosave.
 *
 * A note is a plain text file named after the moment it was created
 * (YYYYMMDD-HHMMSS.txt, or note-NNNN.txt while the clock is not set); its
 * first non-empty line is the title shown in the list. The editing itself is
 * done by the text editor in autosave mode (edit_note). */
#include <time.h>
#include "apps/apps.h"

#define NOTES_DIR       "/int/notes"
#define TITLE_LEN       64                   /* bytes of a title, with the terminator */
#define CLOCK_SET_YEAR  2024                 /* an earlier year means the clock was never set */
#define DATE_COL_W      12                   /* width of the date column: "DD/MM HH:MM" and a space */

typedef struct {
    char file[NAME_MAX_BD];                  /* file name inside NOTES_DIR */
    char title[TITLE_LEN];
    uint32_t size;
} note_t;

/* Reads the first non-empty line of the file at path into title ("" if it cannot be read). */
static void read_title(const char *path, char *title, size_t n)
{
    FILE *f = fs_open(path, "rb");
    if (!f)
        return;
    char buf[TITLE_LEN];
    size_t r = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[r] = 0;
    char *s = buf;
    while (*s == '\n' || *s == '\r' || *s == ' ')
        s++;
    s[strcspn(s, "\r\n")] = 0;
    bd_strlcpy(title, s, n);
}

/* Lists the notes, newest first. *out receives a calloc'ed array (NULL if there are none)
 * that the caller frees; returns the number of notes. */
static int load_notes(note_t **out)
{
    fs_ent_t *v;
    int count = fs_list(NOTES_DIR, &v), n = 0;
    *out = NULL;
    if (count <= 0) {
        free(v);
        return 0;
    }
    note_t *notes = calloc((size_t)count, sizeof *notes);
    if (!notes) {
        free(v);
        return 0;
    }
    for (int i = count - 1; i >= 0; i--) {        /* names are timestamps: newest first */
        if (v[i].dir)
            continue;
        char p[PATH_MAX_BD];
        fs_join(p, sizeof p, NOTES_DIR, v[i].name);
        bd_strlcpy(notes[n].file, v[i].name, sizeof notes[n].file);
        notes[n].size = v[i].size;
        read_title(p, notes[n].title, sizeof notes[n].title);
        if (!notes[n].title[0])
            strcpy(notes[n].title, "(empty)");
        n++;
    }
    free(v);
    *out = notes;
    return n;
}

/* Opens the editor on a new note. The file appears when the editor first saves it;
 * a note that was saved and then emptied is removed. */
static void new_note(void)
{
    char name[40], p[PATH_MAX_BD];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    name[0] = 0;
    if (tm.tm_year + 1900 >= CLOCK_SET_YEAR) {
        snprintf(name, sizeof name, "%04d%02d%02d-%02d%02d%02d.txt", tm.tm_year + 1900, tm.tm_mon + 1,
                 tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
        fs_join(p, sizeof p, NOTES_DIR, name);
        if (fs_stat(p, NULL, NULL))               /* two notes in the same second */
            name[0] = 0;
    }
    for (int i = 1; !name[0] && i < 10000; i++) { /* clock not set: numbered notes */
        snprintf(name, sizeof name, "note-%04d.txt", i);
        fs_join(p, sizeof p, NOTES_DIR, name);
        if (fs_stat(p, NULL, NULL))
            name[0] = 0;
    }
    if (!name[0])
        return;
    edit_note(p);
    uint32_t sz;
    if (fs_stat(p, &sz, NULL) && sz == 0)         /* nothing typed */
        fs_remove(p);
}

/* Draws the list: title on the left, creation date (from the file name) on the right. */
static void draw_list(const note_t *notes, int n, const ui_list_t *l, int rows)
{
    ui_frame("NOTES", "^:menu n:new enter:open d:del ^q:back");
    if (!n) {
        tui_text(2, BODY_ROW + 1, "No notes yet.", A_NORM);
        tui_text(2, BODY_ROW + 2, "Press n and start typing.", A_DIM);
    }
    tui_tall(BODY_ROW);
    for (int i = 0; i < rows && l->top + i < n; i++) {
        const note_t *e = &notes[l->top + i];
        bool sel = l->top + i == l->sel;
        char date[16] = "";
        if (strlen(e->file) >= 13 && e->file[8] == '-') {     /* YYYYMMDD-HHMM...: show DD/MM HH:MM */
            snprintf(date, sizeof date, "%.2s/%.2s %.2s:%.2s", e->file + 6, e->file + 4, e->file + 9,
                     e->file + 11);
        }
        tui_textn(0, BODY_ROW + i, COLS - DATE_COL_W - 1, "", sel ? A_INV : A_NORM);
        tui_textn(1, BODY_ROW + i, COLS - DATE_COL_W - 2, e->title, sel ? A_INV : A_NORM);
        tui_textn(COLS - DATE_COL_W - 1, BODY_ROW + i, DATE_COL_W, date, sel ? A_INV : A_DIM);
        tui_char(COLS - 1, BODY_ROW + i, ' ', sel ? A_INV : A_NORM);
    }
    ui_scrollbar(BODY_ROW, rows, n, l->top);
    tui_tall(-1);
}

/* The NOTES app. The outer loop reads the list again after every change. */
void app_notes(void)
{
    ui_list_t l = { 0, 0, 0 };
    if (!fs_mkdir(NOTES_DIR)) {
        ui_msg("NOTES", "Internal storage is not available.");
        return;
    }
    for (;;) {
        note_t *notes;
        int n = load_notes(&notes), rows = ui_tall_rows(BODY_ROWS);
        bool reload = false;
        l.n = n;
        while (!reload) {
            ui_list_fix(&l, rows);
            draw_list(notes, n, &l, rows);
            int k = in_get_ex(-1, IN_MIC_MENU);
            if (k == K_MENU) {
                static const char *const items[] = { "New note", "Open note", "Delete note" };
                int action = ui_menu("NOTES", items, n ? ARRAY_N(items) : 1, 0);
                if (action < 0)
                    continue;
                k = action == 0 ? 'n' : action == 1 ? K_ENTER : 'd';
            }
            if (k == K_QUIT || IS_BACK(k) || k == K_BKSP) {
                free(notes);
                return;
            }
            if (ui_list_key(&l, k, rows))
                continue;
            int open = -1;                        /* index of the note to open */
            if (k == K_TOUCH) {
                int row = ui_tall_hit(BODY_ROW, in_ty);
                if (row >= 0 && row < rows && l.top + row < n)
                    open = l.top + row;
            }
            if ((k == K_ENTER || k == K_OK) && n)
                open = l.sel;
            if (open >= 0) {
                char p[PATH_MAX_BD];
                fs_join(p, sizeof p, NOTES_DIR, notes[open].file);
                l.sel = open;
                edit_note(p);
                reload = true;
            } else if (k == 'n' || k == 'N') {
                new_note();
                l.sel = 0;
                reload = true;
            } else if ((k == 'd' || k == 'D') && n) {
                if (ui_confirm("Delete \"%.40s\"?", notes[l.sel].title)) {
                    char p[PATH_MAX_BD];
                    fs_join(p, sizeof p, NOTES_DIR, notes[l.sel].file);
                    if (!fs_remove(p))
                        ui_toast("delete failed");
                    reload = true;
                }
            }
        }
        free(notes);
        if (sys_pending())
            return;
    }
}
