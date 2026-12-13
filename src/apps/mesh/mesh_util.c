/* BlackDeck - MESH app: small helpers shared by all its screens.
 *
 * Text for node names, "last heard" ages and distances, the position of this
 * device, the glyph and the signal bars shown next to a node, the test that
 * tells which conversation a stored message belongs to, and the "delete this
 * conversation / this node?" questions asked from more than one screen. */
#include <math.h>
#include "apps/mesh/mesh_app_i.h"

#define EARTH_DIAMETER_KM 12742.0f

/* Display name of node `id`: its long name when known, otherwise "!xxxxxxxx"
 * (the id in hex) written into buf. The result is either the node's own
 * string or buf, so buf must stay alive as long as the result is used. */
const char *meshui_node_label(uint32_t id, char *buf, size_t n)
{
    const mesh_node_t *nd = mesh_node_find(id);

    if (nd && nd->name[0])
        return nd->name;
    snprintf(buf, n, "!%08x", (unsigned)id);
    return buf;
}

/* Write how long ago `heard_ms` (a hal_ms() timestamp) was, in the largest
 * sensible unit: "45s", "12m", "3h", "2d". Each unit is used up to one and a
 * half of the next one (90 s, 90 min, 36 h). */
void meshui_age_text(uint32_t heard_ms, char *buf, size_t n)
{
    uint32_t s = (hal_ms() - heard_ms) / 1000;

    if (s < 90)
        snprintf(buf, n, "%us", (unsigned)s);
    else if (s < 5400)
        snprintf(buf, n, "%um", (unsigned)(s / 60));
    else if (s < 129600)
        snprintf(buf, n, "%uh", (unsigned)(s / 3600));
    else
        snprintf(buf, n, "%ud", (unsigned)(s / 86400));
}

/* Our own position from the GPS, in degrees. Returns false (and leaves the
 * outputs alone) when there is no fix. */
bool meshui_my_pos(float *lat, float *lon)
{
    if (!gps.fix)
        return false;
    *lat = (float)gps.lat;
    *lon = (float)gps.lon;
    return true;
}

/* Great-circle distance in km between two points given in degrees (haversine
 * formula). If `bearing` is not NULL it receives the initial bearing from the
 * first point to the second, in degrees 0..360 clockwise from north. */
float meshui_geo_dist(float la1, float lo1, float la2, float lo2, float *bearing)
{
    float p1 = la1 * MESHUI_DEG2RAD;
    float p2 = la2 * MESHUI_DEG2RAD;
    float dl = (lo2 - lo1) * MESHUI_DEG2RAD;
    float a = sinf((p2 - p1) / 2);
    float b = sinf(dl / 2);
    float h = a * a + cosf(p1) * cosf(p2) * b * b;

    if (bearing) {
        float y = sinf(dl) * cosf(p2);
        float x = cosf(p1) * sinf(p2) - sinf(p1) * cosf(p2) * cosf(dl);
        float br = atan2f(y, x) / MESHUI_DEG2RAD;
        *bearing = br < 0 ? br + 360 : br;
    }
    return EARTH_DIAMETER_KM * asinf(sqrtf(h > 1 ? 1 : h));
}

/* Write a distance compactly: metres below 1 km ("850m"), one decimal below
 * 100 km ("12.4km"), whole kilometres above ("230km"). */
void meshui_dist_text(float km, char *buf, size_t n)
{
    if (km < 1)
        snprintf(buf, n, "%dm", (int)(km * 1000));
    else if (km < 100)
        snprintf(buf, n, "%d.%dkm", (int)km, (int)(km * 10) % 10);
    else
        snprintf(buf, n, "%dkm", (int)km);
}

/* One-cell symbol (UTF-8) for a node kind (NODE_*), shown in the nodes list. */
const char *meshui_kind_glyph(int kind)
{
    switch (kind) {
    case NODE_REPEATER: return "\xE2\x96\xB2";         /* triangle */
    case NODE_ROOM:     return "\xE2\x96\xA0";         /* square */
    case NODE_SENSOR:   return "+";
    default:            return "\xE2\x80\xA2";         /* bullet */
    }
}

/* Signal strength of a node as 0..4 bars, from the SNR (dB) of its last packet. */
int meshui_signal_bars(const mesh_node_t *n)
{
    if (n->snr >= 5)
        return 4;
    if (n->snr >= 0)
        return 3;
    if (n->snr >= -8)
        return 2;
    if (n->snr >= -15)
        return 1;
    return 0;
}

/* Draw four rising bars, the first `bars` of them in colour `on` and the rest
 * in `off`, in the text cells starting at (col, row). */
void meshui_bars_draw(int col, int row, int bars, color_t on, color_t off)
{
    enum { N_BARS = 4, BAR_W = 3, BAR_PITCH = 5 };     /* pixels */
    int x = OX + col * FW;
    int y = row * FH;

    for (int i = 0; i < N_BARS; i++) {
        int h = 3 + i * (FH - 5) / 3;                  /* from 3 px up to the cell height minus 2 */
        gfx_fill(x + i * BAR_PITCH, y + FH - 2 - h, BAR_W, h, i < bars ? on : off);
    }
    gfx_dirty(x, y, N_BARS * BAR_PITCH, FH);
}

/* True if stored message m belongs to conversation c: for a direct chat the
 * other party (recipient of our messages, sender of theirs) must be the peer;
 * for a channel the message must be a broadcast on that channel. */
bool meshui_in_conv(const mesh_msg_t *m, const meshui_conv_t *c)
{
    if (c->dm)
        return (m->flags & MSG_DM) && ((m->flags & MSG_OUT) ? m->to : m->from) == c->peer;
    return !(m->flags & MSG_DM) && m->chan == c->chan;
}

/* Ask, then delete every message of conversation c (the channel or the node
 * itself stays). Returns true if the conversation was deleted. */
bool meshui_conv_delete(const meshui_conv_t *c)
{
    uint32_t peer = c->dm ? c->peer : MESH_BROADCAST;
    int count = mesh_conv_count(peer, c->chan);
    char label[MESHUI_LABEL_BUF];
    bool yes;

    if (!count) {
        ui_toast("no messages to delete");
        return false;
    }
    if (c->dm) {
        yes = ui_confirm("Delete the chat with %.30s?\n%d message%s will be erased.",
                         meshui_node_label(c->peer, label, sizeof label), count, count == 1 ? "" : "s");
    } else {
        const mesh_proto_t *p = mesh_proto();

        const char *name = p ? p->chan_name(c->chan) : "";
        yes = ui_confirm("Delete the history of #%.30s?\n%d message%s will be erased.",
                         name[0] == '#' ? name + 1 : name, count, count == 1 ? "" : "s");
    }
    if (!yes)
        return false;
    ui_busy("Deleting...");                  /* the message log is rewritten: a moment on the device */
    mesh_conv_delete(peer, c->chan);
    ui_toast("conversation deleted");
    return true;
}

/* Ask, then delete node `id` from the node table (its direct chat is kept).
 * Returns true if the node was deleted. */
bool meshui_node_delete(uint32_t id)
{
    char label[MESHUI_LABEL_BUF];
    const mesh_node_t *nd = mesh_node_find(id);

    if (!nd)
        return false;
    if (!ui_confirm("Delete %s %.30s?\nIt comes back when it is heard again.", nd->fav ? "contact" : "node",
                    meshui_node_label(id, label, sizeof label)))
        return false;
    if (!mesh_node_delete(id))               /* gone while the question was up */
        return false;
    ui_toast("node deleted");
    return true;
}
