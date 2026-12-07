/* BlackDeck - map engine internals, shared by the files of src/apps/map.
 *
 *   map_view.c    centre, zoom, projection and the geographic helpers
 *   map_draw.c    clipped drawing primitives, label placement, map_base(), map_frame()
 *   map_builtin.c the world map built into the firmware (data in mapdata.c)
 *   map_pack.c    map packs on the SD card: the pack list and the tile cache
 *   map_tile.c    drawing the records of a tile, choosing the level to draw
 *   map_track.c   GPX track recorder
 *   map_marks.c   the user's marks
 *   map.c         the MAP app
 *
 * The public API (used by the MESH app too) is in map.h. */
#ifndef BD_MAP_I_H
#define BD_MAP_I_H
#include <math.h>
#include "apps/apps.h"
#include "hal/hal.h"
#include "apps/map/map.h"
#include "mesh/mesh.h"
#include "core/sys_i.h"

#define DEG2RAD     0.017453292f             /* pi / 180 */
#define KM_PER_DEG  111.32f                  /* kilometres in one degree of latitude */
#define LAT_LIMIT   85.0                     /* the centre of the view stays within +-85 degrees */

/* ------------------------------------------------------------ view (map_view.c)
 * The current frame, as set by map_set(). A point is projected with
 *   x = centre x + (lon - map_clon) * map_ppd * map_kx,  y = centre y - (lat - map_clat) * map_ppd */
extern double map_clat, map_clon;            /* centre, degrees */
extern float  map_ppd;                       /* pixels per degree of latitude */
extern float  map_kx;                        /* x squeeze: cos(latitude), 1 at the two world zooms */
extern int    map_zi;                        /* index in map_zooms[] */

/* ------------------------------------------------------- drawing (map_draw.c) */
extern bool map_dotted;                      /* while true map_line() draws dotted lines */
extern char map_source_name[24];             /* text returned by map_source() */

/* Reserves room for a label w pixels wide whose left edge is at x and whose middle line is y.
 * False if it would leave the area or touch a label already placed in this frame. */
bool map_label_place(int x, int y, int w);

/* --------------------------------------------------- built-in map (map_builtin.c) */
void map_builtin_draw(void);                 /* coastlines, borders and lakes */
void map_builtin_cities(void);               /* city dots and names */

/* -------------------------------------------------------- packs (map_pack.c) */
#define MAP_PACKS_MAX 12                     /* pack files used at the same time */
#define MAP_CACHE_N   20                     /* tiles kept in memory */

/* one .bdm file of /sd/maps: a grid of nx * ny square tiles */
typedef struct {
    char path[72];
    char name[9];                            /* from the header, at most 8 characters */
    uint8_t level;                           /* 0 (coarse) .. 3 (streets) */
    uint16_t size;                           /* tile side in 1/64 of a degree */
    int32_t x0, y0;                          /* column and row of the first tile */
    uint16_t nx, ny;                         /* tiles per row, rows */
    FILE *f;                                 /* open while the map is in use, else NULL */
} map_pack_t;

/* one slot of the tile cache */
typedef struct {
    uint8_t *data;                           /* the records as they are in the file; NULL: empty tile */
    uint32_t len;                            /* bytes in data */
    uint32_t stamp;                          /* last use, for least-recently-used recycling */
    int32_t col, row;
    int8_t pack;                             /* index in map_packs[] */
    bool used;
} map_tile_t;

extern map_pack_t map_packs[MAP_PACKS_MAX];
extern int map_n_packs;                      /* -1: /sd/maps not scanned yet */

/* The tile at (col, row) of pack pi, from the cache or from the card.
 * NULL if the pack has nothing there (or the cache is full of tiles of this frame). */
map_tile_t *map_tile_get(int pi, int32_t col, int32_t row);
/* Starts a frame: tiles fetched from now on are not recycled until the next call. */
void map_cache_frame(void);

/* --------------------------------------------------------- tiles (map_tile.c) */
/* Draws the view from the packs, or with probe only loads the tiles it needs.
 * Returns 0 nothing there, 1 partly covered, 2 fully covered. */
int  map_packs_draw(bool probe);
void map_names_reset(void);                  /* forget the street names written in the last frame */

/* -------------------------------------------------------- track (map_track.c) */
bool map_track_start(void);                  /* new GPX file in HOME/tracks; false if it cannot be made */
void map_track_stop(void);                   /* close the GPX file */
void map_track_draw(void);                   /* the recorded line, on the current view */
int  map_track_points(void);
float map_track_km(void);                    /* length recorded so far */
const char *map_track_path(void);            /* the GPX file being (or last) written */

/* -------------------------------------------------------- marks (map_marks.c) */
void map_marks_init(void);                   /* load the marks, once */
void map_marks_draw(int zi);                 /* flags (and names from zoom 6) on the current view */
void map_marks_add(double lat, double lon);  /* asks for a name and saves */
bool map_marks_pick(double *lat, double *lon);       /* menu of the marks; true: go to *lat, *lon */
void map_marks_delete_at(double lat, double lon);    /* asks to delete the mark next to this point */

#endif
