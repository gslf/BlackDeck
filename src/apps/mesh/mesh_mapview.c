/* BlackDeck - MESH app: the mesh map.
 *
 * Draws the shared vector map (apps/map/map.c) with the mesh on top of it:
 * every node that reported a position, range rings around our own position
 * and a line to the selected node. The bottom bar shows the selected node's
 * distance, bearing, SNR and age; Enter opens a direct chat with it. */
#include <math.h>
#include "apps/mesh/mesh_app_i.h"

#define E7_TO_DEG       1e-7                 /* node positions are stored in degrees * 1e7 */
#define MAP_POLL_MS     600                  /* redraw period: follows the GPS and blinks our marker */
#define ZOOM_START      8                    /* zoom index used until the nodes tell otherwise */
#define ZOOM_NODES      6                    /* without a fix: zoom when centred on the known nodes */
#define ZOOM_RINGS_MIN  6                    /* range rings (and a blinking "me") from this zoom up */
#define ZOOM_TAGS_MIN   5                    /* node tags are drawn from this zoom up */
#define WORLD_LAT       20.0                 /* centre of the whole-world view */
#define WORLD_LON       10.0
#define TAP_RADIUS_PX   30                   /* a tap selects the nearest node within this distance */

/* State of the map view between frames. */
typedef struct {
    double   lat, lon;                       /* centre of the map, degrees */
    int      zoom;                           /* index in map_zooms[] */
    uint32_t sel;                            /* id of the selected node, 0 = none */
    bool     follow;                         /* keep the map centred on our GPS position */
} mapview_t;

/* Draw the marker of a node at pixel (x, y): triangle = repeater, square =
 * room, plus = sensor, diamond = everything else. Markers too close to the
 * edge of the map area are skipped so they never cross its border. */
static void map_marker(int x, int y, int kind, color_t c)
{
    if (x < map_x0 + 3 || x > map_x1 - 3 || y < map_y0 + 3 || y > map_y1 - 3)
        return;
    if (kind == NODE_REPEATER) {
        gfx_line(x, y - 3, x - 3, y + 2, c);
        gfx_line(x, y - 3, x + 3, y + 2, c);
        gfx_line(x - 3, y + 2, x + 3, y + 2, c);
    } else if (kind == NODE_ROOM) {
        gfx_rect(x - 2, y - 2, 5, 5, c);
    } else if (kind == NODE_SENSOR) {
        gfx_line(x - 3, y, x + 3, y, c);
        gfx_line(x, y - 3, x, y + 3, c);
    } else {
        gfx_line(x, y - 3, x + 3, y, c);
        gfx_line(x + 3, y, x, y + 3, c);
        gfx_line(x, y + 3, x - 3, y, c);
        gfx_line(x - 3, y, x, y - 3, c);
    }
}

/* Draw one frame: the base map centred on (lat, lon) at zoom index zi, then
 * the mesh on top: range rings around us, the nodes (brighter the fewer hops
 * away), a line from us to the selected node sel_id, and our own position.
 * `blink` alternates between frames; at close zooms our marker blinks with it. */
static void map_draw(double lat, double lon, int zi, uint32_t sel_id, bool blink)
{
    double self_lat = 0, self_lon = 0;
    bool have_self = map_gps(&self_lat, &self_lon);
    int sx = 0, sy = 0;                      /* our position in pixels */

    map_set(lat, lon, zi);
    map_base();
    if (have_self) {
        map_xy(self_lat, self_lon, &sx, &sy);
        if (zi >= ZOOM_RINGS_MIN) {
            for (int i = 1; i <= 3; i++)     /* three rings, one scale-bar length apart */
                map_ring(sx, sy, (int)(map_bar_km() * i / map_kmpp()), map_mix(T.bg, T.hi, 3));
        }
    }
    for (int i = 0; i < mesh_node_count(); i++) {
        const mesh_node_t *n = mesh_node_at(i);
        int x, y;
        bool sel;
        color_t c;

        if (!n->has_pos)
            continue;
        map_xy(n->lat_e7 * E7_TO_DEG, n->lon_e7 * E7_TO_DEG, &x, &y);
        sel = n->id == sel_id;
        c = sel ? T.hi : map_mix(T.bg, T.fg, n->hops == 0 ? 8 : n->hops == 1 ? 6 : 4);
        if (sel && have_self)
            map_line(sx, sy, x, y, map_mix(T.bg, T.hi, 4));
        map_marker(x, y, n->kind, c);
        /* the tag goes right of the marker, if a 5-character tag still fits inside the map area */
        if ((zi >= ZOOM_TAGS_MIN || sel) && x > map_x0 && x < map_x1 - 6 * 5 && y > map_y0 + 2 &&
            y < map_y1 - 12)
            gfx_text(x + 6, y - 5, n->tag[0] ? n->tag : "?", c, T.bg);
    }
    if (have_self && (blink || zi < ZOOM_RINGS_MIN))
        map_cross(sx, sy, T.hi);
    map_frame();
}

/* Choose the first view. Centre on the node `focus` if it has a position,
 * else on our GPS fix (and keep following it), else on the average of the
 * known node positions, else show the whole world. Then pick the closest zoom
 * that still shows every positioned node. */
static void mapview_start(mapview_t *v, uint32_t focus)
{
    const mesh_node_t *f = focus ? mesh_node_find(focus) : NULL;
    double la, lo;
    float span = 0;                          /* half-size of the area to show, in degrees of latitude */

    v->zoom = ZOOM_START;
    v->sel = focus;
    v->lat = WORLD_LAT;
    v->lon = WORLD_LON;
    v->follow = true;
    if (f && f->has_pos) {
        v->lat = f->lat_e7 * E7_TO_DEG;
        v->lon = f->lon_e7 * E7_TO_DEG;
        v->follow = false;
    } else if (map_gps(&la, &lo)) {
        v->lat = la;
        v->lon = lo;
    } else {                                 /* no fix: centre on what we know, or show the world */
        int cnt = 0;
        double sum_lat = 0, sum_lon = 0;

        for (int i = 0; i < mesh_node_count(); i++) {
            const mesh_node_t *n = mesh_node_at(i);
            if (n->has_pos) {
                sum_lat += n->lat_e7 * E7_TO_DEG;
                sum_lon += n->lon_e7 * E7_TO_DEG;
                cnt++;
            }
        }
        if (cnt) {
            v->lat = sum_lat / cnt;
            v->lon = sum_lon / cnt;
            v->zoom = ZOOM_NODES;
        } else {
            v->zoom = 0;
        }
        v->follow = false;
    }

    /* closest zoom that still shows every positioned node */
    for (int i = 0; i < mesh_node_count(); i++) {
        const mesh_node_t *n = mesh_node_at(i);
        float dlon;

        if (!n->has_pos)
            continue;
        dlon = fabsf((float)(n->lon_e7 * E7_TO_DEG - v->lon));
        if (dlon > 180)
            dlon = 360 - dlon;               /* the short way round the globe */
        /* the screen is wider than tall, so latitude counts 1.45 times;
         * degrees of longitude shrink with cos(latitude) */
        span = MAX(span, MAX(fabsf((float)(n->lat_e7 * E7_TO_DEG - v->lat)) * 1.45f,
                             dlon * cosf((float)v->lat * MESHUI_DEG2RAD)));
    }
    if (span > 0)
        v->zoom = map_fit(v->lat, v->lon, span);
}

/* Text for the bottom bar: the selected node s (name, distance and bearing
 * from us when both positions are known, SNR, age) or the key help when no
 * node is selected. */
static void mapview_info(const mesh_node_t *s, char *info, size_t size)
{
    char dist[16], age[8], label[MESHUI_LABEL_BUF];
    double la, lo;

    if (!s) {
        snprintf(info, size, "+-:zoom n:next node c:me enter:chat");
        return;
    }
    meshui_age_text(s->heard_ms, age, sizeof age);
    if (s->has_pos && map_gps(&la, &lo)) {
        float bearing;
        float km = map_dist(la, lo, s->lat_e7 * E7_TO_DEG, s->lon_e7 * E7_TO_DEG, &bearing);

        map_dist_text(km, dist, sizeof dist);
        snprintf(info, size, "%.12s %s %03d\xC2\xB0 %ddB %s", meshui_node_label(s->id, label, sizeof label),
                 dist, (int)bearing, s->snr, age);
    } else {
        snprintf(info, size, "%.14s %s %ddB %s", meshui_node_label(s->id, label, sizeof label),
                 s->has_pos ? "" : "no position", s->snr, age);
    }
}

/* Select the next node (in table order, wrapping around) that has a position
 * and centre the map on it. Does nothing if no node has one. */
static void mapview_next_node(mapview_t *v)
{
    int cnt = mesh_node_count();
    int start = -1;                          /* table index of the current selection */

    for (int i = 0; i < cnt; i++) {
        if (mesh_node_at(i)->id == v->sel)
            start = i;
    }
    for (int i = 1; i <= cnt; i++) {
        const mesh_node_t *n = mesh_node_at((start + i + cnt) % cnt);
        if (n->has_pos) {
            v->sel = n->id;
            v->lat = n->lat_e7 * E7_TO_DEG;
            v->lon = n->lon_e7 * E7_TO_DEG;
            v->follow = false;
            break;
        }
    }
}

/* A tap at pixel (in_tx, in_ty): select the nearest node within TAP_RADIUS_PX,
 * if any. Uses the projection of the frame that is on screen. */
static void mapview_tap(mapview_t *v)
{
    int best = TAP_RADIUS_PX * TAP_RADIUS_PX;          /* squared distance of the best candidate */

    for (int i = 0; i < mesh_node_count(); i++) {
        const mesh_node_t *n = mesh_node_at(i);
        int x, y, d2;

        if (!n->has_pos)
            continue;
        map_xy(n->lat_e7 * E7_TO_DEG, n->lon_e7 * E7_TO_DEG, &x, &y);
        d2 = (x - in_tx) * (x - in_tx) + (y - in_ty) * (y - in_ty);
        if (d2 < best) {
            best = d2;
            v->sel = n->id;
        }
    }
}

/* Run the mesh map until the user goes back. `focus` is the id of a node to
 * select and centre on, or 0 to start from our own position.
 * Keys: arrows pan, + - (or i o) zoom, n / tab next node, c centre on me,
 * w whole world, enter chat with the selected node, tap selects a node. */
void meshui_map_view(uint32_t focus)
{
    mapview_t v;
    double la, lo;

    map_rescan();
    mapview_start(&v, focus);

    for (uint32_t frame = 0;; frame++) {
        char info[80] = "";
        const mesh_node_t *s;
        int k;

        if (v.follow && map_gps(&la, &lo)) {
            v.lat = la;
            v.lon = lo;
        }
        s = v.sel ? mesh_node_find(v.sel) : NULL;
        mapview_info(s, info, sizeof info);
        ui_frame("MESH MAP", info);
        map_draw(v.lat, v.lon, v.zoom, v.sel, frame & 1);

        k = in_get_ex(MAP_POLL_MS, IN_PINCH);
        if (k == K_NONE)
            continue;
        if (IS_BACK(k) || k == K_BKSP)
            break;
        if (k == K_UP || k == K_DOWN || k == K_LEFT || k == K_RIGHT) {
            map_pan(k, v.zoom, &v.lat, &v.lon);
            v.follow = false;
        } else if (k == '+' || k == '=' || k == 'i') {
            v.zoom = MIN(v.zoom + 1, MAP_ZOOMS - 1);
        } else if (k == '-' || k == 'o') {
            v.zoom = MAX(v.zoom - 1, 0);
        } else if (k == 'c') {
            if (map_gps(&la, &lo)) {
                v.lat = la;
                v.lon = lo;
                v.follow = true;
            } else {
                ui_toast("no GPS fix (SETUP > GPS)");
            }
        } else if (k == 'w') {
            v.zoom = 0;
            v.lat = WORLD_LAT;
            v.lon = WORLD_LON;
            v.follow = false;
        } else if (k == 'n' || k == K_TAB) {
            mapview_next_node(&v);
        } else if ((k == K_ENTER || k == K_OK) && s && mesh_proto() && mesh_proto()->can_dm(s)) {
            meshui_chat((meshui_conv_t){ true, s->id, 0 });
        } else if (k == K_TOUCH) {
            mapview_tap(&v);
        }
    }
    map_release();
}
