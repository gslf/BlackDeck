/* BlackDeck - the MAP app: a moving map with the GPS position, the user's
 * marks, the mesh nodes that sent a position and the track being recorded.
 *
 * The map itself comes from the map engine in this folder (API in map.h,
 * overview of the files in map_i.h): detail from the map packs on the SD card
 * (/sd/maps/NAME-LEVEL.bdm, format in docs/MAPS.md), and where no pack covers
 * the view the world map built into the firmware. */
#include <strings.h>
#include "apps/map/map_i.h"

#define WORLD_LAT        20                  /* centre of the whole-world view */
#define WORLD_LON        10
#define GPS_ZOOM         11                  /* zoom index used when jumping to a position... */
#define CLOSE_ZOOM       9                   /* ...from a zoom index wider than this one */
#define DETAIL_ZOOM      6                   /* from here: node names, range rings */
#define FOLLOW_NEAR_KM   0.05f               /* reopened with the centre this close to us: follow again */
#define IDLE_MS          1000                /* without keys the view is checked once a second */
#define GOTO_MATCHES     12                  /* cities offered by "go to" */
#define SPEED_MIN_KMH    1.5f                /* below this the course is noise: no heading tick */

/* the view: kept between visits to the app */
static double view_lat = WORLD_LAT, view_lon = WORLD_LON;
static int view_zi = -1;                     /* zoom index; -1: the app was never opened */
static bool follow;                          /* the centre follows the GPS position */

/* where our position was drawn in the last frame (see position_moved()); -1: it was not */
static int last_gx, last_gy;

/* Asks for a place and moves the view there: "lat,lon" or (part of) the name of a city of
 * the built-in list. Returns false if nothing was chosen. */
static bool goto_place(double *lat, double *lon, int *zi)
{
    char query[20] = "";
    const char *items[GOTO_MATCHES];
    int idx[GOTO_MATCHES], n = 0;
    if (!ui_input("GO TO (city name, or lat,lon)", query, sizeof query) || !query[0])
        return false;
    double la, lo;
    if (sscanf(query, "%lf,%lf", &la, &lo) == 2 && fabs(la) <= LAT_LIMIT && fabs(lo) <= 180) {
        *lat = la;
        *lon = lo;
        return true;
    }
    size_t query_len = strlen(query);
    /* names that start with it first, then names that contain it */
    for (int pass = 0; pass < 2 && n < GOTO_MATCHES; pass++) {
        for (int i = 0; i < map_n_places && n < GOTO_MATCHES; i++) {
            const char *name = map_places[i].name;
            bool starts = !strncasecmp(name, query, query_len), contains = false;
            for (const char *p = name; *p && !contains; p++)
                contains = !strncasecmp(p, query, query_len);
            if (pass ? (contains && !starts) : starts) {
                idx[n] = i;
                items[n++] = name;
            }
        }
    }
    if (!n) {
        ui_msg("GO TO", "No city called \"%s\" in the built-in list.\n"
                        "You can also type coordinates: 45.81,9.08", query);
        return false;
    }
    int r = n == 1 ? 0 : ui_menu("GO TO", items, n, 0);
    if (r < 0)
        return false;
    *lat = map_places[idx[r]].lat * 0.01;         /* the list is in 0.01 degree units */
    *lon = map_places[idx[r]].lon * 0.01;
    if (*zi < CLOSE_ZOOM)
        *zi = CLOSE_ZOOM;
    return true;
}

/* The "packs and GPS" page: what the map is drawn from, the packs found, the fix, the track. */
static void show_info(void)
{
    char b[420];
    int n = snprintf(b, sizeof b, "Drawing from: %s\n", map_source());
    if (map_n_packs <= 0) {
        n += snprintf(b + n, sizeof b - (size_t)n,
                      "No map packs in /sd/maps: built-in world map only.\nSee docs/MAPS.md to make them.\n");
    }
    for (int i = 0; i < map_n_packs && n < (int)sizeof b - 60; i++) {
        n += snprintf(b + n, sizeof b - (size_t)n, "%s  level %d  %ux%u tiles\n", fs_base(map_packs[i].path),
                      map_packs[i].level, map_packs[i].nx, map_packs[i].ny);
    }
    if (gps.fix) {
        n += snprintf(b + n, sizeof b - (size_t)n, "GPS: %.6f %.6f  %.0f m  %d sats\n", gps.lat, gps.lon,
                      (double)gps.alt, gps.sats);
    } else {
        n += snprintf(b + n, sizeof b - (size_t)n, "GPS: %s\n",
                      cfg.gps_on ? "no fix yet" : "off (SETUP > GPS)");
    }
    if (map_track_on() && n < (int)sizeof b - 60) {
        snprintf(b + n, sizeof b - (size_t)n, "Track: %d points, %.2f km\n%s", map_track_points(),
                 (double)map_track_km(), map_track_path());
    }
    ui_msg("MAP INFO", "%s", b);
}

/* The key help page. */
static void show_help(void)
{
    ui_msg("MAP", "Trackball: move   pinch or + -: zoom\nc or click: my position (follows the GPS)\n"
                  "g: go to a city or to lat,lon\nk: mark this place   j: marks   x: delete mark\n"
                  "r: record a GPX track (keeps going in the background)\n"
                  "w: whole world        p: packs and GPS\n\n"
                  "Street detail needs map packs in /sd/maps.");
}

/* Text of the bottom row: our data when following, else where the centre is from us, else the keys.
 * fix says whether (gps_lat, gps_lon) is a valid position. */
static void hint_text(char *info, size_t n, bool fix, double gps_lat, double gps_lon)
{
    if (follow && fix) {
        snprintf(info, n, "%.5f %.5f %dm %d.%dkm/h %03d\xC2\xB0 %s", gps_lat, gps_lon, (int)gps.alt,
                 (int)gps.speed_kmh, (int)(gps.speed_kmh * 10) % 10, (int)gps.course,
                 map_track_on() ? "REC" : "");
    } else if (fix) {
        char dist[16];
        float bearing, km = map_dist(gps_lat, gps_lon, view_lat, view_lon, &bearing);
        map_dist_text(km, dist, sizeof dist);
        snprintf(info, n, "centre is %s at %03d\xC2\xB0 from you  ?:help", dist, (int)bearing);
    } else {
        snprintf(info, n, "+-:zoom g:go to c:me k:mark r:track ?:help");
    }
}

/* Mesh nodes with a known position: a small square, and the short name when close in. */
static void draw_mesh_nodes(void)
{
    for (int i = 0; i < mesh_node_count(); i++) {
        const mesh_node_t *node = mesh_node_at(i);
        int x, y;
        if (!node->has_pos)
            continue;
        map_xy(node->lat_e7 * 1e-7, node->lon_e7 * 1e-7, &x, &y);
        if (x < map_x0 + 4 || x > map_x1 - 30 || y < map_y0 + 4 || y > map_y1 - 12)
            continue;
        gfx_rect(x - 2, y - 2, 5, 5, T.fg);
        if (view_zi >= DETAIL_ZOOM)
            gfx_text(x + 6, y - 5, node->tag[0] ? node->tag : "?", T.fg, T.bg);
    }
}

/* Our position: a cross, two range rings one and two scale bars away, a tick towards where
 * we are heading. Remembers where it was drawn for position_moved(). */
static void draw_position(double gps_lat, double gps_lon)
{
    int x, y;
    map_xy(gps_lat, gps_lon, &x, &y);
    if (view_zi >= DETAIL_ZOOM) {
        for (int i = 1; i <= 2; i++)
            map_ring(x, y, (int)(map_bar_km() * i / map_kmpp()), map_mix(T.bg, T.hi, 3));
    }
    map_cross(x, y, T.hi);
    last_gx = follow ? (int)(gps_lat * 1e5) : x;
    last_gy = follow ? (int)(gps_lon * 1e5) : y;
    if (gps.speed_kmh > SPEED_MIN_KMH) {          /* heading tick */
        float a = gps.course * DEG2RAD;
        map_line(x + (int)(sinf(a) * 8), y - (int)(cosf(a) * 8),
                 x + (int)(sinf(a) * 16), y - (int)(cosf(a) * 16), T.hi);
    }
}

/* Draws a whole frame: bars, map, track, marks, mesh nodes, our position, decorations. */
static void draw_view(bool fix, double gps_lat, double gps_lon)
{
    char info[96];
    hint_text(info, sizeof info, fix, gps_lat, gps_lon);
    ui_frame(map_track_on() ? "MAP \xE2\x80\xA2 REC" : "MAP", info);
    map_set(view_lat, view_lon, view_zi);
    map_base();
    if (map_track_points())
        map_track_draw();
    map_marks_draw(view_zi);
    if (mesh_proto())                             /* mesh nodes, if the radio is on */
        draw_mesh_nodes();
    if (fix) {
        draw_position(gps_lat, gps_lon);
    } else if (!follow) {                         /* no position: a small plus at the centre */
        int cx = (map_x0 + map_x1) / 2, cy = (map_y0 + map_y1) / 2;
        map_line(cx - 3, cy, cx + 3, cy, T.dim);
        map_line(cx, cy - 3, cx, cy + 3, T.dim);
    }
    map_frame();
    int source_w = (int)strlen(map_source()) * FW;      /* what the map was drawn from, bottom right */
    gfx_text(map_x1 - source_w - 5, map_y1 - FH - 2, map_source(), map_mix(T.bg, T.dim, 6), T.bg);
    if (!fix)
        last_gx = last_gy = -1;
}

/* While nothing else changes, the frame is drawn again only if our position moved since the
 * last one (a dense tile is not cheap): by a pixel on a still map, or by 1e-5 degrees
 * (about a metre) when the map follows us and the cross stays at the centre. */
static bool position_moved(bool fix, double gps_lat, double gps_lon)
{
    int gx = -1, gy = -1;
    map_set(view_lat, view_lon, view_zi);
    if (fix)
        map_xy(gps_lat, gps_lon, &gx, &gy);
    if (follow) {
        gx = (int)(gps_lat * 1e5);
        gy = (int)(gps_lon * 1e5);
    }
    return gx != last_gx || gy != last_gy;
}

/* Starts or stops the recording of the track. */
static void toggle_track(bool fix)
{
    if (map_track_on()) {
        map_track_stop();
        ui_toast("track saved: %s", fs_base(map_track_path()));
    } else if (!fix) {
        ui_toast("no GPS fix: nothing to record");
    } else if (map_track_start()) {
        ui_toast("recording to %s/tracks", fs_home());
    } else {
        ui_toast("cannot create the track file");
    }
}

/* Acts on a key. fix says whether (gps_lat, gps_lon) is a valid position. */
static void handle_key(int k, bool fix, double gps_lat, double gps_lon)
{
    if (k == K_UP || k == K_DOWN || k == K_LEFT || k == K_RIGHT) {
        map_pan(k, view_zi, &view_lat, &view_lon);
        follow = false;
    } else if (k == '+' || k == '=' || k == 'i') {
        view_zi = MIN(view_zi + 1, MAP_ZOOMS - 1);
    } else if (k == '-' || k == 'o') {
        view_zi = MAX(view_zi - 1, 0);
    } else if (k == 'c' || k == K_OK) {           /* centre on us and follow */
        if (fix) {
            view_lat = gps_lat;
            view_lon = gps_lon;
            follow = true;
            if (view_zi < CLOSE_ZOOM)
                view_zi = GPS_ZOOM;
        } else {
            ui_toast(cfg.gps_on ? "no GPS fix yet" : "GPS is off (SETUP > GPS)");
        }
    } else if (k == 'w') {                        /* whole world */
        view_zi = 0;
        view_lat = WORLD_LAT;
        view_lon = WORLD_LON;
        follow = false;
    } else if (k == 'g') {
        if (goto_place(&view_lat, &view_lon, &view_zi))
            follow = false;
    } else if (k == 'r') {
        toggle_track(fix);
    } else if (k == 'k') {
        map_marks_add(view_lat, view_lon);
    } else if (k == 'j') {
        if (map_marks_pick(&view_lat, &view_lon)) {
            follow = false;
            if (view_zi < CLOSE_ZOOM)
                view_zi = GPS_ZOOM;
        }
    } else if (k == 'x') {                        /* delete the mark under the centre */
        map_marks_delete_at(view_lat, view_lon);
    } else if (k == '?' || k == 'h') {
        show_help();
    } else if (k == 'p') {
        show_info();
    } else if (k == K_TOUCH) {                    /* tap: centre there */
        double dlon = (in_tx - (map_x0 + map_x1) / 2)
                      / (double)(map_zooms[view_zi] * MAX(cos(view_lat * DEG2RAD), 0.2));
        view_lat = CLAMP(view_lat - (in_ty - (map_y0 + map_y1) / 2) / (double)map_zooms[view_zi], -LAT_LIMIT,
                         LAT_LIMIT);
        view_lon += dlon;
        follow = false;
    }
}

/* The MAP app. Comes back when the user leaves; the tile cache is freed, the view is kept. */
void app_map(void)
{
    double gps_lat = 0, gps_lon = 0;              /* the last fix; valid when `fix` is (or was) true */
    follow = false;
    map_rescan();
    map_marks_init();
    if (view_zi < 0) {                            /* first time: where we are, or the world */
        if (map_gps(&view_lat, &view_lon)) {
            view_zi = GPS_ZOOM;
            follow = true;
        } else {
            view_zi = 0;
        }
    } else if (map_gps(&gps_lat, &gps_lon)
               && map_dist(view_lat, view_lon, gps_lat, gps_lon, NULL) < FOLLOW_NEAR_KM) {
        follow = true;
    }
    bool redraw = true;
    last_gx = last_gy = -1;
    for (;;) {
        bool fix = map_gps(&gps_lat, &gps_lon);
        if (follow && fix) {
            view_lat = gps_lat;
            view_lon = gps_lon;
        }
        if (redraw || position_moved(fix, gps_lat, gps_lon)) {
            draw_view(fix, gps_lat, gps_lon);
            redraw = false;
        }
        int k = in_get_ex(IDLE_MS, IN_PINCH);
        if (k == K_NONE)
            continue;
        redraw = true;
        if (IS_BACK(k) || k == K_BKSP)
            break;
        handle_key(k, fix, gps_lat, gps_lon);
    }
    map_release();
}
