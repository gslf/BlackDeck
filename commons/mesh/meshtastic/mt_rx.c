/* BlackDeck - Meshtastic module: everything that happens to a packet we did not just build -
 * heard on the radio or handed over by the MQTT broker.
 *
 * In order (FloodingRouter / NextHopRouter / ReliableRouter / PacketHistory in the firmware):
 *   1. our own packet relayed by someone is an implicit ACK;
 *   2. duplicates (same from + id) are not processed again: one cancels our queued rebroadcast,
 *      one with more hops left upgrades it, a retry by the origin is relayed / ACKed again;
 *   3. the packet is decrypted if we have the key, and its port handled (text, node info, position,
 *      routing, telemetry, traceroute);
 *   4. packets addressed to us are acknowledged: ACK = ROUTING_APP { error_reason = NONE } with
 *      request_id; text DMs are ACKed with want_ack set, and such an ACK is answered with a 0-hop ACK;
 *   5. what we could read and is for us or for everyone is passed to the phone app, if one is connected;
 *   6. what we heard is passed to the broker and rebroadcast, whether we could read it or not.
 * A duplicate from MQTT never cancels or stops anything. */
#include "mesh/meshtastic/mt_i.h"

#define ROUTING_ERROR_REASON 3               /* field number of error_reason in a Routing message */

/* Someone relays a packet of ours. Heard on the radio this is an implicit ACK: the retransmissions
 * stop; a text DM then waits a while longer for the ACK of its destination. */
static void rx_own_echo(const mt_rx_t *rx)
{
    mt_rel_t *r = rx->src ? NULL : mt_rel_find(rx->h.id);    /* not through the broker */
    if (r && r->state == MT_REL_RETX) {
        mt_txq_cancel(mt_s.me, rx->h.id);
        mt_phone_local_ack(rx->h.id, MT_ERR_NONE);           /* ReliableRouter: implicit ACK to the client */
        if (r->to == MESH_BROADCAST || !r->notify) {
            mt_rel_done(r, true);
        } else {
            r->state = MT_REL_WAIT;
            r->due = rx->now + MT_IMPLICIT_WAIT_MS;
        }
    }
}

/* A packet we have already seen (history entry *seen) was heard again on the radio. */
static void rx_duplicate(const mt_rx_t *rx, mt_hist_t *seen)
{
    const mt_hdr_t *h = &rx->h;
    bool upgraded = h->hop_limit > seen->hl_high;            /* this copy can travel further than any before */
    mt_txq_t *q = mt_txq_find(h->from, h->id);               /* our rebroadcast of it, if still waiting */
    if (upgraded)
        seen->hl_high = h->hop_limit;
    if (upgraded && q && q->relay && (q->pkt[MT_OFF_FLAGS] & MT_FLAG_HOP_MASK) < h->hop_limit && !rx->to_us &&
        (h->next_hop == 0 || h->next_hop == mt_s.me_byte)) {
        /* a copy with more hops left: our rebroadcast takes its hop count */
        q->pkt[MT_OFF_FLAGS] = (uint8_t)((q->pkt[MT_OFF_FLAGS] & ~MT_FLAG_HOP_MASK) | (h->hop_limit - 1));
        return;
    }
    bool repeated = h->hop_start > 0 && h->hop_start == h->hop_limit;    /* the origin is retrying */
    if (repeated) {
        /* relay it again; if we do not (it is for us), our ACK was probably lost: send another, 0 hops */
        if (!q && !mt_rebroadcast(h, rx->pkt, rx->len, rx->snr_db, false, false) && rx->to_us && h->want_ack &&
            (seen->flags & MT_H_DECODED))
            mt_send_ack(MT_ERR_NONE, h->from, h->id, seen->chan, 0, false);
    } else if (q && q->relay && (rx->bc || seen->next_hop != mt_s.me_byte)) {
        q->used = 0;                         /* someone else relayed it */
    }
}

/* A text message for us or for a channel: hand it to the core. */
static void rx_text(const mt_rx_t *rx)
{
    static mesh_msg_t m;
    memset(&m, 0, sizeof m);
    m.id = rx->h.id;
    m.from = rx->h.from;
    m.to = rx->h.to;
    m.time = mesh_now();
    m.chan = (uint8_t)rx->chan;
    m.flags = rx->to_us ? MSG_DM : 0;
    mt_put_text(m.text, sizeof m.text, rx->d.payload, rx->d.plen);
    mesh_deliver(&m);
}

/* The packet was decrypted: note the sender (node n) as heard and act on the port.
 * Sets rx->replied / rx->ignored / rx->routing_err, and rx->rpkt / rx->rlen for a traceroute. */
static void rx_dispatch(mt_rx_t *rx, mesh_node_t *n)
{
    const mt_hdr_t *h = &rx->h;
    const mt_data_t *d = &rx->d;
    bool for_us = rx->to_us || rx->bc;
    switch (d->port) {
    case MT_PORT_TEXT:
        if (for_us && d->plen > 0)
            rx_text(rx);
        break;
    case MT_PORT_NODEINFO:
        mt_on_nodeinfo(n, d, rx->chan);
        if (d->want_response && for_us) {
            /* n->proto[0]: when this node last asked for our node info (0 = never) */
            bool asked = n->proto[0] && !mt_due(rx->now, n->proto[0] + MT_NODEINFO_ASKER_MS);
            n->proto[0] = rx->now ? rx->now : 1;
            if (!asked && !mt_duty_over(MT_DUTY_HALF) && mesh_chan_util() < MT_UTIL_MAX)
                rx->replied = mt_send_nodeinfo(h->from, false, rx->chan, h, rx->hops, false);
        }
        break;
    case MT_PORT_POSITION:
        mt_on_position(n, d);
        if (d->want_response && for_us) {
            if (mt_s.pos_replied && !mt_due(rx->now, mt_s.pos_reply + MT_POS_REPLY_MS)) {
                rx->ignored = true;          /* we answered one less than 3 min ago */
            } else if ((rx->replied = mt_send_position(h->from, rx->chan, h, rx->hops))) {
                mt_s.pos_replied = true;
                mt_s.pos_reply = rx->now;
            }
        }
        break;
    case MT_PORT_ROUTING: {                  /* an ACK or NAK: pick out the error reason */
        mt_pbr_t r = { d->payload, d->payload + d->plen };
        mt_pbf_t f;
        while (mt_pb_next(&r, &f) > 0) {
            if (f.field == ROUTING_ERROR_REASON && f.wt == MT_WT_VARINT)
                rx->routing_err = (uint8_t)MIN(f.val, 255u);
        }
        break;
    }
    case MT_PORT_TELEMETRY: {
        /* a request carries no data */
        int variant = mt_on_telemetry(d->want_response ? NULL : n, d->payload, d->plen);
        if (d->want_response && for_us) {
            if (rx->bc && rx->hops != 0)
                rx->ignored = true;          /* isMultiHopBroadcastRequest() */
            else if (variant == 2)           /* device metrics: the only kind we have */
                rx->replied = mt_send_telemetry(h->from, rx->chan, h, rx->hops);
        }
        break;
    }
    case MT_PORT_TRACEROUTE:
        mt_trace_rx(rx);
        break;
    default:
        break;
    }
}

/* ReliableRouter::sniffReceived(), for a packet addressed to us alone: acknowledge it unless a
 * module already answered, take an ACK it carries for one of our packets, and refuse a request
 * nobody answered. */
static void rx_acknowledge(const mt_rx_t *rx)
{
    const mt_hdr_t *h = &rx->h;
    const mt_data_t *d = &rx->d;
    int dec = rx->dec, chan = rx->chan, hops = rx->hops;
    if (!rx->replied) {
        if (h->want_ack) {
            if (dec > 0) {
                if (d->port == MT_PORT_TEXT)             /* a text DM: the ACK itself wants an ACK */
                    mt_send_ack(MT_ERR_NONE, h->from, h->id, chan, mt_resp_hops(h, hops), true);
                else if (!d->request_id && !d->reply_id)
                    mt_send_ack(MT_ERR_NONE, h->from, h->id, chan, mt_resp_hops(h, hops), false);
                else if (hops == 0 || h->next_hop != 0)  /* an answer (e.g. an ACK that wants an ACK): 0 hops */
                    mt_send_ack(MT_ERR_NONE, h->from, h->id, chan, 0, false);
            } else {
                /* we cannot read it: say why (PKI packet from a node whose key we lack, or no such channel) */
                mesh_node_t *n = mesh_node_find(h->from);
                bool nokey = dec == 0 && h->chash == 0 && !(n && n->has_key);
                mt_send_ack(nokey ? MT_ERR_PKI_UNKNOWN_PUBKEY : MT_ERR_NO_CHANNEL, h->from, h->id, 0,
                            mt_resp_hops(h, hops), false);
            }
        } else if (h->next_hop == mt_s.me_byte && h->hop_limit > 0 && dec > 0) {
            /* sent through us as next hop: tell the sender it arrived */
            mt_send_ack(MT_ERR_NONE, h->from, h->id, chan, 0, false);
        }
    }
    if (dec > 0 && d->request_id) {          /* an answer to one of our packets: it counts as its ACK */
        uint8_t err = d->port == MT_PORT_ROUTING ? rx->routing_err : MT_ERR_NONE;
        mt_rel_t *r = mt_rel_find(d->request_id);
        if (err == MT_ERR_PKI_UNKNOWN_PUBKEY)            /* the other end lacks our key: send it */
            mt_send_nodeinfo(h->from, false, chan, NULL, 0, true);
        if (r) {
            if (err != MT_ERR_NONE)
                mt_rel_done(r, false);
            else if (r->to == MESH_BROADCAST || r->to == h->from)
                mt_rel_done(r, true);
        }
    }
    /* MeshModule::callModules(): nobody answered a request made to us alone */
    if (dec > 0 && d->want_response && !rx->replied && !rx->ignored && d->port != MT_PORT_TEXT &&
        d->port != MT_PORT_NODEINFO && d->port != MT_PORT_ROUTING)
        mt_send_ack(MT_ERR_NO_RESPONSE, h->from, h->id, chan, mt_resp_hops(h, hops), false);
}

/* Pass the packet on: to the broker and back on air when it was heard on the radio, on air only
 * (if the user wants that) when it came from the broker. */
static void rx_forward(const mt_rx_t *rx)
{
    const mt_hdr_t *h = &rx->h;
    const mt_data_t *d = &rx->d;
    int dec = rx->dec;
    if (!rx->src) {
        /* Router::handleReceived() -> MQTT::onSend(): what we could read, or a PKI DM between others; on a
         * public server only packets whose sender set ok_to_mqtt; never RANGE_TEST / DETECTION_SENSOR there */
        bool other_pki = dec == 0 && h->chash == 0 && !rx->bc && !rx->to_us;
        bool as_pki = rx->pki || other_pki;
        bool ok_to_mqtt = d->has_bitfield && (d->bitfield & MT_BITFIELD_OK_TO_MQTT);
        bool banned_port = d->port == MT_PORT_RANGE_TEST || d->port == MT_PORT_DETECTION;
        if ((dec > 0 || other_pki) && mt_mq_uplinking() &&
            !(dec > 0 && !mt_mq_private_server() && !ok_to_mqtt) &&
            !(dec > 0 && mt_mq_default_server() && banned_port))
            mt_mq_uplink(rx->rpkt, rx->rlen, as_pki ? "PKI" : mt_chan_label(rx->chan), as_pki,
                         rx->rssi, rx->snr_db);
        mt_rebroadcast(h, rx->rpkt, rx->rlen, rx->snr_db, false, false);
    } else if (mcfg.mqtt_down) {
        /* Ours, not the firmware's: what the public server hands us on the well-known key (or PKI) is sent once
         * and travels no further. */
        bool zero_hop = mt_mq_default_server() && (rx->src == MT_SRC_MQTT_PKI || mt_chan_is_public(rx->chan));
        mt_rebroadcast(h, rx->rpkt, rx->rlen, 0, true, zero_hop);
    }
}

/* Everything that happens to a packet we did not send.
 * pkt / len: header + encrypted payload; rssi / snr_db: how it was heard (0 from the broker);
 * src: MT_SRC_LORA heard on LoRa, MT_SRC_MQTT_CHAN from the broker on a channel topic,
 * MT_SRC_MQTT_PKI from the broker's PKI topic. */
void mt_handle(const uint8_t *pkt, int len, int rssi, int snr_db, int src)
{
    if (!mt_s.up || !pkt || len < MT_HDR || len > MESH_PKT_MAX)
        return;
    mt_rx_t rx = { .pkt = pkt, .len = len, .rssi = rssi, .snr_db = snr_db, .src = src };
    mt_hdr_t *h = &rx.h;
    mt_hdr_parse(h, pkt);
    if (h->from == 0 || h->from == MESH_BROADCAST)
        return;
    rx.now = hal_ms();
    rx.to_us = h->to == mt_s.me;
    rx.bc = h->to == MESH_BROADCAST;

    if (h->from == mt_s.me) {                /* someone relays our packet: implicit ACK */
        rx_own_echo(&rx);
        return;
    }
    if (!src) {
        /* while this packet was on air we could not hear an ACK: give the pending ones that much longer */
        uint32_t air = mesh_airtime_ms(len);
        for (int i = 0; i < MT_N_REL; i++) {
            if (mt_s.rel[i].state)
                mt_s.rel[i].due += air;
        }
    }

    mt_hist_t *seen = mt_hist_find(h->from, h->id);
    if (seen) {
        if (src)
            return;                          /* a broker copy of something we know never cancels or repeats it */
        rx_duplicate(&rx, seen);
        return;
    }

    rx.dec = mt_pkt_decode(h, pkt + MT_HDR, len - MT_HDR, &rx.d, &rx.chan);
    /* decoded with the PKI key rather than a channel key: the plaintext is shorter by the PKI overhead */
    rx.pki = rx.dec > 0 && h->chash == 0 && rx.to_us && mt_plain_n == len - MT_HDR - MT_PKC_OVERHEAD;
    rx.routing_err = MT_ERR_NONE;
    rx.rpkt = pkt;
    rx.rlen = len;
    if (rx.dec <= 0)
        memset(&rx.d, 0, sizeof rx.d);
    /* onReceiveProto(): channel packets we cannot read are ignored; PKI ones need us or two known nodes
     * as ends */
    if (src == MT_SRC_MQTT_CHAN && rx.dec <= 0)
        return;
    if (src == MT_SRC_MQTT_PKI && !rx.to_us && !(mesh_node_find(h->from) && mesh_node_find(h->to)))
        return;
    seen = mt_hist_add(h->from, h->id, h->next_hop, h->hop_limit);
    rx.hops = mt_hops_away(h, rx.dec > 0 && rx.d.has_bitfield);

    if (rx.dec > 0) {
        seen->flags |= MT_H_DECODED;
        seen->chan = (uint8_t)rx.chan;
        mesh_node_t *n = mesh_node_get(h->from);
        /* a packet from the broker says nothing about signal or distance: keep what we had */
        mesh_node_heard(n, src ? n->rssi : rssi, src ? n->snr : snr_db, rx.hops >= 0 ? rx.hops : n->hops);
        rx_dispatch(&rx, n);
        if (rx.to_us || rx.bc)               /* RoutingModule: "Delivering rx packet" to the client */
            mt_phone_rx(&rx);
    }

    if (rx.to_us)
        rx_acknowledge(&rx);
    if (rx.dec > 0 && (rx.d.request_id || rx.d.reply_id) && !rx.to_us && !rx.bc) {
        /* an answer between two other nodes: the DM it answers got through, no need to relay that again */
        mt_txq_t *q = mt_txq_find(h->to, rx.d.request_id);
        if (q && q->relay)
            q->used = 0;
    }
    rx_forward(&rx);
    mt_txq_flush(hal_ms());
}
