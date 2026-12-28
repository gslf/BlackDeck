/* BlackDeck - MeshCore module: adverts.
 *
 * An advert is how a node makes itself known: its public key, a timestamp, a
 * signature and a little application data (type, optional position, name).
 *
 *   ADVERT   pub[32] ts[4 LE] sig[64] appdata[<=32]; sig = Ed25519(pub || ts || appdata)
 *            appdata = flags [lat i32 LE, lon i32 LE (deg*1e6) if 0x10] [u16 if 0x20] [u16 if 0x40]
 *                      [name if 0x80]
 *            flags low nibble: 1 chat, 2 repeater, 3 room server, 4 sensor
 *
 * We flood our own advert shortly after start, every 12 hours and on request;
 * adverts we hear create or refresh the entry of the sender in the core's node
 * list (a node id is the first 4 bytes of the public key, big-endian).
 * nd->proto[0] holds the timestamp of the last advert accepted from a node.
 */
#include "mesh/meshcore/mc_i.h"

/* positions: adverts carry degrees * 1e6, the node list degrees * 1e7 */
#define MC_POS_SCALE   10
#define MC_LAT_MAX_E6  90000000
#define MC_LON_MAX_E6  180000000

/* Build and sign our advert, send it after delay_ms and schedule the next periodic one.
 * flood: through the whole mesh; otherwise "zero hop", heard by direct neighbours only
 * (a direct packet with an empty path, which no repeater forwards). */
void mc_send_advert(int delay_ms, bool flood)
{
    uint8_t pl[MC_ADV_HDR + MC_ADV_DATA], msg[MC_ADV_SIGNED + MC_ADV_DATA], app[MC_ADV_DATA];
    int32_t lat, lon;
    int alt, n = 1;                          /* n: appdata bytes so far (the flags byte) */
    const char *name = mesh_self.name ? mesh_self.name : "";
    app[0] = MC_ADV_TYPE_CHAT;
    if (mesh_my_pos(&lat, &lon, &alt)) {
        app[0] |= MC_ADV_MASK_LOC;
        mc_wr32le(app + n, (uint32_t)(lat / MC_POS_SCALE));
        n += 4;
        mc_wr32le(app + n, (uint32_t)(lon / MC_POS_SCALE));
        n += 4;
    }
    size_t nl = mc_utf8_prefix(name, (size_t)(MC_ADV_DATA - n));
    if (nl) {
        app[0] |= MC_ADV_MASK_NAME;
        memcpy(app + n, name, nl);
        n += (int)nl;
    }
    uint32_t ts = mc_next_ts();
    /* signed message: pub || ts || appdata ; payload: pub || ts || sig || appdata */
    memcpy(msg, mesh_self.ed_pub, MC_PUB_LEN);
    mc_wr32le(msg + MC_PUB_LEN, ts);
    memcpy(msg + MC_ADV_SIGNED, app, (size_t)n);
    memcpy(pl, msg, MC_ADV_SIGNED);
    bd_ed25519_sign(pl + MC_ADV_SIGNED, msg, (size_t)(MC_ADV_SIGNED + n), mesh_self.ed_pub, mesh_self.ed_prv);
    memcpy(pl + MC_ADV_HDR, app, (size_t)n);
    mc_tx(PT_ADVERT, flood ? RT_FLOOD : RT_DIRECT, 0, pl, pl, MC_ADV_HDR + n, delay_ms, NULL);
    mc_state.next_adv_ms = hal_ms() + MC_ADV_PERIOD_MS;
    mc_state.adv_armed = 1;
}

/* An advert was received: pl = payload (n bytes), h = its packet hash, hops =
 * number of repeaters it went through. Verify it and update the node list. */
void mc_rx_advert(const uint8_t *pl, int n, const uint8_t h[MC_HASH_LEN], int hops, int rssi, int snr)
{
    if (n < MC_ADV_HDR)
        return;
    if (!memcmp(pl, mesh_self.ed_pub, MC_PUB_LEN))
        return;                              /* our own, relayed back */
    if (mc_seen(h))
        return;
    mc_mark(h);
    const uint8_t *app = pl + MC_ADV_HDR;
    int alen = MIN(n - MC_ADV_HDR, MC_ADV_DATA);
    uint32_t ts = mc_rd32le(pl + MC_PUB_LEN), id = mc_rd32be(pl);
    if (id == 0 || id == MESH_BROADCAST)
        return;

    /* cheap rejects before the expensive signature check (same outcome as the stock order) */
    mesh_node_t *nd = mesh_node_find(id);
    bool known = nd && nd->has_key;
    if (known && memcmp(nd->key, pl, MC_PUB_LEN))
        return;                              /* another key with the same 4-byte id: keep the first */
    if (known && ts <= nd->proto[0])
        return;                              /* replay / stale */
    if (alen < 1)
        return;
    int i = 1;                               /* read position in appdata, after the flags byte */
    int32_t lat = 0, lon = 0;
    uint8_t flags = app[0];
    if (flags & MC_ADV_MASK_LOC) {
        if (alen < i + 8)
            return;
        lat = (int32_t)mc_rd32le(app + i);
        lon = (int32_t)mc_rd32le(app + i + 4);
        i += 8;
    }
    if (flags & MC_ADV_MASK_F1)
        i += 2;
    if (flags & MC_ADV_MASK_F2)
        i += 2;
    if (alen <= i || !(flags & MC_ADV_MASK_NAME) || app[i] == 0)
        return;                              /* a name is required */

    uint8_t msg[MC_ADV_SIGNED + MC_ADV_DATA];
    memcpy(msg, pl, MC_ADV_SIGNED);
    memcpy(msg + MC_ADV_SIGNED, app, (size_t)alen);
    if (!bd_ed25519_verify(pl + MC_ADV_SIGNED, msg, (size_t)(MC_ADV_SIGNED + alen), pl))
        return;

    nd = mesh_node_get(id);
    bool is_new = !nd->has_key || memcmp(nd->key, pl, MC_PUB_LEN);     /* not a node we knew */
    if (is_new)
        nd->proto[1] = 0;
    nd->id = id;
    memcpy(nd->key, pl, MC_PUB_LEN);
    nd->has_key = 1;
    nd->proto[0] = ts;
    mc_copy_text(nd->name, sizeof nd->name, (const char *)app + i, (size_t)(alen - i));
    /* short tag: the first two key bytes in hex */
    static const char hex[] = "0123456789ABCDEF";
    nd->tag[0] = hex[pl[0] >> 4];
    nd->tag[1] = hex[pl[0] & 15];
    nd->tag[2] = hex[pl[1] >> 4];
    nd->tag[3] = hex[pl[1] & 15];
    nd->tag[4] = 0;
    switch (flags & MC_ADV_MASK_TYPE) {
    case MC_ADV_TYPE_REPEATER:
        nd->kind = NODE_REPEATER;
        break;
    case MC_ADV_TYPE_ROOM:
        nd->kind = NODE_ROOM;
        break;
    case MC_ADV_TYPE_SENSOR:
        nd->kind = NODE_SENSOR;
        break;
    default:
        nd->kind = NODE_CHAT;
        break;
    }
    if (flags & MC_ADV_MASK_LOC) {
        if (lat >= -MC_LAT_MAX_E6 && lat <= MC_LAT_MAX_E6 && lon >= -MC_LON_MAX_E6 && lon <= MC_LON_MAX_E6) {
            nd->lat_e7 = lat * MC_POS_SCALE;
            nd->lon_e7 = lon * MC_POS_SCALE;
            nd->has_pos = 1;
        }
    }
    mesh_node_heard(nd, rssi, snr, hops);
    mc_time_heard(ts);
    mc_comp_advert(nd, is_new);
}
