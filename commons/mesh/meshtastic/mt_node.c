/* BlackDeck - Meshtastic module: who we are and where we are - the NODEINFO and POSITION ports.
 *
 * NodeInfoModule.cpp: a User message, first broadcast 30 s after start (want_response), then every
 * 3 h; replies only when no node info went out in the last 10 min and at most once per 12 h per
 * asking node.
 * PositionModule.cpp: a Position message, broadcast every 60 min, or after 100 m when the last one
 * is 5 min old; replies at most every 3 min; 13 bits of precision on the default (public key)
 * channel. */
#include "mesh/meshtastic/mt_i.h"

/* Field numbers of the User message (mesh.proto). */
enum {
    USER_ID = 1, USER_LONG_NAME = 2, USER_SHORT_NAME = 3, USER_MACADDR = 4, USER_HW_MODEL = 5,
    USER_ROLE = 7, USER_PUBLIC_KEY = 8, USER_IS_UNMESSAGABLE = 9
};
/* Config.DeviceConfig.Role values that change how we list a node. */
enum { ROLE_ROUTER = 2, ROLE_REPEATER = 4, ROLE_SENSOR = 6, ROLE_ROUTER_LATE = 11 };

/* Field numbers of the Position message (mesh.proto). */
enum {
    POS_LATITUDE_I = 1, POS_LONGITUDE_I = 2, POS_ALTITUDE = 3, POS_TIME = 4, POS_LOCATION_SOURCE = 5,
    POS_PRECISION_BITS = 23
};
#define LOC_INTERNAL        2                /* Position.LocSource: our own GPS */
#define POS_PRECISION_PUBLIC 13              /* bits of latitude / longitude sent on a public channel */
#define POS_PRECISION_FULL  32

#define USER_NAME_MAX  64                    /* bytes of a received long name we look at */
#define USER_SHORT_MAX 8                     /* ... and of a short name */
#define LAT_MAX_E7  900000000                /* 90 degrees * 1e7 */
#define LON_MAX_E7  1800000000               /* 180 degrees * 1e7 */

/* ------------------------------------------------------------------ node info */

/* Our names as we announce them. ln (MT_LONG_NAME_MAX bytes): the device name, else "Meshtastic"
 * and the last 4 hex digits of our node number. sn (MT_SHORT_NAME_MAX bytes): the configured short
 * name (up to 4 characters), else those 4 hex digits. */
void mt_own_names(char *ln, char *sn)
{
    size_t n = 0;
    if (mesh_self.name && mesh_self.name[0])
        mt_put_text(ln, MT_LONG_NAME_MAX, (const uint8_t *)mesh_self.name, (int)strlen(mesh_self.name));
    else
        snprintf(ln, MT_LONG_NAME_MAX, "Meshtastic %04x", (unsigned)(mt_s.me & 0xFFFF));
    while (n < 4 && mcfg.short_name[n])
        n++;
    if (n) {
        memcpy(sn, mcfg.short_name, n);
        sn[n] = 0;
    } else {
        snprintf(sn, MT_SHORT_NAME_MAX, "%04x", (unsigned)(mt_s.me & 0xFFFF));
    }
}

/* NodeInfoModule::sendOurNodeInfo() / allocReply(): send our User message to `to` on channel `chan`.
 * req != NULL: it is a reply to that request, which reached us over req_hops hops.
 * shorter: allow it 1 min (instead of 10) after the previous one.
 * False if it was held back or could not be sent. */
bool mt_send_nodeinfo(uint32_t to, bool want_response, int chan, const mt_hdr_t *req, int req_hops,
                      bool shorter)
{
    uint32_t now = hal_ms();
    if (mt_s.ni_sent && !mt_due(now, mt_s.ni_last + (shorter ? MT_NODEINFO_SHORT_MS : MT_NODEINFO_QUIET_MS)))
        return false;
    uint8_t user[120];
    char id[12], sn[MT_SHORT_NAME_MAX], ln[MT_LONG_NAME_MAX];
    mt_pbw_t w = { user, 0, sizeof user, false };
    snprintf(id, sizeof id, "!%08x", (unsigned)mt_s.me);
    mt_own_names(ln, sn);
    mt_pbw_bytes(&w, USER_ID, id, strlen(id));
    mt_pbw_bytes(&w, USER_LONG_NAME, ln, strlen(ln));
    mt_pbw_bytes(&w, USER_SHORT_NAME, sn, strlen(sn));
    mt_pbw_bytes(&w, USER_MACADDR, mesh_self.mac, 6);
    mt_pbw_u(&w, USER_HW_MODEL, MT_HW_MODEL_T_DECK); /* role CLIENT = 0 is the default, not encoded */
    mt_pbw_bytes(&w, USER_PUBLIC_KEY, mesh_self.x_pub, 32);
    mt_pbw_u(&w, USER_IS_UNMESSAGABLE, 0);   /* false, explicitly present */
    if (w.ovf)
        return false;
    mt_out_t o = { .to = to, .port = MT_PORT_NODEINFO, .payload = user, .plen = w.n, .chan = (uint8_t)chan,
                   .hop_limit = mt_cfg_hops(), .want_response = want_response };
    if (req) {                               /* setReplyTo() */
        o.request_id = req->id;
        o.hop_limit = mt_resp_hops(req, req_hops);
        o.want_ack = o.reliable = req->want_ack;
    } else if (mt_s.ni_prev_id) {
        mt_txq_cancel(mt_s.me, mt_s.ni_prev_id);     /* an older broadcast still waiting is now stale */
    }
    uint32_t pkt_id = mt_tx_data(&o);
    if (!pkt_id)
        return false;
    if (!req)
        mt_s.ni_prev_id = pkt_id;
    mt_s.ni_sent = true;
    mt_s.ni_last = now;
    return true;
}

/* A User message arrived from node n on channel `chan`: take its names, role and public key. */
void mt_on_nodeinfo(mesh_node_t *n, const mt_data_t *d, int chan)
{
    mt_pbr_t r = { d->payload, d->payload + d->plen };
    mt_pbf_t f;
    const uint8_t *long_name = NULL, *short_nm = NULL, *key = NULL;
    uint32_t long_len = 0, short_len = 0, key_len = 0, role = 0;
    int rc;
    while ((rc = mt_pb_next(&r, &f)) > 0) {
        if (f.field == USER_LONG_NAME && f.wt == MT_WT_BYTES) {
            long_name = f.data;
            long_len = f.len;
        } else if (f.field == USER_SHORT_NAME && f.wt == MT_WT_BYTES) {
            short_nm = f.data;
            short_len = f.len;
        } else if (f.field == USER_ROLE && f.wt == MT_WT_VARINT) {
            role = (uint32_t)f.val;
        } else if (f.field == USER_PUBLIC_KEY && f.wt == MT_WT_BYTES) {
            key = f.data;
            key_len = f.len;
        }
    }
    if (rc < 0)
        return;
    /* NodeDB::updateUser(): never replace a key we already hold, and ignore a user claiming ours */
    if (key_len == 32 && !memcmp(key, mesh_self.x_pub, 32))
        return;
    if (n->has_key && (key_len != 32 || memcmp(key, n->key, 32)))
        return;
    if (key_len == 32) {
        memcpy(n->key, key, 32);
        n->has_key = 1;
    }
    if (long_name)
        mt_put_text(n->name, sizeof n->name, long_name, (int)MIN(long_len, (uint32_t)USER_NAME_MAX));
    if (short_nm)
        mt_put_text(n->tag, sizeof n->tag, short_nm, (int)MIN(short_len, (uint32_t)USER_SHORT_MAX));
    n->kind = (role == ROLE_ROUTER || role == ROLE_REPEATER || role == ROLE_ROUTER_LATE) ? NODE_REPEATER
            : role == ROLE_SENSOR ? NODE_SENSOR : NODE_CHAT;
    n->proto[1] = (uint32_t)chan;            /* the channel we know this node on (see mt_tx_data) */
}

/* Periodic work: the node info broadcast, when it is due. */
void mt_nodeinfo_tick(uint32_t now)
{
    if (!mt_due(now, mt_s.ni_next))
        return;
    /* The firmware simply skips a broadcast that falls in the 10 min after a reply and waits 3 h for the
     * next; we try again when that window closes, or two nodes started together stay strangers. */
    if (mt_s.ni_sent && !mt_due(now, mt_s.ni_last + MT_NODEINFO_QUIET_MS)) {
        mt_s.ni_next = mt_s.ni_last + MT_NODEINFO_QUIET_MS;
    } else {
        if (!mt_duty_over(MT_DUTY_HALF) && mt_send_nodeinfo(MESH_BROADCAST, mt_s.ni_first, 0, NULL, 0, false))
            mt_s.ni_first = false;
        mt_s.ni_next = now + MT_NODEINFO_EVERY_MS;
    }
}

/* ------------------------------------------------------------------ position */

/* Send our Position to `to` on channel `chan`, if we have a fix and may share it.
 * req != NULL: it is a reply to that request, which reached us over req_hops hops. */
bool mt_send_position(uint32_t to, int chan, const mt_hdr_t *req, int req_hops)
{
    int32_t lat, lon;
    int alt = 0;
    if (!mesh_my_pos(&lat, &lon, &alt) || (lat == 0 && lon == 0))
        return false;
    uint32_t prec = mt_chan_is_public(chan) ? POS_PRECISION_PUBLIC : POS_PRECISION_FULL;
    uint32_t la = (uint32_t)lat, lo = (uint32_t)lon;
    if (prec < POS_PRECISION_FULL) {         /* PositionModule: keep the top bits, centre of the cell */
        uint32_t mask = UINT32_MAX << (32 - prec);
        la = (la & mask) + (1u << (31 - prec));
        lo = (lo & mask) + (1u << (31 - prec));
    }
    uint8_t pos[48];
    mt_pbw_t w = { pos, 0, sizeof pos, false };
    mt_pbw_f32(&w, POS_LATITUDE_I, la);
    mt_pbw_f32(&w, POS_LONGITUDE_I, lo);
    mt_pbw_u(&w, POS_ALTITUDE, (uint64_t)(int64_t)alt);
    if (mesh_now())
        mt_pbw_f32(&w, POS_TIME, mesh_now());
    mt_pbw_u(&w, POS_LOCATION_SOURCE, LOC_INTERNAL);
    mt_pbw_u(&w, POS_PRECISION_BITS, prec);
    if (w.ovf)
        return false;
    mt_out_t o = { .to = to, .port = MT_PORT_POSITION, .payload = pos, .plen = w.n, .chan = (uint8_t)chan,
                   .hop_limit = mt_cfg_hops() };
    if (req) {
        o.request_id = req->id;
        o.hop_limit = mt_resp_hops(req, req_hops);
        o.want_ack = o.reliable = req->want_ack;
    }
    if (!mt_tx_data(&o))
        return false;
    if (!req) {                              /* a broadcast: remember it for the "smart" rule */
        mt_s.pos_sent = true;
        mt_s.pos_last = hal_ms();
        mt_s.pos_lat = lat;
        mt_s.pos_lon = lon;
    }
    return true;
}

/* A Position message arrived from node n: store a plausible latitude / longitude / altitude. */
void mt_on_position(mesh_node_t *n, const mt_data_t *d)
{
    mt_pbr_t r = { d->payload, d->payload + d->plen };
    mt_pbf_t f;
    bool has_lat = false, has_lon = false;
    int32_t lat = 0, lon = 0, alt = 0;
    int rc;
    while ((rc = mt_pb_next(&r, &f)) > 0) {
        if (f.field == POS_LATITUDE_I && f.wt == MT_WT_FIXED32) {
            lat = (int32_t)(uint32_t)f.val;
            has_lat = true;
        } else if (f.field == POS_LONGITUDE_I && f.wt == MT_WT_FIXED32) {
            lon = (int32_t)(uint32_t)f.val;
            has_lon = true;
        } else if (f.field == POS_ALTITUDE && f.wt == MT_WT_VARINT) {
            alt = (int32_t)(uint32_t)f.val;
        }
    }
    if (rc < 0 || !has_lat || !has_lon || (lat == 0 && lon == 0))
        return;
    if (lat < -LAT_MAX_E7 || lat > LAT_MAX_E7 || lon < -LON_MAX_E7 || lon > LON_MAX_E7)
        return;
    n->lat_e7 = lat;
    n->lon_e7 = lon;
    n->alt_m = (int16_t)CLAMP(alt, -32768, 32767);
    n->has_pos = 1;
}

/* Distance in metres between two positions given in degrees * 1e7 (flat-earth approximation, good
 * enough for the 100 m rule); capped at 1000 km. */
static uint32_t dist_m(int32_t la1, int32_t lo1, int32_t la2, int32_t lo2)
{
    /* cos(latitude) from its Taylor series; 0.0174... = pi / 180 */
    double x = (double)la1 * 1e-7 * 0.017453292519943295;
    double c = 1 - x * x / 2 + x * x * x * x / 24;
    /* 0.0111195 m per 1e-7 degree of latitude */
    double dy = ((double)la2 - (double)la1) * 0.0111195;
    double dx = ((double)lo2 - (double)lo1) * 0.0111195 * c;
    double d2 = dx * dx + dy * dy;
    double r = d2 > 1 ? d2 : 1;
    if (d2 >= 1e12)
        return 1000000;
    for (int i = 0; i < 48; i++)             /* sqrt without libm (Newton's method) */
        r = (r + d2 / r) / 2;
    return (uint32_t)r;
}

/* Periodic work: every 5 s see whether a position broadcast is due (never sent, 60 min old, or
 * 5 min old and we moved 100 m), provided the channel is quiet and the duty cycle allows it. */
void mt_position_tick(uint32_t now)
{
    if (!mt_due(now, mt_s.pos_check))
        return;
    int32_t lat, lon;
    int alt;
    mt_s.pos_check = now + MT_POS_CHECK_MS;
    if (mt_due(now, mt_s.t_start + MT_POS_FIRST_MS) && !mt_duty_over(MT_DUTY_HALF) &&
        mesh_chan_util() < MT_UTIL_POLITE && mesh_my_pos(&lat, &lon, &alt)) {
        if (!mt_s.pos_sent || mt_due(now, mt_s.pos_last + MT_POS_EVERY_MS) ||
            (mt_due(now, mt_s.pos_last + MT_POS_SMART_MS) &&
             dist_m(mt_s.pos_lat, mt_s.pos_lon, lat, lon) >= MT_POS_SMART_M))
            mt_send_position(MESH_BROADCAST, 0, NULL, 0);
    }
}
