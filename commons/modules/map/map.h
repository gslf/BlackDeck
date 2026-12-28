/* BlackDeck - map engine shared by MAP and MESH: a vector map drawn from the
 * packs on the SD card (docs/MAPS.md) or, where there is none, from the small
 * world map built into the firmware.
 *
 * A frame is drawn in three steps:
 *     map_set(lat, lon, zoom);     centre and zoom
 *     map_base();                  the map itself
 *     ... map_xy() / map_line() / map_dot() ...   whatever the app adds on top
 *     map_frame();                 border, scale bar, north arrow, coordinates
 * The map is always north up. Zoom levels are indexes in map_zooms[]. */
#ifndef BD_MAP_H
#define BD_MAP_H
#include "core/bd.h"

/* ------------------------------------------------------------------- view */
#define MAP_ZOOMS 17
extern const float map_zooms[MAP_ZOOMS];     /* pixels per degree of latitude */
extern int map_x0, map_y0, map_x1, map_y1;   /* drawing area, set by map_set() */

void   map_set(double lat, double lon, int zi);      /* centre and zoom of the next frame */
double map_lat(void);
double map_lon(void);
float  map_kmpp(void);                       /* kilometres per pixel */
float  map_bar_km(void);                     /* length of the scale bar (and ring spacing) */

/* ---------------------------------------------------------------- drawing */
void   map_base(void);                       /* clear, graticule, map, place names */
void   map_frame(void);                      /* border, scale bar, north arrow, coordinates */
void   map_xy(double lat, double lon, int *x, int *y);
void   map_line(int xa, int ya, int xb, int yb, color_t c);   /* clipped to the area */
void   map_dot(int x, int y, color_t c);
void   map_ring(int cx, int cy, int r, color_t c);            /* dotted circle */
void   map_cross(int x, int y, color_t c);                    /* "you are here" */
color_t map_mix(color_t a, color_t b, int k);                 /* k/8 of b */

/* ------------------------------------------------------------- navigation */
void   map_pan(int key, int zi, double *lat, double *lon);    /* arrow key -> new centre */
int    map_fit(double lat, double lon, float span_deg);       /* closest zoom showing span_deg around the centre */

/* -------------------------------------------------------------- map packs */
const char *map_source(void);                /* what the last frame was drawn from */
void   map_rescan(void);                     /* look again for packs in /sd/maps */
void   map_release(void);                    /* free the tile cache, close files */

/* --------------------------------------------------- position and distance */
bool   map_gps(double *lat, double *lon);    /* current fix */
float  map_dist(double la1, double lo1, double la2, double lo2, float *bearing);   /* km, degrees */
void   map_dist_text(float km, char *buf, size_t n);

/* ------------------------------------------------------------- GPX track */
void   map_track_tick(void);                 /* called by the system: records the track in the background */
bool   map_track_on(void);

/* ----------------------------------------------------------- built-in map */
/* built-in world map (mapdata.c, made by tools/mkmap.py from Natural Earth): polylines in
 * 0.01 degree units, each a header {lon0, lat0, points, min lon, min lat, max lon, max lat}
 * followed by (points - 1) signed-byte steps {dlon, dlat} in the layer's delta stream */
typedef struct { const int16_t (*hdr)[7]; const int8_t *dl; int n; } map_layer_t;
enum { MAP_COAST_LO, MAP_COAST_HI, MAP_BORDER, MAP_LAKE, MAP_LAYERS };
extern const map_layer_t map_layers[MAP_LAYERS];
typedef struct { int16_t lon, lat; uint8_t rank; const char *name; } map_place_t;   /* rank 0 = biggest cities */
extern const map_place_t map_places[];
extern const int map_n_places;

#endif
