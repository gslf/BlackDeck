/* BlackDeck - Meshtastic module: putting packets together and queueing them - the packets we
 * originate (mt_tx_data), ACKs / NAKs, and rebroadcasts of other nodes' packets.
 *
 * Router.cpp perhapsEncode(): PKI for everything we originate to a single node except TRACEROUTE,
 * NODEINFO, ROUTING, POSITION, when we hold the node's public key. Without the key the packet is
 * encrypted with a channel key instead, like the excluded ports (the firmware of today refuses to
 * send then, older versions and licensed mode do this: see mt_i.h). Router::sendLocal(): the channel
 * of such a packet is the one asked for or, when that is the primary, the one the node was last
 * heard on. Data.bitfield is always present on our packets.
 * Packet id = 10-bit counter | random << 10. */
#include "mesh/meshtastic/mt_i.h"

#define ID_CTR_MASK 0x3FF                    /* the low 10 bits of a packet id count up */

/* Field numbers of the Data message (mesh.proto) that we write. */
enum { DATA_PORTNUM = 1, DATA_PAYLOAD = 2, DATA_WANT_RESPONSE = 3, DATA_REQUEST_ID = 6, DATA_BITFIELD = 9 };

static uint8_t out_pkt[MESH_PKT_MAX + 16];   /* packet being built */

/* A fresh, non-zero packet id: 10-bit counter | random << 10. */
static uint32_t new_id(void)
{
    uint32_t id;
    do {
        mt_s.id_ctr = (mt_s.id_ctr + 1) & ID_CTR_MASK;
        id = mt_s.id_ctr | (mt_rnd32() & 0x7FFFFFFF) << 10;
    } while (!id);
    return id;
}

/* Router::perhapsEncode() + RadioInterface::beginSending(): build the packet described by *o,
 * encrypt it, queue it for transmission and, if asked, for retransmission until acknowledged.
 * Returns the packet id, 0 if it cannot be sent (mt_s.tx_err then says why, as a Routing.Error). */
uint32_t mt_tx_data(const mt_out_t *o)
{
    bool bc = o->to == MESH_BROADCAST;
    mt_s.tx_err = MT_ERR_BAD_REQUEST;
    if (!mt_s.up || o->to == mt_s.me || o->to == 0 || o->plen < 0 || o->plen > MT_DATA_MAX)
        return 0;
    uint32_t id = o->id ? o->id : new_id();

    /* the Data message, in place after the header */
    uint8_t *body = out_pkt + MT_HDR;
    mt_pbw_t w = { body, 0, MESH_PKT_MAX - MT_HDR, false };
    mt_pbw_u(&w, DATA_PORTNUM, o->port);
    if (o->plen)
        mt_pbw_bytes(&w, DATA_PAYLOAD, o->payload, (size_t)o->plen);
    if (o->want_response)
        mt_pbw_u(&w, DATA_WANT_RESPONSE, 1);
    if (o->request_id)
        mt_pbw_f32(&w, DATA_REQUEST_ID, o->request_id);
    for (int i = 0; i < o->extra_n; i++)
        mt_pbw_byte(&w, o->extra[i]);
    mt_pbw_u(&w, DATA_BITFIELD, (o->want_response ? (unsigned)MT_BITFIELD_WANT_RESPONSE : 0u) |
                                (mt_mq_uplinking() ? (unsigned)MT_BITFIELD_OK_TO_MQTT : 0u));
    mt_s.tx_err = MT_ERR_TOO_LARGE;
    if (w.ovf)
        return 0;

    int n = w.n;                             /* length of the (encrypted) payload */
    int chan = o->chan;
    uint8_t chash;
    mesh_node_t *dest = bc ? NULL : mesh_node_find(o->to);
    /* the PKI key, for the ports that use PKI and a destination whose public key we hold */
    const uint8_t *pki_key = NULL;
    if (dest && dest->has_key && o->port != MT_PORT_NODEINFO && o->port != MT_PORT_ROUTING &&
        o->port != MT_PORT_POSITION && o->port != MT_PORT_TRACEROUTE)
        pki_key = mt_pki_key(o->to, dest->key);
    bool pki = pki_key != NULL;
    if (pki) {
        if (n + MT_PKC_OVERHEAD > MESH_PKT_MAX - MT_HDR)
            return 0;                        /* TOO_LARGE */
        uint32_t extra = mt_rnd32();
        uint8_t nonce[MT_PKI_NONCE];
        mt_pki_nonce(nonce, mt_s.me, id, extra);
        bd_aes_ccm_enc(pki_key, 32, nonce, NULL, 0, body, (size_t)n, body + n, MT_PKC_TAG);
        mt_put32(body + n + MT_PKC_TAG, extra);
        n += MT_PKC_OVERHEAD;
        chash = 0;                           /* PKI packets carry no channel hash */
    } else {
        /* Router::sendLocal(): the channel we know that node on, unless another one was asked for */
        if (chan == 0 && dest && dest->proto[1] < (uint32_t)mt_chan_n())
            chan = (int)dest->proto[1];
        uint8_t key[32];
        int klen = mt_chan_key(chan, key);
        mt_s.tx_err = MT_ERR_NO_CHANNEL;
        if (klen < 0)
            return 0;
        chash = (uint8_t)mt_chan_hash(chan);
        mt_ctr_crypt(key, klen, mt_s.me, id, body, (size_t)n);
    }

    /* the header: hop_start = hop_limit, as we are the origin */
    uint8_t hl = (uint8_t)MIN(o->hop_limit, MT_HOPS_MAX);
    mt_put32(out_pkt + MT_OFF_TO, o->to);
    mt_put32(out_pkt + MT_OFF_FROM, mt_s.me);
    mt_put32(out_pkt + MT_OFF_ID, id);
    out_pkt[MT_OFF_FLAGS] = (uint8_t)(hl | (o->want_ack && !bc ? MT_FLAG_WANT_ACK : 0) |
                                      hl << MT_FLAG_START_SHIFT);
    out_pkt[MT_OFF_CHASH] = chash;
    out_pkt[MT_OFF_NEXT_HOP] = 0;            /* next_hop: no preference, flood */
    out_pkt[MT_OFF_RELAY] = mt_s.me_byte;

    /* the duty cycle is used up, or the transmit queue full (BAD_REQUEST: the firmware's ERRNO_UNKNOWN) */
    mt_s.tx_err = mt_duty_over(MT_DUTY_FULL) ? MT_ERR_DUTY_CYCLE_LIMIT : MT_ERR_BAD_REQUEST;
    if (!mt_txq_add(out_pkt, MT_HDR + n, mt_tx_delay(), false))
        return 0;
    mt_hist_add(mt_s.me, id, 0, hl);
    if (o->reliable && !mt_rel_add(out_pkt, MT_HDR + n, o->notify) && o->notify) {
        mt_txq_cancel(mt_s.me, id);          /* nobody could tell the user how it ended: do not send */
        return 0;
    }
    mt_s.tx_err = MT_ERR_NONE;
    if (mt_mq_uplinking())                   /* Router::send() -> MQTT::onSend() */
        mt_mq_uplink(out_pkt, MT_HDR + n, pki ? "PKI" : mt_chan_label(chan), pki, 0, 0);
    return id;
}

/* Send an ACK (err = MT_ERR_NONE) or NAK for packet req_id to its sender `to`: a ROUTING packet
 * with Routing { error_reason = err }. want_ack: the ACK itself is to be acknowledged (text DMs). */
void mt_send_ack(uint8_t err, uint32_t to, uint32_t req_id, int chan, uint8_t hops, bool want_ack)
{
    uint8_t routing[2] = { 0x18, err };      /* field 3 (error_reason), varint */
    mt_out_t o = { .to = to, .port = MT_PORT_ROUTING, .request_id = req_id, .payload = routing, .plen = 2,
                   .chan = (uint8_t)chan, .hop_limit = hops, .want_ack = want_ack, .reliable = want_ack };
    mt_tx_data(&o);
}

/* NextHopRouter::perhapsRebroadcast(): queue a copy of a received packet with one hop less and
 * ourselves as relay, if the rules allow it (not to or from us, hops left, addressed to any relay
 * or to us as next hop).
 * mq: the packet came from the broker; zero_hop: it goes out with no hops left.
 * Returns true if the copy was queued. */
bool mt_rebroadcast(const mt_hdr_t *h, const uint8_t *pkt, int len, int snr, bool mq, bool zero_hop)
{
    if (h->to == mt_s.me || h->from == mt_s.me || h->hop_limit == 0 || h->id == 0)
        return false;
    if (h->next_hop != 0 && h->next_hop != mt_s.me_byte)
        return false;
    uint8_t hops_left = zero_hop ? 0 : h->hop_limit - 1;
    memmove(out_pkt, pkt, (size_t)len);
    out_pkt[MT_OFF_FLAGS] = (uint8_t)((pkt[MT_OFF_FLAGS] & ~MT_FLAG_HOP_MASK) | hops_left);
    out_pkt[MT_OFF_NEXT_HOP] = 0;            /* we keep no next-hop table: flood */
    out_pkt[MT_OFF_RELAY] = mt_s.me_byte;
    return mt_txq_add(out_pkt, len, mq ? mt_tx_delay() : mt_relay_delay(snr), true);
}
