/* BlackDeck - Meshtastic protocol module: the state of the module and the mesh_proto_t interface
 * (`mesh_mt`) through which the mesh core (mesh/mesh.c) drives it.
 *
 * The protocol itself is described at the top of mt_i.h; the work is done in the other mt_*.c files.
 * Everything runs in the main task: the core calls rx for each packet heard, tick about ten times a
 * second, and the other entries when the user does something. */
#include "mesh/meshtastic/mt_i.h"

#define MT_NODEINFO_JITTER_MS 5000           /* the first node info is delayed by a random 0..5 s more */
#define MT_NODE_NUM_MIN       4              /* node numbers below this are reserved */

mt_state_t mt_s;

#ifdef MT_TEST
/* Host tests only (tools/mesh/mt_test.c): the whole module state, so that the test can keep one
 * copy per simulated node and swap it in. *n receives its size. */
void *mt_test_state(size_t *n)
{
    *n = sizeof mt_s;
    return &mt_s;
}
#endif

/* mesh_proto_t.start: identity ready, radio listening - reset the state, work out our node number
 * and schedule the first broadcasts. */
static void mt_start(void)
{
    const uint8_t *mac = mesh_self.mac;
    memset(&mt_s, 0, offsetof(mt_state_t, phone));   /* the session with the phone app may go on */
    /* NodeDB.cpp: node number = MAC bytes 2..5, big-endian */
    mt_s.me = (uint32_t)mac[2] << 24 | (uint32_t)mac[3] << 16 | (uint32_t)mac[4] << 8 | mac[5];
    if (mt_s.me == MESH_BROADCAST || mt_s.me < MT_NODE_NUM_MIN)      /* reserved numbers: make one up */
        mt_s.me = 0x0BD00000u | (mt_get32(mesh_self.x_pub) & 0xFFFFF) | 0x10;
    mt_s.me_byte = mt_last_byte(mt_s.me);
    mt_s.slot_ms = mt_slot_ms();
    mt_s.id_ctr = mt_rnd32() & 0x3FF;        /* the 10-bit id counter starts at a random value */
    mt_s.t_start = hal_ms();
    mt_s.ni_next = mt_s.t_start + MT_NODEINFO_FIRST_MS + mt_rnd_below(MT_NODEINFO_JITTER_MS);
    mt_s.ni_first = true;
    mt_s.pos_check = mt_s.t_start + MT_POS_CHECK_MS;
    mt_s.tel_next = mt_s.t_start + MT_TELEM_FIRST_MS;
    mt_s.up = true;
    mt_phone_start();
}

/* mesh_proto_t.rx: a packet heard on the radio. */
static void mt_rx(const uint8_t *pkt, int len, int rssi, int snr_db)
{
    mt_handle(pkt, len, rssi, snr_db, MT_SRC_LORA);
}

/* mesh_proto_t.tick: retransmissions, the periodic broadcasts, and handing due packets to the core.
 * The argument is not used: all timing goes by hal_ms(). */
static void mt_tick(uint32_t now_ms)
{
    (void)now_ms;
    if (!mt_s.up)
        return;
    uint32_t now = hal_ms();
    mt_rel_tick(now);
    mt_nodeinfo_tick(now);
    mt_trace_tick(now);
    mt_telemetry_tick(now);
    mt_position_tick(now);
    mt_txq_flush(now);
    mt_phone_tick(now);                      /* last: it may restart the mesh (settings from the app) */
}

/* mesh_proto_t.send: a text message, to a channel (to = MESH_BROADCAST, chan = channel index) or
 * to one node (chan is ignored: PKI-encrypted when we hold the node's key, else on the channel we
 * know the node on). Its fate is reported later with mesh_acked(). A connected phone app gets a
 * copy. Returns the packet id, 0 on failure. */
static uint32_t mt_send(uint32_t to, int chan, const char *text)
{
    if (!mt_s.up || !text || !text[0])
        return 0;
    if (mt_phone_out)                        /* a text of the phone app, see send_text() in mt_phone_pkt.c */
        return mt_tx_data(mt_phone_out);
    size_t n = strlen(text);
    if (n > MESH_TEXT_MAX)
        return 0;
    mt_out_t o = { .to = to, .port = MT_PORT_TEXT, .payload = (const uint8_t *)text, .plen = (int)n,
                   .hop_limit = mt_cfg_hops(), .want_ack = true, .reliable = true, .notify = true };
    if (to == MESH_BROADCAST) {
        if (chan < 0 || chan >= mt_chan_n())
            return 0;
        o.chan = (uint8_t)chan;
    }
    uint32_t id = mt_tx_data(&o);
    if (id)
        mt_phone_sent_text(to, o.chan, id, text);
    return id;
}

/* mesh_proto_t.announce: broadcast our node info and position now (at most once a minute). */
static void mt_announce(void)
{
    if (!mt_s.up)
        return;
    mt_send_nodeinfo(MESH_BROADCAST, false, 0, NULL, 0, true);
    mt_send_position(MESH_BROADCAST, 0, NULL, 0);
    mt_txq_flush(hal_ms());
}

/* mesh_proto_t.telemetry: broadcast our telemetry now. */
static void mt_telemetry(void)
{
    if (!mt_s.up)
        return;
    mt_send_telemetry(MESH_BROADCAST, 0, NULL, 0);
    mt_txq_flush(hal_ms());
}

/* mesh_proto_t.chan_count: number of configured channels. */
static int mt_chan_count(void)
{
    return mt_chan_n();
}

/* mesh_proto_t.chan_name: name of channel i, "" if there is no such channel. */
static const char *mt_chan_name(int i)
{
    return i >= 0 && i < mt_chan_n() ? mt_chan_label(i) : "";
}

/* mesh_proto_t.can_dm: a direct message can go to any real node but ourselves - PKI-encrypted when
 * we hold its public key, channel-encrypted otherwise. */
static bool mt_can_dm(const mesh_node_t *n)
{
    uint32_t me = mt_s.up ? mt_s.me : 0;
    return n && n->id != me && n->id != MESH_BROADCAST && n->id != 0;
}

const mesh_proto_t mesh_mt = {
    .name = "Meshtastic",
    .radio = mt_radio_cfg, .start = mt_start, .rx = mt_rx, .tick = mt_tick,
    .send = mt_send, .announce = mt_announce,
    .chan_count = mt_chan_count, .chan_name = mt_chan_name, .can_dm = mt_can_dm,
    .trace = mt_trace_start, .mqtt_subs = mt_mqtt_subs, .mqtt_rx = mt_mqtt_rx, .telemetry = mt_telemetry,
};
