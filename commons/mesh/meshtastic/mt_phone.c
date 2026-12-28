/* BlackDeck - Meshtastic module: the link to the official phone app - the device side of the client
 * API (PhoneAPI.cpp / MeshService.cpp in the firmware).
 *
 * The HAL gives us an opaque frame pipe to a connected phone (hal_bt_link_*): each frame from the
 * phone is one ToRadio message, each frame we send is one FromRadio message (mesh.proto). On top of
 * it this file runs the session:
 *   - handshake: the app sends ToRadio.want_config_id = nonce and we answer, in the order the apps
 *     rely on (PhoneAPI::getFromRadio()): my_info, deviceuiConfig, our own node_info, metadata, the
 *     8 channels, the 10 Config sections, the 13 ModuleConfig sections, every other node_info,
 *     config_complete_id = nonce. The nonce 69420 asks for the configuration only (no other nodes),
 *     69421 for the nodes only (our node_info, the others, complete).
 *   - then FromRadio.packet for every packet we decode that is addressed to us or to everyone, for
 *     texts typed on the device, and for results we make up ourselves (ACK / NAK as a ROUTING
 *     packet from us to us, answers to admin requests); FromRadio.queueStatus after each packet the
 *     app gives us and as the answer to a heartbeat; FromRadio.clientNotification for warnings.
 *   - ToRadio.packet is sent on the mesh as ours (MeshService::handleToRadio()); a packet addressed
 *     to our own node is handled here (admin requests: mt_phone_admin.c).
 * The packets themselves are in mt_phone_pkt.c, the messages that describe us in mt_phone_cfg.c.
 * Handshake messages are built when they can be sent; everything else waits in a small queue in the
 * module state, oldest dropped first, because hal_bt_link_send() refuses frames while the phone
 * has not read the previous ones. Nothing is queued while no session is open.
 *
 * Field numbers: meshtastic/protobufs master 51ad7a88c296dc62c4b80fbeb84c07d68cd30478 (2026-12-06),
 * mesh.proto (ToRadio, FromRadio, MeshPacket, Data, QueueStatus, ClientNotification, Heartbeat).
 * Behaviour: meshtastic/firmware master 6d41e279f1f51bd59f687b9d441c1bf47b1594fc, commons/mesh/PhoneAPI.cpp,
 * MeshService.cpp, Router.cpp (sendLocal), ReliableRouter.cpp, modules/RoutingModule.cpp.
 *
 * Not done: file manifest and XModem transfers, the MQTT client proxy, log records, the firmware's
 * rate limits on packets from the app. */
#include "mesh/meshtastic/mt_i.h"

/* States of the session, in the order the handshake goes through them. */
enum {
    PH_OFF,                                  /* no session: nothing is sent or queued */
    PH_MY_INFO, PH_UIDATA, PH_OWN_NODE, PH_METADATA, PH_CHANNELS, PH_CONFIG, PH_MODULES, PH_NODES,
    PH_COMPLETE,
    PH_PACKETS                               /* handshake done: the queue is drained */
};

/* ToRadio.payload_variant (mesh.proto). */
enum { TR_PACKET = 1, TR_WANT_CONFIG_ID = 3, TR_DISCONNECT = 4, TR_HEARTBEAT = 7 };

/* FromRadio.payload_variant (mesh.proto) of the handshake messages. */
enum {
    FR_MY_INFO = 3, FR_NODE_INFO = 4, FR_CONFIG = 5, FR_CONFIG_COMPLETE_ID = 7, FR_MODULE_CONFIG = 9,
    FR_CHANNEL = 10, FR_METADATA = 13, FR_DEVICEUI_CONFIG = 17
};

enum { HEARTBEAT_NONCE = 1 };                /* field number in Heartbeat */

#define NONCE_ONLY_CONFIG   69420            /* PhoneAPI.h SPECIAL_NONCE_ONLY_CONFIG */
#define NONCE_ONLY_NODES    69421            /* PhoneAPI.h SPECIAL_NONCE_ONLY_NODES */
#define HEARTBEAT_NODEINFO  1                /* heartbeat nonce that asks for a node info broadcast */
#define RX_PER_TICK         8                /* ToRadio frames handled per tick */
#define TX_PER_TICK         32               /* FromRadio frames offered to the HAL per tick */
#define APPLY_QUIET_MS      1500             /* settings set outside a transaction are applied this late */

static uint8_t ph_rx[MT_PH_FRAME_MAX];       /* the ToRadio frame being handled */
/* The FromRadio frame being built (shared with mt_phone_pkt.c). */
uint8_t mt_ph_frame[MT_PH_FRAME_MAX];

/* ------------------------------------------------------------------ the queue of FromRadio frames */

/* Drop the oldest waiting frame. */
static void queue_pop(void)
{
    mt_phone_t *ph = &mt_s.phone;
    int len = 2 + (ph->q[0] | ph->q[1] << 8);
    if (len > ph->q_len)
        len = ph->q_len;
    memmove(ph->q, ph->q + len, (size_t)(ph->q_len - len));
    ph->q_len = (uint16_t)(ph->q_len - len);
}

/* Queue the frame in the writer for the phone, dropping the oldest ones when there is no room.
 * Nothing happens without a session or when the frame did not fit its buffer. */
void mt_phone_push(const mt_pbw_t *w)
{
    mt_phone_t *ph = &mt_s.phone;
    if (ph->state == PH_OFF || w->ovf || w->n <= 0 || w->n + 2 > MT_PH_QUEUE)
        return;
    while (ph->q_len + w->n + 2 > MT_PH_QUEUE)
        queue_pop();
    ph->q[ph->q_len] = (uint8_t)w->n;
    ph->q[ph->q_len + 1] = (uint8_t)(w->n >> 8);
    memcpy(ph->q + ph->q_len + 2, w->p, (size_t)w->n);
    ph->q_len = (uint16_t)(ph->q_len + w->n + 2);
}

/* ------------------------------------------------------------------ the handshake */

/* The next node of the table to describe, from index mt_s.phone.step on (which is left pointing at
 * it); NULL when all have been sent. Our own entry, if the table has one, is skipped. */
static const mesh_node_t *next_node(void)
{
    mt_phone_t *ph = &mt_s.phone;
    for (; ph->step < mesh_node_count(); ph->step++) {
        const mesh_node_t *n = mesh_node_at(ph->step);
        if (n && n->id && n->id != mt_s.me && n->id != MESH_BROADCAST)
            return n;
    }
    return NULL;
}

/* Build the handshake message of the current state and step in ph_frame.
 * Returns its length; 0 when the state has nothing (more) to send. */
static int handshake_frame(void)
{
    mt_phone_t *ph = &mt_s.phone;
    mt_pbw_t w = { mt_ph_frame, 0, sizeof mt_ph_frame, false };
    const mesh_node_t *n;
    int m;
    switch (ph->state) {
    case PH_MY_INFO:
        m = mt_pbw_open(&w, FR_MY_INFO);
        mt_phcfg_my_info(&w);
        break;
    case PH_UIDATA:                          /* DeviceUIConfig: we have none of it, the message is empty */
        m = mt_pbw_open(&w, FR_DEVICEUI_CONFIG);
        break;
    case PH_OWN_NODE:
        m = mt_pbw_open(&w, FR_NODE_INFO);
        mt_phcfg_node(&w, NULL);
        break;
    case PH_METADATA:
        m = mt_pbw_open(&w, FR_METADATA);
        mt_phcfg_metadata(&w);
        break;
    case PH_CHANNELS:
        m = mt_pbw_open(&w, FR_CHANNEL);
        mt_phcfg_channel(&w, ph->step);
        break;
    case PH_CONFIG:
        m = mt_pbw_open(&w, FR_CONFIG);
        mt_phcfg_config(&w, ph->step + 1);
        break;
    case PH_MODULES:
        m = mt_pbw_open(&w, FR_MODULE_CONFIG);
        mt_phcfg_module(&w, ph->step + 1);
        break;
    case PH_NODES:
        n = next_node();
        if (!n)
            return 0;
        m = mt_pbw_open(&w, FR_NODE_INFO);
        mt_phcfg_node(&w, n);
        break;
    case PH_COMPLETE:
        mt_pbw_u(&w, FR_CONFIG_COMPLETE_ID, ph->nonce);
        return w.n;
    default:
        return 0;
    }
    mt_pbw_close(&w, m);
    return w.ovf ? 0 : w.n;
}

/* The handshake message of the current state and step was sent (or had nothing in it): move on. */
static void handshake_advance(void)
{
    mt_phone_t *ph = &mt_s.phone;
    switch (ph->state) {
    case PH_OWN_NODE:
        ph->state = ph->nonce == NONCE_ONLY_NODES ? PH_NODES : PH_METADATA;
        ph->step = 0;
        break;
    case PH_CHANNELS:
        if (++ph->step >= MT_PH_CHANNELS) {
            ph->state = PH_CONFIG;
            ph->step = 0;
        }
        break;
    case PH_CONFIG:
        if (++ph->step >= MT_PH_CONFIGS) {
            ph->state = PH_MODULES;
            ph->step = 0;
        }
        break;
    case PH_MODULES:
        if (++ph->step >= MT_PH_MODULES) {
            ph->state = ph->nonce == NONCE_ONLY_CONFIG ? PH_COMPLETE : PH_NODES;
            ph->step = 0;
        }
        break;
    case PH_NODES:
        ph->step++;
        break;
    default:                                 /* one message each: my_info, uidata, metadata, complete */
        ph->state++;
        ph->step = 0;
        break;
    }
}

/* PhoneAPI::getFromRadio(): offer the HAL what is ready - the answer to a heartbeat, then the
 * handshake while it lasts, then the queue - until it takes no more. */
static void pump(void)
{
    mt_phone_t *ph = &mt_s.phone;
    for (int i = 0; i < TX_PER_TICK; i++) {
        const uint8_t *frame = mt_ph_frame;
        int len;
        if (ph->heartbeat) {
            mt_pbw_t w = { mt_ph_frame, 0, sizeof mt_ph_frame, false };
            mt_phone_put_queue_status(&w, MT_ERR_NONE, 0);
            len = w.n;
        } else if (ph->state == PH_OFF) {
            return;
        } else if (ph->state < PH_PACKETS) {
            len = handshake_frame();
            if (!len) {                      /* no more nodes (or a message that did not fit): skip it */
                if (ph->state == PH_NODES)
                    ph->state = PH_COMPLETE;
                else
                    handshake_advance();
                continue;
            }
        } else {
            if (!ph->q_len)
                return;
            len = ph->q[0] | ph->q[1] << 8;
            frame = ph->q + 2;
        }
        if (!hal_bt_link_send(frame, len))
            return;                          /* the phone has not read the previous ones: try again later */
        if (ph->heartbeat)
            ph->heartbeat = false;
        else if (ph->state < PH_PACKETS)
            handshake_advance();
        else
            queue_pop();
    }
}

/* ------------------------------------------------------------------ ToRadio messages */

/* Close the session: nothing more is sent or queued until the next want_config_id. Settings the
 * app changed are still applied. */
static void session_close(void)
{
    mt_phone_t *ph = &mt_s.phone;
    ph->state = PH_OFF;
    ph->step = 0;
    ph->heartbeat = false;
    ph->q_len = 0;
    if (ph->editing) {                       /* the transaction will never be committed */
        ph->editing = false;
        ph->apply_at = hal_ms();
    }
}

/* PhoneAPI::handleToRadio(): one ToRadio message from the app. As with nanopb, a malformed message
 * is ignored as a whole, and of several variants the last one counts. */
static void to_radio(const uint8_t *buf, int len)
{
    mt_phone_t *ph = &mt_s.phone;
    mt_pbr_t r = { buf, buf + len };
    mt_pbf_t f, last = { 0 };
    int rc;
    while ((rc = mt_pb_next(&r, &f)) > 0) {
        bool bytes = f.field == TR_PACKET || f.field == TR_HEARTBEAT;
        bool varint = f.field == TR_WANT_CONFIG_ID || f.field == TR_DISCONNECT;
        if ((bytes && f.wt != MT_WT_BYTES) || (varint && f.wt != MT_WT_VARINT))
            return;
        if (bytes || varint)
            last = f;
    }
    if (rc < 0)
        return;
    switch (last.field) {
    case TR_PACKET:
        mt_phone_to_radio_packet(last.data, (int)last.len);
        break;
    case TR_WANT_CONFIG_ID:                  /* PhoneAPI::handleStartConfig(): (re)start the handshake */
        ph->nonce = (uint32_t)last.val;
        ph->state = ph->nonce == NONCE_ONLY_NODES ? PH_OWN_NODE : PH_MY_INFO;
        ph->step = 0;
        break;
    case TR_DISCONNECT:
        session_close();
        break;
    case TR_HEARTBEAT: {
        mt_pbr_t hb = { last.data, last.data + last.len };
        uint32_t nonce = 0;
        while (mt_pb_next(&hb, &f) > 0) {
            if (f.field == HEARTBEAT_NONCE && f.wt == MT_WT_VARINT)
                nonce = (uint32_t)f.val;
        }
        if (nonce == HEARTBEAT_NODEINFO)     /* "nodeinfo ping": broadcast it on the 1 min allowance */
            mt_send_nodeinfo(MESH_BROADCAST, true, 0, NULL, 0, true);
        else
            ph->heartbeat = true;            /* answered with a queueStatus */
        break;
    }
    default:
        break;
    }
}

/* ------------------------------------------------------------------ lifecycle */

/* The module (re)starts. The session with a connected phone survives it, because a restart is how
 * settings changed by the app (or on the device) are applied and the app stays connected; without
 * a phone everything is cleared. */
void mt_phone_start(void)
{
    mt_phone_t *ph = &mt_s.phone;
    if (!hal_bt_link_up())
        memset(ph, 0, sizeof *ph);
    ph->dirty = false;
    ph->editing = false;
    mesh_random(ph->passkey, sizeof ph->passkey);
}

/* Periodic work (last thing in the module's tick): take what the app sent, send what is ready, and
 * apply settings the app changed - saved and activated by restarting the mesh, as SETUP does. */
void mt_phone_tick(uint32_t now)
{
    mt_phone_t *ph = &mt_s.phone;
    if (!hal_bt_link_up()) {
        if (ph->state != PH_OFF || ph->heartbeat || ph->editing)
            session_close();
    } else {
        for (int i = 0; i < RX_PER_TICK; i++) {
            int n = hal_bt_link_recv(ph_rx, sizeof ph_rx);
            if (n <= 0)
                break;
            to_radio(ph_rx, MIN(n, (int)sizeof ph_rx));
        }
        pump();
    }
    if (ph->dirty && !ph->editing && mt_due(now, ph->apply_at)) {
        ph->dirty = false;
        mesh_cfg_save();
        mesh_restart();                      /* restarts this module too: nothing may follow */
    }
}

/* The app changed mesh settings (mt_phone_admin.c): apply them at the end of its transaction or,
 * outside one, once it has been quiet for a moment. */
void mt_phone_settings_changed(void)
{
    mt_s.phone.dirty = true;
    mt_s.phone.apply_at = hal_ms() + APPLY_QUIET_MS;
}

/* begin_edit_settings (open = true) / commit_edit_settings of the app: changes made in between are
 * applied together at the commit. */
void mt_phone_transaction(bool open)
{
    mt_s.phone.editing = open;
    if (!open)
        mt_s.phone.apply_at = hal_ms();
}
