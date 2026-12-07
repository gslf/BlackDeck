/* BlackDeck - Meshtastic module: the TRACEROUTE port (RouteDiscovery, TraceRouteModule.cpp).
 *
 * A request is an empty RouteDiscovery sent with want_response and want_ack, channel-encrypted
 * (never PKI) so that the nodes on the way can read and extend it. Every node that reads it pads
 * route / snr with 0xFFFFFFFF / INT8_MIN up to the hops taken, appends the SNR it heard (dB * 4)
 * and, unless it is the addressee, its own number - to route / snr_towards for a request, to
 * route_back / snr_back for a reply (request_id set). The destination answers with the altered
 * request as payload. At most 8 entries per list. */
#include "mesh/meshtastic/mt_i.h"

/* Field numbers of the RouteDiscovery message (mesh.proto). */
enum { RD_ROUTE = 1, RD_SNR_TOWARDS = 2, RD_ROUTE_BACK = 3, RD_SNR_BACK = 4 };

#define DATA_PAYLOAD 2                       /* field number of the payload in a Data message */
#define SNR_VARINT_NEG 10                    /* bytes of a negative int32 encoded as a varint */

/* A decoded RouteDiscovery. */
typedef struct {
    uint32_t route[MT_ROUTE_SIZE];           /* nodes passed on the way to the destination */
    uint32_t back[MT_ROUTE_SIZE];            /* nodes passed on the way back */
    int8_t   snr_towards[MT_ROUTE_SIZE];     /* SNR (dB * 4) heard by each node on the way there */
    int8_t   snr_back[MT_ROUTE_SIZE];        /* ... and on the way back */
    uint8_t  n_route, n_snr_towards, n_back, n_snr_back;     /* entries used in each list */
} route_disc_t;

static uint8_t trace_pkt[MESH_PKT_MAX + 16]; /* a traceroute packet with ourselves added, to relay */
static uint8_t trace_rd[240];                /* an encoded RouteDiscovery */

/* Decode a RouteDiscovery. The repeated fields are accepted packed or one by one.
 * False if it is malformed or a list has more than 8 entries. */
static bool rd_decode(const uint8_t *pl, int plen, route_disc_t *rd)
{
    mt_pbr_t r = { pl, pl + plen }, m;
    mt_pbf_t f;
    int rc;
    memset(rd, 0, sizeof *rd);
    while ((rc = mt_pb_next(&r, &f)) > 0) {
        if (f.field < RD_ROUTE || f.field > RD_SNR_BACK)
            continue;
        bool is_route = f.field == RD_ROUTE || f.field == RD_ROUTE_BACK;
        uint32_t *route = f.field == RD_ROUTE ? rd->route : rd->back;
        int8_t *snr = f.field == RD_SNR_TOWARDS ? rd->snr_towards : rd->snr_back;
        uint8_t *cnt = f.field == RD_ROUTE ? &rd->n_route
                     : f.field == RD_SNR_TOWARDS ? &rd->n_snr_towards
                     : f.field == RD_ROUTE_BACK ? &rd->n_back : &rd->n_snr_back;
        if (f.wt == MT_WT_BYTES) {           /* packed */
            m.p = f.data;
            m.end = f.data + f.len;
            while (m.p < m.end) {
                uint64_t v;
                if (*cnt >= MT_ROUTE_SIZE)
                    return false;
                if (is_route) {              /* fixed32 node numbers */
                    if (m.end - m.p < 4)
                        return false;
                    route[(*cnt)++] = mt_get32(m.p);
                    m.p += 4;
                } else {                     /* int32 varints */
                    if (!mt_pb_varint(&m, &v))
                        return false;
                    snr[(*cnt)++] = (int8_t)CLAMP((int32_t)(uint32_t)v, -128, 127);
                }
            }
        } else if (f.wt == (is_route ? MT_WT_FIXED32 : MT_WT_VARINT)) {
            if (*cnt >= MT_ROUTE_SIZE)
                return false;
            if (is_route)
                route[(*cnt)++] = (uint32_t)f.val;
            else
                snr[(*cnt)++] = (int8_t)CLAMP((int32_t)(uint32_t)f.val, -128, 127);
        } else {
            return false;
        }
    }
    return rc == 0;
}

/* Encode a RouteDiscovery (packed lists, empty ones left out) into buf.
 * Returns its length, -1 if it does not fit in cap bytes. */
static int rd_encode(const route_disc_t *rd, uint8_t *buf, int cap)
{
    mt_pbw_t w = { buf, 0, cap, false };
    for (int k = 0; k < 2; k++) {            /* 0: the way there, 1: the way back */
        const uint32_t *route = k ? rd->back : rd->route;
        const int8_t *snr = k ? rd->snr_back : rd->snr_towards;
        int n_route = k ? rd->n_back : rd->n_route;
        int n_snr = k ? rd->n_snr_back : rd->n_snr_towards;
        int bytes = 0;
        if (n_route) {
            mt_pbw_varint(&w, (uint64_t)(k ? RD_ROUTE_BACK : RD_ROUTE) << 3 | MT_WT_BYTES);
            mt_pbw_varint(&w, (uint64_t)n_route * 4);
            for (int i = 0; i < n_route; i++) {
                for (int b = 0; b < 4; b++)
                    mt_pbw_byte(&w, (uint8_t)(route[i] >> (8 * b)));
            }
        }
        if (n_snr) {
            for (int i = 0; i < n_snr; i++)
                bytes += snr[i] < 0 ? SNR_VARINT_NEG : 1;
            mt_pbw_varint(&w, (uint64_t)(k ? RD_SNR_BACK : RD_SNR_TOWARDS) << 3 | MT_WT_BYTES);
            mt_pbw_varint(&w, (uint64_t)bytes);
            for (int i = 0; i < n_snr; i++)
                mt_pbw_varint(&w, (uint64_t)(int64_t)snr[i]);
        }
    }
    return w.ovf ? -1 : w.n;
}

/* insertUnknownHops() + appendMyIDandSNR(): add ourselves to a RouteDiscovery passing through.
 * towards: it is a request (extend route / snr_towards), else a reply (route_back / snr_back).
 * hops: hops the packet has travelled (-1 unknown); snr_db: SNR we heard it with;
 * to_us: we are the addressee (only the SNR is added, not our number). */
static void rd_alter(route_disc_t *rd, bool towards, int hops, int snr_db, bool to_us)
{
    uint32_t *route = towards ? rd->route : rd->back;
    int8_t *snr = towards ? rd->snr_towards : rd->snr_back;
    uint8_t *n_route = towards ? &rd->n_route : &rd->n_back;
    uint8_t *n_snr = towards ? &rd->n_snr_towards : &rd->n_snr_back;
    if (hops >= 0) {
        /* nodes that relayed without adding themselves (old firmware, other key) */
        for (int d = hops - *n_route; d > 0 && *n_route < MT_ROUTE_SIZE; d--)
            route[(*n_route)++] = MESH_BROADCAST;                            /* unknown hop */
        for (int d = *n_route - *n_snr; d > 0 && *n_snr < MT_ROUTE_SIZE; d--)
            snr[(*n_snr)++] = INT8_MIN;                                      /* unknown SNR */
    }
    if (*n_snr < MT_ROUTE_SIZE)
        snr[(*n_snr)++] = (int8_t)CLAMP(snr_db * 4, -128, 127);
    if (!to_us && *n_route < MT_ROUTE_SIZE)
        route[(*n_route)++] = mt_s.me;
}

/* Copy the Data message in plain[0..n) to out with its payload replaced by pl[0..plen); all other
 * fields are kept byte for byte and in order. Returns the new length, 0 if it does not fit in cap. */
static int data_repayload(const uint8_t *plain, int n, const uint8_t *pl, int plen, uint8_t *out, int cap)
{
    mt_pbr_t r = { plain, plain + n };
    mt_pbw_t w = { out, 0, cap, false };
    mt_pbf_t f;
    bool put = false;                        /* the new payload has been written */
    for (;;) {
        const uint8_t *start = r.p;
        int rc = mt_pb_next(&r, &f);
        if (rc < 0)
            return 0;
        /* the payload goes where field 2 belongs: before the first higher field, or at the end */
        if (!put && (rc == 0 || f.field > DATA_PAYLOAD)) {
            if (plen)
                mt_pbw_bytes(&w, DATA_PAYLOAD, pl, (size_t)plen);
            put = true;
        }
        if (rc == 0)
            break;
        if (f.field == DATA_PAYLOAD)
            continue;                        /* the old payload is dropped */
        for (const uint8_t *q = start; q < r.p; q++)
            mt_pbw_byte(&w, *q);
    }
    return w.ovf ? 0 : w.n;
}

/* The answer to our traceroute arrived: report the two routes to the core. Each SNR list has one
 * entry more than its route (the last hop into the end node); missing ones are INT8_MIN. */
static void trace_done(const route_disc_t *rd)
{
    int8_t snr_fwd[MT_ROUTE_SIZE + 1], snr_back[MT_ROUTE_SIZE + 1];
    for (int i = 0; i <= MT_ROUTE_SIZE; i++) {
        snr_fwd[i] = i < rd->n_snr_towards ? rd->snr_towards[i] : INT8_MIN;
        snr_back[i] = i < rd->n_snr_back ? rd->snr_back[i] : INT8_MIN;
    }
    mt_s.tr_on = false;
    mesh_trace_done(mt_s.tr_to, rd->route, snr_fwd, rd->n_route, rd->back, snr_back, rd->n_back);
}

/* A TRACEROUTE packet was received and decoded (called from mt_handle).
 * Adds ourselves to the RouteDiscovery, then: answers a request addressed to us (rx->replied),
 * completes our own pending traceroute when this is its answer, and for a packet in transit
 * replaces what will be relayed (rx->rpkt / rx->rlen) by the packet with ourselves in it. */
void mt_trace_rx(mt_rx_t *rx)
{
    static route_disc_t rd;
    const mt_hdr_t *h = &rx->h;
    const mt_data_t *d = &rx->d;
    bool for_us = rx->to_us || rx->bc;
    if (!rd_decode(d->payload, d->plen, &rd))
        return;
    /* alterReceivedProtobuf(); a packet from the broker was not heard, so it has no SNR */
    rd_alter(&rd, !d->request_id, rx->hops, rx->src ? 0 : rx->snr_db, rx->to_us);
    int rd_len = rd_encode(&rd, trace_rd, sizeof trace_rd);
    if (rd_len < 0 || rd_len > MT_DATA_MAX)
        return;
    if (rx->to_us) {                         /* the phone app gets the route with the last SNR in it */
        rx->alt_payload = trace_rd;
        rx->alt_plen = rd_len;
    }
    if (for_us && !d->request_id && d->want_response) {      /* TraceRouteModule::allocReply() */
        if (rx->bc && h->hop_limit < h->hop_start) {
            rx->ignored = true;              /* a broadcast request that is not from a direct neighbour */
        } else {
            mt_out_t o = { .to = h->from, .port = MT_PORT_TRACEROUTE, .request_id = h->id,
                           .payload = trace_rd, .plen = rd_len, .chan = (uint8_t)rx->chan,
                           .hop_limit = mt_resp_hops(h, rx->hops),
                           .want_ack = h->want_ack, .reliable = h->want_ack };
            rx->replied = mt_tx_data(&o) != 0;
        }
    } else if (rx->to_us && d->request_id && mt_s.tr_on && h->from == mt_s.tr_to &&
               d->request_id == mt_s.tr_id) {
        trace_done(&rd);
    }
    if (!rx->to_us && !rx->pki) {            /* pass on the packet with ourselves in it */
        uint8_t key[32];
        int klen = mt_chan_key(rx->chan, key);
        int data_len = data_repayload(mt_plain, mt_plain_n, trace_rd, rd_len, trace_pkt + MT_HDR,
                                      MESH_PKT_MAX - MT_HDR);
        if (data_len > 0 && klen >= 0) {
            memcpy(trace_pkt, rx->pkt, MT_HDR);
            mt_ctr_crypt(key, klen, h->from, h->id, trace_pkt + MT_HDR, (size_t)data_len);
            rx->rpkt = trace_pkt;
            rx->rlen = MT_HDR + data_len;
        }
    }
}

/* mesh_proto_t.trace: start a traceroute to a known node. One at a time: false while another is
 * pending (it is forgotten after 90 s). The answer arrives through mesh_trace_done(). */
bool mt_trace_start(uint32_t to)
{
    if (!mt_s.up || to == mt_s.me || to == MESH_BROADCAST || to == 0 || !mesh_node_find(to))
        return false;
    if (mt_s.tr_on && !mt_due(hal_ms(), mt_s.tr_due))
        return false;
    mt_out_t o = { .to = to, .port = MT_PORT_TRACEROUTE, .payload = (const uint8_t *)"", .plen = 0,
                   .hop_limit = mt_cfg_hops(), .want_ack = true, .want_response = true, .reliable = true };
    uint32_t id = mt_tx_data(&o);
    if (!id)
        return false;
    mt_s.tr_on = true;
    mt_s.tr_to = to;
    mt_s.tr_id = id;
    mt_s.tr_due = hal_ms() + MT_TRACE_WAIT_MS;
    mt_txq_flush(hal_ms());
    return true;
}

/* Periodic work: stop waiting for an answer that did not come. */
void mt_trace_tick(uint32_t now)
{
    if (mt_s.tr_on && mt_due(now, mt_s.tr_due))
        mt_s.tr_on = false;
}

#ifdef MT_TEST
/* Host tests only (tools/mesh/mt_test.c): the packet id of our pending traceroute, 0 if none. */
uint32_t mt_test_trace_id(void)
{
    return mt_s.tr_on ? mt_s.tr_id : 0;
}
#endif
