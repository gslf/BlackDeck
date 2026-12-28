/* BlackDeck - map engine: drawing. The primitives clipped to the map area
 * (line, dot, ring, cross), the placement of labels so that they do not
 * overlap, and the two halves of a frame: map_base() paints the map itself,
 * map_frame() the decorations on top (border, scale bar, north arrow,
 * coordinates). An app draws its own things between the two. */
#include "modules/map/map_i.h"

bool map_dotted;
char map_source_name[24] = "built-in";

/* Blends two RGB565 colours: k/8 of b and (8 - k)/8 of a, per channel. */
color_t map_mix(color_t a, color_t b, int k)
{
    int r = ((a >> 11) * (8 - k) + (b >> 11) * k) / 8;
    int g = (((a >> 5) & 63) * (8 - k) + ((b >> 5) & 63) * k) / 8;
    int bl = ((a & 31) * (8 - k) + (b & 31) * k) / 8;
    return (color_t)(r << 11 | g << 5 | bl);
}

/* What the last frame was drawn from: "built-in" or the pack name and level. */
const char *map_source(void)
{
    return map_source_name;
}

/* ------------------------------------------------------------- primitives */

/* Cohen-Sutherland outcode of a point: which sides of the map area it is beyond */
enum { OUT_LEFT = 1, OUT_RIGHT = 2, OUT_ABOVE = 4, OUT_BELOW = 8 };

#define CLIP_ROUNDS  8                       /* a segment needs at most 4 cuts; the rest is a safety margin */
#define DOTTED_MAX   1200                    /* longest dotted run in pixels (more than any line on screen) */

/* Outcode (OUT_* bits) of a point; 0 = inside the map area. */
static int outcode(int x, int y)
{
    return (x < map_x0) | (x > map_x1) << 1 | (y < map_y0) << 2 | (y > map_y1) << 3;
}

/* Bresenham line that lights two pixels out of four, on diagonals of the screen so that
 * the pattern of neighbouring segments joins up. The segment must already be inside the area. */
static void dotted_line(int xa, int ya, int xb, int yb, color_t c)
{
    int dx = abs(xb - xa), sx = xa < xb ? 1 : -1;
    int dy = -abs(yb - ya), sy = ya < yb ? 1 : -1;
    int err = dx + dy;
    for (int guard = 0; guard < DOTTED_MAX; guard++) {
        if (((xa + ya) & 3) < 2)
            gfx_pixel(xa, ya, c);
        if (xa == xb && ya == yb)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            xa += sx;
        }
        if (e2 <= dx) {
            err += dx;
            ya += sy;
        }
    }
}

/* Draws a segment clipped to the map area (Cohen-Sutherland: only the visible part of a
 * segment is drawn), solid or dotted according to map_dotted. */
void map_line(int xa, int ya, int xb, int yb, color_t c)
{
    for (int guard = 0; guard < CLIP_ROUNDS; guard++) {
        int ca = outcode(xa, ya);
        int cb = outcode(xb, yb);
        if (!(ca | cb)) {                         /* both ends inside: draw */
            if (!map_dotted)
                gfx_line(xa, ya, xb, yb, c);
            else
                dotted_line(xa, ya, xb, yb, c);
            return;
        }
        if (ca & cb)                              /* both beyond the same side: nothing to see */
            return;
        /* move the end that is outside to the edge it is beyond */
        int co = ca ? ca : cb, x, y;
        if (co & OUT_BELOW) {
            x = xa + (int)((int64_t)(xb - xa) * (map_y1 - ya) / (yb - ya));
            y = map_y1;
        } else if (co & OUT_ABOVE) {
            x = xa + (int)((int64_t)(xb - xa) * (map_y0 - ya) / (yb - ya));
            y = map_y0;
        } else if (co & OUT_RIGHT) {
            y = ya + (int)((int64_t)(yb - ya) * (map_x1 - xa) / (xb - xa));
            x = map_x1;
        } else {
            y = ya + (int)((int64_t)(yb - ya) * (map_x0 - xa) / (xb - xa));
            x = map_x0;
        }
        if (co == ca) {
            xa = x;
            ya = y;
        } else {
            xb = x;
            yb = y;
        }
    }
}

/* One pixel, if it is inside the map area. */
void map_dot(int x, int y, color_t c)
{
    if (x >= map_x0 && x <= map_x1 && y >= map_y0 && y <= map_y1)
        gfx_pixel(x, y, c);
}

#define RING_MIN_R      4                    /* smaller rings are not worth drawing */
#define RING_MAX_R      2000                 /* larger ones are far off screen */
#define RING_MIN_DOTS   24
#define RING_MAX_DOTS   240
#define TWO_PI          6.2831853f

/* Dotted circle of radius r pixels: about one dot per pixel of radius. */
void map_ring(int cx, int cy, int r, color_t c)
{
    if (r < RING_MIN_R || r > RING_MAX_R)
        return;
    int steps = CLAMP(r, RING_MIN_DOTS, RING_MAX_DOTS);
    for (int i = 0; i < steps; i++) {
        float a = TWO_PI * (float)i / (float)steps;
        map_dot(cx + (int)(cosf(a) * r), cy - (int)(sinf(a) * r), c);
    }
}

/* The "you are here" sign: four short arms around an empty centre. */
void map_cross(int x, int y, color_t c)
{
    map_line(x - 6, y, x - 2, y, c);
    map_line(x + 2, y, x + 6, y, c);
    map_line(x, y - 6, x, y - 2, c);
    map_line(x, y + 2, x, y + 6, c);
}

/* ----------------------------------------------------------------- labels */
#define LABELS_MAX  36                       /* labels in one frame */
#define LABEL_GAP   4                        /* free pixels kept between two labels on the same line */

/* the labels written in this frame: left edge, middle line, width */
static struct {
    int16_t x, y, w;
} labels[LABELS_MAX];
static int n_labels;

/* Reserves room for a label (see map_i.h); the caller draws it only if this returns true. */
bool map_label_place(int x, int y, int w)
{
    if (n_labels >= ARRAY_N(labels))
        return false;
    /* keep clear of the border and of the texts map_frame() writes at the top and at the bottom */
    if (x < map_x0 + 3 || x + w > map_x1 - 2 || y < map_y0 + FH + 2 || y > map_y1 - FH - 10)
        return false;
    for (int k = 0; k < n_labels; k++) {
        if (x < labels[k].x + labels[k].w + LABEL_GAP && x + w + LABEL_GAP > labels[k].x
            && abs(y - labels[k].y) < FH + 1)
            return false;
    }
    labels[n_labels].x = (int16_t)x;
    labels[n_labels].y = (int16_t)y;
    labels[n_labels].w = (int16_t)w;
    n_labels++;
    return true;
}

/* ------------------------------------------------------------------ frame */
#define GRID_DOT_STEP   4                    /* pixels between the dots of a graticule line */

/* Dotted meridians and parallels every `step` degrees. */
static void graticule(double step)
{
    color_t grid = map_mix(T.bg, T.dim, 4);
    double half_w = (map_x1 - map_x0) / (2.0 * map_ppd * map_kx);    /* half the view, in degrees */
    double half_h = (map_y1 - map_y0) / (2.0 * map_ppd);
    for (double lon = floor((map_clon - half_w) / step) * step; lon <= map_clon + half_w; lon += step) {
        int x, y;
        map_xy(map_clat, lon, &x, &y);
        for (int yy = map_y0; yy <= map_y1; yy += GRID_DOT_STEP)
            map_dot(x, yy, grid);
    }
    for (double lat = floor((map_clat - half_h) / step) * step; lat <= map_clat + half_h; lat += step) {
        if (lat < -90 || lat > 90)
            continue;
        int x, y;
        map_xy(lat, map_clon, &x, &y);
        for (int xx = map_x0; xx <= map_x1; xx += GRID_DOT_STEP)
            map_dot(xx, y, grid);
    }
}

/* Paints the map of the view set by map_set(): background, graticule, then the packs where
 * they have tiles and the built-in world map under and around them, then the place names. */
void map_base(void)
{
    /* spacing of the graticule in degrees, per zoom index */
    static const float grat[MAP_ZOOMS] = { 30, 30, 15, 10, 5, 2, 1, 0.5f, 0.25f, 0.1f, 0.05f, 0.025f, 0.01f,
                                           0.005f, 0.0025f, 0.001f, 0.0005f };
    gfx_fill(0, map_y0, LCD_W, map_y1 - map_y0 + 1, T.bg);
    n_labels = 0;
    map_names_reset();
    graticule(grat[map_zi]);
    /* first only read the tiles: the built-in map goes underneath where they end */
    int cover = map_packs_draw(true);
    bd_strlcpy(map_source_name, "built-in", sizeof map_source_name);
    if (cover < 2)
        map_builtin_draw();
    if (cover)
        map_packs_draw(false);
    if (cover < 2)
        map_builtin_cities();
}

#define TICK_STEP       16                   /* pixels between the ticks on the border */
#define TICK_MAJOR      80                   /* every fifth tick on the long sides is longer */
#define FINE_COORD_ZOOM 12                   /* from this zoom index the coordinates get 5 decimals */

/* Ruler ticks along the four sides of the border. */
static void border_ticks(void)
{
    for (int x = map_x0 + TICK_STEP; x < map_x1; x += TICK_STEP) {
        bool major = x % TICK_MAJOR == 0;
        gfx_fill(x, map_y0, 1, major ? 4 : 2, T.dim);
        gfx_fill(x, map_y1 - (major ? 3 : 1), 1, major ? 4 : 2, T.dim);
    }
    for (int y = map_y0 + TICK_STEP; y < map_y1; y += TICK_STEP) {
        gfx_fill(map_x0, y, 2, 1, T.dim);
        gfx_fill(map_x1 - 1, y, 2, 1, T.dim);
    }
}

/* Scale bar with its length, bottom left. */
static void scale_bar(void)
{
    char text[32];
    float bar_km = map_bar_km();
    int w = (int)(bar_km / map_kmpp()), x = map_x0 + 8, y = map_y1 - 8;
    gfx_fill(x, y, w, 1, T.fg);
    gfx_fill(x, y - 3, 1, 4, T.fg);               /* end caps */
    gfx_fill(x + w - 1, y - 3, 1, 4, T.fg);
    map_dist_text(bar_km, text, sizeof text);
    gfx_text(x + w + 4, y - FH + 3, text, T.fg, T.bg);
}

/* "N" and an arrow pointing up, top right (the map is always north up). */
static void north_arrow(void)
{
    int x = map_x1 - FW / 2 - 5, tip = map_y0 + FH + 4;
    gfx_text(map_x1 - FW - 5, map_y0 + 4, "N", T.fg, T.bg);
    gfx_line(x, map_y0 + FH + 14, x, tip, T.fg);
    gfx_line(x, tip, x - 3, map_y0 + FH + 8, T.fg);
    gfx_line(x, tip, x + 3, map_y0 + FH + 8, T.fg);
}

/* Draws the decorations over the map and marks the whole area as changed:
 * border with ticks, scale bar, north arrow, coordinates of the centre. */
void map_frame(void)
{
    char text[32];
    gfx_rect(map_x0, map_y0, map_x1 - map_x0 + 1, map_y1 - map_y0 + 1, T.dim);
    border_ticks();
    scale_bar();
    north_arrow();
    snprintf(text, sizeof text, map_zi >= FINE_COORD_ZOOM ? "%.5f%c %.5f%c" : "%.3f%c %.3f%c",
             fabs(map_clat), map_clat < 0 ? 'S' : 'N', fabs(map_clon), map_clon < 0 ? 'W' : 'E');
    gfx_text(map_x0 + 6, map_y0 + 4, text, T.dim, T.bg);
    gfx_dirty(0, map_y0, LCD_W, map_y1 - map_y0 + 1);
}
