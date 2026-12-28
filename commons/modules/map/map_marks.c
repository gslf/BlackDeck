/* BlackDeck - map engine: marks, the places the user saved in the MAP app.
 * They live in /int/map/marks.txt, one per line as "lat,lon,name" with six
 * decimals, and are drawn on the map as small flags. */
#include "modules/map/map_i.h"

#define MARKS_MAX       24
#define MARKS_DIR       "/int/map"
#define MARKS_FILE      MARKS_DIR "/marks.txt"
#define MARKS_FILE_MAX  4096                 /* bytes read from the file at most */
#define MARK_LINE_MAX   56                   /* longest line written: two coordinates, name, separators */
#define DEFAULT_NAME    "mark"               /* for a mark saved without a name */
#define NAMES_ZOOM      6                    /* names are written from this zoom index */
#define DELETE_RADIUS_PX 12                  /* "next to the centre" when deleting */

typedef struct {
    double lat, lon;
    char name[20];
} mark_t;

static mark_t marks[MARKS_MAX];
static int n_marks = -1;                     /* -1: not loaded yet */

/* Reads the marks file. Lines that do not parse or are out of range are skipped. */
static void marks_load(void)
{
    size_t len = 0;
    n_marks = 0;
    char *text = fs_read_all(MARKS_FILE, &len, MARKS_FILE_MAX);
    char *line = text ? strtok(text, "\n") : NULL;
    for (; line && n_marks < MARKS_MAX; line = strtok(NULL, "\n")) {
        mark_t *m = &marks[n_marks];
        char name[40] = "";
        if (sscanf(line, "%lf,%lf,%39[^\r\n]", &m->lat, &m->lon, name) >= 2 && fabs(m->lat) <= 90
            && fabs(m->lon) <= 180) {
            bd_strlcpy(m->name, name[0] ? name : DEFAULT_NAME, sizeof m->name);
            n_marks++;
        }
    }
    free(text);
}

/* Writes all the marks back to the file. */
static void marks_save(void)
{
    static char buf[MARKS_MAX * MARK_LINE_MAX];
    int n = 0;
    for (int i = 0; i < n_marks; i++) {
        n += snprintf(buf + n, sizeof buf - (size_t)n, "%.6f,%.6f,%s\n", marks[i].lat, marks[i].lon,
                      marks[i].name);
    }
    fs_mkdir(MARKS_DIR);
    fs_write_all(MARKS_FILE, buf, (size_t)n);
}

/* Loads the marks the first time it is called. */
void map_marks_init(void)
{
    if (n_marks < 0)
        marks_load();
}

/* Draws every mark in view as a small flag, with its name from zoom index NAMES_ZOOM. */
void map_marks_draw(int zi)
{
    for (int i = 0; i < n_marks; i++) {
        int x, y;
        map_xy(marks[i].lat, marks[i].lon, &x, &y);
        if (x < map_x0 + 4 || x > map_x1 - 4 || y < map_y0 + 10 || y > map_y1 - 4)
            continue;
        gfx_fill(x, y - 8, 1, 9, T.hi);           /* pole */
        gfx_fill(x + 1, y - 8, 5, 4, T.hi);       /* flag */
        if (zi >= NAMES_ZOOM && x < map_x1 - 60)
            gfx_text(x + 8, y - 9, marks[i].name, T.hi, T.bg);
    }
}

/* Asks for a name and saves a new mark at this position. */
void map_marks_add(double lat, double lon)
{
    char name[20] = "";
    if (n_marks >= MARKS_MAX) {
        ui_toast("no room for more marks");
        return;
    }
    if (!ui_input("MARK THIS PLACE", name, sizeof name))
        return;
    for (char *p = name; *p; p++) {               /* these would break the file format */
        if (*p == ',' || *p == '\n')
            *p = ' ';
    }
    marks[n_marks].lat = lat;
    marks[n_marks].lon = lon;
    bd_strlcpy(marks[n_marks].name, name[0] ? name : DEFAULT_NAME, sizeof marks[0].name);
    n_marks++;
    marks_save();
}

/* Lets the user choose a mark from a menu. Returns true with its position in *lat, *lon. */
bool map_marks_pick(double *lat, double *lon)
{
    const char *items[MARKS_MAX];
    for (int i = 0; i < n_marks; i++)
        items[i] = marks[i].name;
    if (!n_marks) {
        ui_toast("no marks yet: k adds one here");
        return false;
    }
    int r = ui_menu("MARKS (enter: go, then x deletes)", items, n_marks, 0);
    if (r < 0)
        return false;
    *lat = marks[r].lat;
    *lon = marks[r].lon;
    return true;
}

/* Deletes, after asking, the first mark within DELETE_RADIUS_PX pixels of this position. */
void map_marks_delete_at(double lat, double lon)
{
    for (int i = 0; i < n_marks; i++) {
        if (map_dist(lat, lon, marks[i].lat, marks[i].lon, NULL) < map_kmpp() * DELETE_RADIUS_PX
            && ui_confirm("Delete the mark \"%s\"?", marks[i].name)) {
            memmove(&marks[i], &marks[i + 1], (size_t)(n_marks - i - 1) * sizeof marks[0]);
            n_marks--;
            marks_save();
            break;
        }
    }
}
