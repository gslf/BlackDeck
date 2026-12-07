/* BlackDeck - Meshtastic module, phone app link: the packets that travel over it.
 *
 * Towards the app (FromRadio): every packet we decode that is for us or for everyone, a copy of the
 * texts typed on the device, the results we make up ourselves (ACK / NAK as a ROUTING packet from
 * our node to itself, answers to admin requests), queueStatus and clientNotification messages.
 * From the app (ToRadio.packet): sent on the mesh as our own packet, or handled here when it is
 * addressed to our own node. The session these belong to is in mt_phone.c, which also lists the
 * reference sources.
 *
 * Field numbers: mesh.proto (MeshPacket, Data, QueueStatus, ClientNotification, Routing). */
#include "mesh/meshtastic/mt_i.h"

/* FromRadio.payload_variant (mesh.proto) of the messages built here. */
enum { FR_PACKET = 2, FR_QUEUE_STATUS = 11, FR_CLIENT_NOTIFICATION = 16 };

/* Field numbers of Data, QueueStatus and ClientNotification (mesh.proto). */
enum {
    DATA_PORTNUM = 1, DATA_PAYLOAD = 2, DATA_WANT_RESPONSE = 3, DATA_DEST = 4, DATA_SOURCE = 5,
    DATA_REQUEST_ID = 6, DATA_REPLY_ID = 7, DATA_EMOJI = 8, DATA_BITFIELD = 9
};
enum { QS_RES = 1, QS_FREE = 2, QS_MAXLEN = 3, QS_MESH_PACKET_ID = 4 };
enum { CN_REPLY_ID = 1, CN_TIME = 2, CN_LEVEL = 3, CN_MESSAGE = 4 };

#define LOG_LEVEL_WARNING   30               /* LogRecord.Level WARNING */
#define TRANSPORT_LORA      1                /* MeshPacket.TransportMechanism */
#define TRANSPORT_MQTT      5
#define EXTRA_MAX           20               /* dest, source, reply_id, emoji: four fixed32 with their keys */

/* The app's text packet that mt_send() is to send in place of one of its own (see send_text()). */
const mt_out_t *mt_phone_out;

/* ------------------------------------------------------------------ FromRadio messages */

/* Write FromRadio { queueStatus } (Router::getQueueStatus()): the result `res` (a Routing.Error, 0 =
 * accepted) for packet `id` of the app, and the room left in our transmit queue. */
void mt_phone_put_queue_status(mt_pbw_t *w, uint8_t res, uint32_t id)
{
    uint32_t n_free = 0;
    for (int i = 0; i < MT_N_TXQ; i++) {
        if (!mt_s.txq[i].used)
            n_free++;
    }
    int m = mt_pbw_open(w, FR_QUEUE_STATUS);
    if (res)
        mt_pbw_u(w, QS_RES, res);
    if (n_free)
        mt_pbw_u(w, QS_FREE, n_free);
    mt_pbw_u(w, QS_MAXLEN, MT_N_TXQ);
    if (id)
        mt_pbw_u(w, QS_MESH_PACKET_ID, id);
    mt_pbw_close(w, m);
}

/* Queue a queueStatus message (MeshService::sendQueueStatusToPhone()). */
static void queue_status(uint8_t res, uint32_t id)
{
    mt_pbw_t w = { mt_ph_frame, 0, MT_PH_FRAME_MAX, false };
    mt_phone_put_queue_status(&w, res, id);
    mt_phone_push(&w);
}

/* Queue FromRadio { packet }: the MeshPacket described by *p, with its Data message decoded. */
void mt_phone_packet(const mt_ph_pkt_t *p)
{
    if (!mt_s.phone.state)
        return;
    mt_pbw_t w = { mt_ph_frame, 0, MT_PH_FRAME_MAX, false };
    int m = mt_pbw_open(&w, FR_PACKET);
    mt_pbw_f32(&w, MT_MP_FROM, p->from);
    mt_pbw_f32(&w, MT_MP_TO, p->to);
    if (p->chan)
        mt_pbw_u(&w, MT_MP_CHANNEL, p->chan);    /* the channel index, as for every decoded packet */
    mt_pbw_bytes(&w, MT_MP_DECODED, p->data, (size_t)p->data_n);
    mt_pbw_f32(&w, MT_MP_ID, p->id);
    if (mesh_now())
        mt_pbw_f32(&w, MT_MP_RX_TIME, mesh_now());
    if (p->heard && p->snr_db)
        mt_pbw_float(&w, MT_MP_RX_SNR, (float)p->snr_db);
    if (p->hop_limit)
        mt_pbw_u(&w, MT_MP_HOP_LIMIT, p->hop_limit);
    if (p->want_ack)
        mt_pbw_u(&w, MT_MP_WANT_ACK, 1);
    if (p->heard && p->rssi)
        mt_pbw_u(&w, MT_MP_RX_RSSI, (uint64_t)(int64_t)p->rssi);
    if (p->via_mqtt)
        mt_pbw_u(&w, MT_MP_VIA_MQTT, 1);
    if (p->hop_start)
        mt_pbw_u(&w, MT_MP_HOP_START, p->hop_start);
    if (p->pki) {                            /* perhapsDecode(): the sender's key goes with a PKI packet */
        mesh_node_t *n = mesh_node_find(p->from);
        if (n && n->has_key)
            mt_pbw_bytes(&w, MT_MP_PUBLIC_KEY, n->key, sizeof n->key);
        mt_pbw_u(&w, MT_MP_PKI_ENCRYPTED, 1);
    }
    if (p->next_hop)
        mt_pbw_u(&w, MT_MP_NEXT_HOP, p->next_hop);
    if (p->relay)
        mt_pbw_u(&w, MT_MP_RELAY_NODE, p->relay);
    if (p->heard)
        mt_pbw_u(&w, MT_MP_TRANSPORT, p->via_mqtt ? TRANSPORT_MQTT : TRANSPORT_LORA);
    mt_pbw_close(&w, m);
    mt_phone_push(&w);
}

/* A packet was received and decoded, for us or for everyone (called from mt_handle): pass it to the
 * app as the firmware's RoutingModule does. The Data message goes as it was on air, except when a
 * module altered the payload (rx->alt_payload). */
void mt_phone_rx(const mt_rx_t *rx)
{
    if (!mt_s.phone.state)
        return;
    const mt_hdr_t *h = &rx->h;
    const mt_data_t *d = &rx->d;
    uint8_t data[MESH_PKT_MAX];
    mt_ph_pkt_t p = { .from = h->from, .to = h->to, .id = h->id, .chan = (uint8_t)rx->chan,
                      .hop_limit = h->hop_limit, .hop_start = h->hop_start, .next_hop = h->next_hop,
                      .relay = h->relay, .want_ack = h->want_ack, .pki = rx->pki, .heard = true,
                      .via_mqtt = rx->src != MT_SRC_LORA || (rx->pkt[MT_OFF_FLAGS] & MT_FLAG_VIA_MQTT),
                      .rssi = rx->rssi, .snr_db = rx->snr_db, .data = mt_plain, .data_n = mt_plain_n };
    if (rx->alt_payload) {
        mt_pbw_t w = { data, 0, sizeof data, false };
        mt_pbw_u(&w, DATA_PORTNUM, d->port);
        mt_pbw_bytes(&w, DATA_PAYLOAD, rx->alt_payload, (size_t)rx->alt_plen);
        if (d->want_response)
            mt_pbw_u(&w, DATA_WANT_RESPONSE, 1);
        if (d->request_id)
            mt_pbw_f32(&w, DATA_REQUEST_ID, d->request_id);
        if (d->reply_id)
            mt_pbw_f32(&w, DATA_REPLY_ID, d->reply_id);
        if (d->has_bitfield)
            mt_pbw_u(&w, DATA_BITFIELD, d->bitfield);
        if (w.ovf)
            return;
        p.data = data;
        p.data_n = w.n;
    }
    mt_phone_packet(&p);
}

/* A text typed on the device was sent as packet `id` (MeshService::sendToMesh() with ccToPhone):
 * the app gets a copy, so that its conversations stay complete. */
void mt_phone_sent_text(uint32_t to, int chan, uint32_t id, const char *text)
{
    if (!mt_s.phone.state)
        return;
    uint8_t data[MT_DATA_MAX + 8];
    mt_pbw_t w = { data, 0, sizeof data, false };
    mt_pbw_u(&w, DATA_PORTNUM, MT_PORT_TEXT);
    mt_pbw_bytes(&w, DATA_PAYLOAD, text, strlen(text));
    if (w.ovf)
        return;
    mt_ph_pkt_t p = { .from = mt_s.me, .to = to, .id = id, .chan = (uint8_t)chan, .hop_limit = mt_cfg_hops(),
                      .hop_start = mt_cfg_hops(), .want_ack = true, .data = data, .data_n = w.n };
    mt_phone_packet(&p);
}

/* Queue a packet from our node to itself that answers packet req_id of the app: the way the
 * firmware hands the app admin responses and the ACKs / NAKs it makes up locally. */
void mt_phone_reply(uint32_t req_id, uint32_t port, const uint8_t *payload, int plen)
{
    if (!mt_s.phone.state)
        return;
    uint8_t data[MESH_PKT_MAX];
    mt_pbw_t w = { data, 0, sizeof data, false };
    mt_pbw_u(&w, DATA_PORTNUM, port);
    mt_pbw_bytes(&w, DATA_PAYLOAD, payload, (size_t)plen);
    if (req_id)
        mt_pbw_f32(&w, DATA_REQUEST_ID, req_id);
    if (w.ovf)
        return;
    mt_ph_pkt_t p = { .from = mt_s.me, .to = mt_s.me, .id = mt_rnd32() | 1, .data = data, .data_n = w.n };
    mt_phone_packet(&p);
}

/* Tell the app what became of its packet req_id without the mesh saying so: Routing { error_reason }
 * from ourselves - NONE when a relay was heard repeating it (implicit ACK) or a packet for our own
 * node was taken, an error when it could not be sent or nobody acknowledged it. */
void mt_phone_local_ack(uint32_t req_id, uint8_t err)
{
    uint8_t routing[2] = { 0x18, err };      /* Routing field 3 (error_reason), varint */
    if (req_id)
        mt_phone_reply(req_id, MT_PORT_ROUTING, routing, sizeof routing);
}

/* Queue FromRadio { clientNotification }: a warning the app shows to the user, about its packet
 * reply_id (0 = none). */
void mt_phone_notify(uint32_t reply_id, const char *text)
{
    mt_pbw_t w = { mt_ph_frame, 0, MT_PH_FRAME_MAX, false };
    int m = mt_pbw_open(&w, FR_CLIENT_NOTIFICATION);
    if (reply_id)
        mt_pbw_u(&w, CN_REPLY_ID, reply_id);
    if (mesh_now())
        mt_pbw_f32(&w, CN_TIME, mesh_now());
    mt_pbw_u(&w, CN_LEVEL, LOG_LEVEL_WARNING);
    mt_pbw_str(&w, CN_MESSAGE, text);
    mt_pbw_close(&w, m);
    mt_phone_push(&w);
}

/* ------------------------------------------------------------------ ToRadio.packet */

/* PhoneAPI::wasSeenRecently(): true if the app already gave us a packet with this id; else the id
 * is remembered. */
static bool seen_recently(uint32_t id)
{
    mt_phone_t *ph = &mt_s.phone;
    for (int i = 0; i < MT_PH_SEEN; i++) {
        if (ph->seen[i] == id)
            return true;
    }
    ph->seen[ph->seen_w] = id;
    ph->seen_w = (uint8_t)((ph->seen_w + 1) % MT_PH_SEEN);
    return false;
}

/* Copy the Data fields mt_tx_data() does not write itself (dest, source, reply_id, emoji: fixed32)
 * from the Data message at data[n] to out[EXTRA_MAX], still encoded. Returns their length. */
static int data_extra(const uint8_t *data, int n, uint8_t *out)
{
    mt_pbr_t r = { data, data + n };
    mt_pbf_t f;
    int o = 0;
    for (;;) {
        const uint8_t *start = r.p;
        if (mt_pb_next(&r, &f) <= 0)
            break;
        bool wanted = f.field == DATA_DEST || f.field == DATA_SOURCE || f.field == DATA_REPLY_ID ||
                      f.field == DATA_EMOJI;
        int len = (int)(r.p - start);        /* 5 bytes: the key and a fixed32 */
        if (wanted && f.wt == MT_WT_FIXED32 && f.val && o + len <= EXTRA_MAX) {
            memcpy(out + o, start, (size_t)len);
            o += len;
        }
    }
    return o;
}

/* Send packet o, a text from the app, the way a text typed on the device goes: through
 * mesh_send(), so that the core stores it as an outgoing message of our own conversations and
 * follows its ACK. mt_send() finds the packet in mt_phone_out and sends it as the app made it (its
 * id, hop limit and extra fields) in place of one of its own. A text that cannot be shown (empty
 * once cleaned, or too long) is sent without being stored. Returns the packet id, 0 on failure. */
static uint32_t send_text(const mt_out_t *o)
{
    char text[MESH_TEXT_MAX + 1];
    mt_put_text(text, sizeof text, o->payload, o->plen);
    if (!text[0] || o->plen > MESH_TEXT_MAX)
        return mt_tx_data(o);
    mt_s.tx_err = MT_ERR_NONE;
    mt_phone_out = o;
    uint32_t id = mesh_send(o->to, o->chan, text);
    mt_phone_out = NULL;
    return id;
}

/* A packet from the app for our own node (Router::sendLocal() -> enqueueReceivedMessage()): admin
 * requests are answered; anything else has no module here, so a request gets the NO_RESPONSE NAK
 * of MeshModule::callModules() and a want_ack packet the ACK of ReliableRouter::sniffReceived(). */
static void local_packet(uint32_t id, const mt_data_t *d, bool want_ack)
{
    bool replied = false;
    queue_status(MT_ERR_NONE, id);
    if (d->port == MT_PORT_ADMIN)
        replied = mt_phone_admin(id, d->payload, d->plen, d->want_response);
    if (replied)
        return;
    if (d->want_response)
        mt_phone_local_ack(id, MT_ERR_NO_RESPONSE);
    else if (want_ack)
        mt_phone_local_ack(id, MT_ERR_NONE);
}

/* PhoneAPI::handleToRadioPacket() + MeshService::handleToRadio(): a MeshPacket from the app. It
 * must carry a decoded Data message; from, next_hop and relay_node are ours to set. Sent on the
 * mesh as our own packet with the id the app chose, so that the ACK finds its way back to it. */
void mt_phone_to_radio_packet(const uint8_t *msg, int len)
{
    mt_pbr_t r = { msg, msg + len };
    mt_pbf_t f;
    const uint8_t *decoded = NULL;
    uint32_t decoded_len = 0, to = 0, id = 0, chan = 0, hop_limit = 0;
    bool want_ack = false;
    int rc;
    while ((rc = mt_pb_next(&r, &f)) > 0) {
        if (f.field == MT_MP_TO && f.wt == MT_WT_FIXED32) {
            to = (uint32_t)f.val;
        } else if (f.field == MT_MP_CHANNEL && f.wt == MT_WT_VARINT) {
            chan = (uint32_t)MIN(f.val, 255u);
        } else if (f.field == MT_MP_DECODED && f.wt == MT_WT_BYTES) {
            decoded = f.data;
            decoded_len = f.len;
        } else if (f.field == MT_MP_ID && f.wt == MT_WT_FIXED32) {
            id = (uint32_t)f.val;
        } else if (f.field == MT_MP_HOP_LIMIT && f.wt == MT_WT_VARINT) {
            hop_limit = (uint32_t)MIN(f.val, (unsigned)MT_HOPS_MAX);
        } else if (f.field == MT_MP_WANT_ACK && f.wt == MT_WT_VARINT) {
            want_ack = f.val != 0;
        }
    }
    mt_data_t d;
    if (rc < 0 || !decoded || !mt_data_decode(decoded, (int)decoded_len, &d))
        return;                              /* malformed, or not a decoded packet with a port */
    if (id && seen_recently(id))
        return;
    if (to == mt_s.me) {
        local_packet(id ? id : (mt_rnd32() | 1), &d, want_ack);
        return;
    }

    uint8_t extra[EXTRA_MAX];
    mt_out_t o = { .to = to, .port = d.port, .request_id = d.request_id, .payload = d.payload, .plen = d.plen,
                   .chan = (uint8_t)chan, .hop_limit = (uint8_t)hop_limit, .want_ack = want_ack,
                   .want_response = d.want_response, .reliable = want_ack,
                   .notify = d.port == MT_PORT_TEXT && want_ack, .id = id, .extra = extra };
    o.extra_n = data_extra(decoded, (int)decoded_len, extra);
    if (want_ack && !hop_limit)              /* Router::sendLocal(): no preference, use ours */
        o.hop_limit = mt_cfg_hops();
    uint32_t sent = 0;
    uint8_t err = MT_ERR_NO_CHANNEL;
    if (chan < (uint32_t)mt_chan_n()) {
        sent = d.port == MT_PORT_TEXT ? send_text(&o) : mt_tx_data(&o);
        err = mt_s.tx_err ? mt_s.tx_err : MT_ERR_BAD_REQUEST;
    }
    queue_status(sent ? MT_ERR_NONE : err, sent ? sent : id);
    if (!sent)
        mt_phone_local_ack(id, err);         /* Router::abortSendAndNak() */
}
