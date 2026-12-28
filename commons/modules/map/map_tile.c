/* BlackDeck - map engine: drawing from the map packs. Chooses the pack level
 * that suits the zoom, collects the tiles under the view (map_pack.c) and
 * draws their records straight from the file bytes.
 *
 * A tile is a sequence of records (docs/MAPS.md), coordinates in 1/4096 of
 * the tile side from its south-west corner:
 *   line   u8 class 1..31 (bit 7: a name follows), u16 n, i16 x, i16 y,
 *          (n - 1) * {i8 dx, i8 dy}, [u8 len, name]
 *   point  u8 class 32..63, i16 x, i16 y, i16 value, u8 len, name
 * Every length is checked against the end of the tile; a record that does not
 * fit, or an unknown class, ends the reading of that tile. */
#include "modules/map/map_i.h"

/* line classes */
enum {
    L_COAST = 1, L_RIVER, L_STREAM, L_BORDER, L_RAILWAY, L_MOTORWAY, L_TRUNK, L_PRIMARY, L_SECONDARY,
    L_TERTIARY, L_RESIDENTIAL, L_SERVICE, L_TRACK, L_PATH, L_FERRY, L_CABLE_CAR,
    L_LAST = 31
};
/* point classes */
enum {
    P_CITY = 32, P_TOWN, P_VILLAGE, P_HAMLET, P_PEAK, P_PASS, P_HUT, P_STATION,
    P_LAST = 63
};

#define CLASS_MASK      0x7F
#define NAME_FLAG       0x80                 /* in the class byte of a line: it has a name */
#define LINE_HDR        7                    /* class, n, x, y */
#define POINT_HDR       8                    /* class, x, y, value, name length */
#define TILE_UNITS      4096                 /* coordinate units along a tile side */
#define NAME_MAX        40                   /* longer names are not shown */
/* tile sizes are in 1/64 degree; columns count from 180 W, rows from 90 S */
#define TILES_PER_DEG   64.0

/* zoom thresholds, in pixels per degree */
#define PPD_LEVEL3      8000                 /* pack level 3 from here, also small streams */
#define PPD_LEVEL2      1500
#define PPD_LEVEL1      250
#define PPD_LEVEL0      12                   /* below this only the built-in map */
#define PPD_WIDE_ROADS  500                  /* motorways two pixels wide */
#define PPD_MINOR_WAYS  16000                /* service roads, tracks, paths; hamlet names */
#define PPD_STREET_NAMES 32000
#define PPD_HUTS        4000                 /* names of huts and stations */

/* the passes over the tiles of a frame, so that what matters ends up on top */
enum {
    PASS_MINOR,                              /* water, borders, minor roads */
    PASS_MAJOR,                              /* railways and main roads */
    PASS_NAMES,
    PASSES
};

/* where a tile is on the screen: pixel = origin + tile units * pixels per unit */
typedef struct {
    float bx, by;                            /* screen position of the south-west corner */
    float ux, uy;                            /* pixels per tile unit */
    int level;                               /* level of the pack the tile comes from */
} tile_xf_t;

/* Little-endian signed 16 bit value at p. */
static int rd16s(const uint8_t *p)
{
    return (int16_t)(p[0] | p[1] << 8);
}

/* Style of a line class at the current zoom: colour, dotted, two pixels wide.
 * Returns false if the class is not drawn. */
static bool line_style(int cls, int level, color_t *c, bool *dot, bool *wide)
{
    color_t water = map_mix(map_mix(T.bg, T.fg, 4), RGB(40, 120, 255), 4);
    *dot = false;
    *wide = false;
    switch (cls) {
    case L_COAST:
        *c = map_mix(map_mix(T.bg, T.fg, 5), RGB(40, 120, 255), 2);
        return true;
    case L_RIVER:
        *c = water;
        return true;
    case L_STREAM:                                /* those of a level 3 pack only close in */
        *c = map_mix(T.bg, water, 5);
        return level < 3 || map_ppd >= PPD_LEVEL3;
    case L_BORDER:
        *c = map_mix(T.bg, T.dim, 7);
        *dot = true;
        return true;
    case L_RAILWAY:
        *c = map_mix(T.bg, T.fg, 4);
        *dot = true;
        return true;
    case L_MOTORWAY:
        *c = T.hi;
        *wide = map_ppd >= PPD_WIDE_ROADS;
        return true;
    case L_TRUNK:
        *c = T.hi;
        return true;
    case L_PRIMARY:
        *c = T.fg;
        return true;
    case L_SECONDARY:
        *c = map_mix(T.bg, T.fg, 6);
        return true;
    case L_TERTIARY:
        *c = map_mix(T.bg, T.fg, 5);
        return true;
    case L_RESIDENTIAL:
        *c = map_mix(T.bg, T.fg, 4);
        return true;
    case L_SERVICE:
        *c = map_mix(T.bg, T.fg, 3);
        return map_ppd >= PPD_MINOR_WAYS;
    case L_TRACK:
        *c = map_mix(T.bg, T.fg, 6);
        *dot = true;
        return map_ppd >= PPD_MINOR_WAYS;
    case L_PATH:
        *c = map_mix(T.bg, T.fg, 5);
        *dot = true;
        return map_ppd >= PPD_MINOR_WAYS;
    case L_FERRY:
        *c = water;
        *dot = true;
        return true;
    case L_CABLE_CAR:
        *c = map_mix(T.bg, T.hi, 4);
        *dot = true;
        return true;
    }
    return false;
}

/* Copies a name from a pack as display text (dst holds n bytes). The font is Latin-1, so
 * letters of Latin Extended-A (Maltese, Slavic, Turkish...) fall back to their base letter
 * instead of a question mark. */
static void label_text(char *dst, size_t n, const uint8_t *src, int len)
{
    /* base letter of U+0100..U+017F, in code point order */
    static const char base[129] = "AaAaAa" "CcCcCcCc" "DdDd" "EeEeEeEeEe" "GgGgGgGg" "HhHh" "IiIiIiIiIi"
                                  "Jj" "Jj" "Kkk" "LlLlLlLlLl" "NnNnNnnNn" "OoOoOoOo" "RrRrRr" "SsSsSsSs"
                                  "TtTtTt" "UuUuUuUuUuUu" "Ww" "YyY" "ZzZzZz" "s";
    size_t o = 0;
    for (int i = 0; i < len && o + 3 < n; i++) {
        /* that block is the two-byte UTF-8 sequences led by 0xC4 and 0xC5 */
        if ((src[i] == 0xC4 || src[i] == 0xC5) && i + 1 < len && (src[i + 1] & 0xC0) == 0x80) {
            dst[o++] = base[((src[i] & 3) << 6 | (src[i + 1] & 0x3F)) & 127];
            i++;
        } else {
            dst[o++] = (char)src[i];
        }
    }
    dst[o] = 0;
}

/* names already written in this frame (streets come in many pieces); they point into the cached tiles */
static struct {
    const uint8_t *s;
    uint8_t len;
} named[64];
static int n_named;

/* Forgets the street names of the last frame. */
void map_names_reset(void)
{
    n_named = 0;
}

/* True if this name was already written in this frame; if not it is remembered (while there is room). */
static bool name_seen(const uint8_t *s, int len)
{
    for (int i = 0; i < n_named; i++) {
        if (named[i].len == len && !memcmp(named[i].s, s, (size_t)len))
            return true;
    }
    if (n_named < ARRAY_N(named)) {
        named[n_named].s = s;
        named[n_named].len = (uint8_t)len;
        n_named++;
    }
    return false;
}

/* Writes the name of a street at the middle point of its line, close in only.
 * (x, y) is the first point, d the n - 1 steps, name/name_len the UTF-8 name. */
static void street_name(const tile_xf_t *xf, int cls, int n, int x, int y, const uint8_t *d,
                        const uint8_t *name, int name_len)
{
    if (!name_len || name_len > NAME_MAX || map_ppd < PPD_STREET_NAMES || cls < L_MOTORWAY || cls > L_TRACK)
        return;
    int mx = x, my = y;
    for (int i = 0; i < (n - 1) / 2; i++) {
        mx += (int8_t)d[2 * i];
        my += (int8_t)d[2 * i + 1];
    }
    int sx = (int)(xf->bx + mx * xf->ux), sy = (int)(xf->by - my * xf->uy);
    char buf[44];
    label_text(buf, sizeof buf, name, name_len);
    int w = utf8_len(buf) * FW;
    if (sx - w / 2 < map_x0 + 3 || sx + w / 2 > map_x1 - 2 || sy < map_y0 + FH + 2 || sy > map_y1 - FH - 10)
        return;
    if (name_seen(name, name_len) || !map_label_place(sx - w / 2, sy, w))
        return;                                   /* only names on screen are remembered */
    gfx_text(sx - w / 2, sy - FH / 2, buf, map_mix(T.bg, T.fg, 6), T.bg);
}

/* Draws the polyline of a line record: first point (x, y), then n - 1 steps at d. */
static void polyline(const tile_xf_t *xf, int n, int x, int y, const uint8_t *d, color_t c, bool dot,
                     bool wide)
{
    map_dotted = dot;
    int px = (int)(xf->bx + x * xf->ux), py = (int)(xf->by - y * xf->uy);
    for (int i = 1; i < n; i++, d += 2) {
        x += (int8_t)d[0];
        y += (int8_t)d[1];
        int sx = (int)(xf->bx + x * xf->ux), sy = (int)(xf->by - y * xf->uy);
        if (sx == px && sy == py)
            continue;
        map_line(px, py, sx, sy, c);
        if (wide) {                               /* a second line beside it, across its main direction */
            if (abs(sx - px) > abs(sy - py))
                map_line(px, py + 1, sx, sy + 1, c);
            else
                map_line(px + 1, py, sx + 1, sy, c);
        }
        px = sx;
        py = sy;
    }
    map_dotted = false;
}

/* Reads the line record at p and draws what the pass asks for.
 * Returns the address of the next record, or NULL if the record does not fit in the tile. */
static const uint8_t *line_record(const tile_xf_t *xf, const uint8_t *p, const uint8_t *end, int pass)
{
    int cls = p[0] & CLASS_MASK;
    bool has_name = p[0] & NAME_FLAG;
    if (end - p < LINE_HDR)
        return NULL;
    int n = p[1] | p[2] << 8, x = rd16s(p + 3), y = rd16s(p + 5);
    const uint8_t *d = p + LINE_HDR;
    if (n < 2 || (size_t)(end - d) < 2 * (size_t)(n - 1) + (has_name ? 1u : 0u))
        return NULL;
    const uint8_t *name = d + 2 * (size_t)(n - 1);        /* length byte, then the text */
    int name_len = has_name ? name[0] : 0;
    if (has_name && end - name < 1 + name_len)
        return NULL;
    const uint8_t *next = name + (has_name ? 1 + name_len : 0);

    color_t c;
    bool dot, wide;
    bool major = cls >= L_RAILWAY && cls <= L_PRIMARY;
    if (!line_style(cls, xf->level, &c, &dot, &wide))
        return next;
    if (pass == PASS_NAMES) {
        if (has_name)
            street_name(xf, cls, n, x, y, d, name + 1, name_len);
        return next;
    }
    if ((pass == PASS_MAJOR) == major)
        polyline(xf, n, x, y, d, c, dot, wide);
    return next;
}

/* Reads the point record at p and, in the names pass, draws its sign and name.
 * Returns the address of the next record, or NULL if the record does not fit in the tile. */
static const uint8_t *point_record(const tile_xf_t *xf, const uint8_t *p, const uint8_t *end, int pass)
{
    int cls = p[0] & CLASS_MASK;
    if (end - p < POINT_HDR)
        return NULL;
    int x = rd16s(p + 1), y = rd16s(p + 3), val = rd16s(p + 5), name_len = p[7];
    if (end - p < POINT_HDR + name_len)
        return NULL;
    const uint8_t *name = p + POINT_HDR;
    const uint8_t *next = p + POINT_HDR + name_len;

    if (pass != PASS_NAMES || name_len > NAME_MAX)
        return next;
    if (x < 0 || x > TILE_UNITS - 1 || y < 0 || y > TILE_UNITS - 1)
        return next;                              /* the neighbour tile owns it */
    int sx = (int)(xf->bx + x * xf->ux), sy = (int)(xf->by - y * xf->uy);
    char buf[56];
    label_text(buf, 44, name, name_len);          /* leaves room for the elevation */
    if (cls == P_PEAK && val > 0) {
        size_t bl = strlen(buf);
        snprintf(buf + bl, sizeof buf - bl, bl ? " %d" : "%d", val);
    }
    if (cls == P_HAMLET && map_ppd < PPD_MINOR_WAYS)
        return next;
    if ((cls == P_HUT || cls == P_STATION) && map_ppd < PPD_HUTS)
        return next;
    int w = utf8_len(buf) * FW + 5;
    if (!buf[0] || !map_label_place(sx, sy, w))
        return next;
    color_t c = cls == P_CITY ? T.fg : cls == P_TOWN ? map_mix(T.bg, T.fg, 6) : map_mix(T.bg, T.dim, 7);
    if (cls == P_PEAK || cls == P_PASS) {         /* a small triangle */
        map_line(sx, sy - 3, sx - 3, sy + 2, c);
        map_line(sx, sy - 3, sx + 3, sy + 2, c);
        map_line(sx - 3, sy + 2, sx + 3, sy + 2, c);
    } else {                                      /* a square dot, bigger for cities */
        gfx_fill(sx - 1, sy - 1, cls == P_CITY ? 3 : 2, cls == P_CITY ? 3 : 2, c);
    }
    gfx_text(sx + 5, sy - FH / 2, buf, c, T.bg);
    return next;
}

/* Draws one pass (PASS_*) over the records of a tile. */
static void tile_draw(const map_tile_t *t, int pass)
{
    const map_pack_t *pk = &map_packs[t->pack];
    const uint8_t *p = t->data, *end = t->data + t->len;
    /* side of the tile in degrees, its west and south edges, and where that corner is on screen */
    double span = pk->size / TILES_PER_DEG;
    double lon_west = t->col * span - 180.0, lat_south = t->row * span - 90.0;
    double dlon = lon_west - map_clon;
    if (dlon > 180)
        dlon -= 360;
    else if (dlon < -180)
        dlon += 360;
    tile_xf_t xf;
    xf.bx = (float)((map_x0 + map_x1) * 0.5 + dlon * map_ppd * map_kx);
    xf.by = (float)((map_y0 + map_y1) * 0.5 - (lat_south - map_clat) * map_ppd);
    xf.ux = (float)(span / (double)TILE_UNITS) * map_ppd * map_kx;
    xf.uy = (float)(span / (double)TILE_UNITS) * map_ppd;
    xf.level = pk->level;
    while (p && p < end) {
        int cls = p[0] & CLASS_MASK;
        if (cls >= L_COAST && cls <= L_LAST)
            p = line_record(&xf, p, end, pass);
        else if (cls >= P_CITY && cls <= P_LAST)
            p = point_record(&xf, p, end, pass);
        else
            return;                               /* unknown record: stop reading this tile */
    }
}

/* Draws the view from the finest pack level that suits the zoom and has tiles there, falling
 * back to coarser ones. With probe nothing is drawn: the tiles are only read into the cache.
 * Returns 0 nothing drawn, 1 partly (draw the built-in map under it), 2 view fully covered. */
int map_packs_draw(bool probe)
{
    static map_tile_t *vis[MAP_CACHE_N];          /* the tiles under the view */
    /* the finest level worth drawing at this zoom */
    int want = map_ppd >= PPD_LEVEL3 ? 3 : map_ppd >= PPD_LEVEL2 ? 2 : map_ppd >= PPD_LEVEL1 ? 1
             : map_ppd >= PPD_LEVEL0 ? 0 : -1;
    if (map_n_packs < 0)
        map_rescan();
    if (want < 0 || !map_n_packs)
        return 0;
    if (probe)
        map_cache_frame();
    float half_w = (map_x1 - map_x0) / (2 * map_ppd * map_kx), half_h = (map_y1 - map_y0) / (2 * map_ppd);
    for (int lv = want; lv >= 0; lv--) {
        int size = 0, n_vis = 0, missing = 0;
        for (int i = 0; i < map_n_packs; i++) {   /* tile size of this level (of the last pack that has it) */
            if (map_packs[i].level == lv)
                size = map_packs[i].size;
        }
        if (!size)
            continue;
        /* the columns and rows of the tile grid that the view spans */
        double per = TILES_PER_DEG / size;
        int32_t c0 = (int32_t)floor((map_clon - half_w + 180.0) * per);
        int32_t c1 = (int32_t)floor((map_clon + half_w + 180.0) * per);
        int32_t r0 = (int32_t)floor((map_clat - half_h + 90.0) * per);
        int32_t r1 = (int32_t)floor((map_clat + half_h + 90.0) * per);
        if ((c1 - c0 + 1) * (r1 - r0 + 1) > MAP_CACHE_N - 2)
            continue;                             /* too many tiles: this level is too fine here */
        for (int32_t r = r0; r <= r1; r++) {
            for (int32_t c = c0; c <= c1; c++) {
                map_tile_t *t = NULL;
                for (int i = 0; i < map_n_packs && !t; i++) {
                    if (map_packs[i].level == lv && map_packs[i].size == size)
                        t = map_tile_get(i, c, r);
                }
                if (t)
                    vis[n_vis++] = t;
                else
                    missing++;
            }
        }
        if (!n_vis)
            continue;                             /* nothing here at this level: try a coarser one */
        if (probe)
            return missing ? 1 : 2;
        for (int pass = 0; pass < PASSES; pass++) {
            for (int i = 0; i < n_vis; i++)
                tile_draw(vis[i], pass);
        }
        snprintf(map_source_name, sizeof map_source_name, "%.8s L%d", map_packs[vis[0]->pack].name, lv);
        return missing ? 1 : 2;
    }
    return 0;
}
