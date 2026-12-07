/* BlackDeck - MeshCore module, phone app link: text messages.
 *
 * Sending: a text the app sends goes through mesh_send(), the same call the
 * device's own chat uses, so it is stored and shown on the device as an
 * outgoing message and sent by mc_direct.c / mc_channel.c like any other.
 * Differences from a stock companion radio, which sends one attempt per command
 * and lets the app retry:
 *   - the module retries a direct message by itself (MC_ATTEMPTS, the last one
 *     flooded), so the timeout suggested to the app covers all attempts, and a
 *     retry by the app of a message still on its way is answered without
 *     sending it twice;
 *   - the timestamp on the air is ours (strictly increasing), not the app's;
 *   - the "expected ACK" given to the app is the core's message id (the ACK of
 *     the first attempt); whichever attempt is acknowledged, the app is told
 *     with that value.
 *
 * Receiving: every text delivered to the core is also queued here as a frame
 * for the app (MC_COMP_MSGQ of them, also while no phone is connected). The app
 * is told with a "messages waiting" push and fetches them one at a time with
 * SYNC_NEXT_MESSAGE. When the queue is full the oldest channel message makes
 * room; direct messages are never pushed out by newer ones (MyMesh::addToOfflineQueue).
 *
 *   SEND_TXT_MSG      02 txt_type attempt ts[4] pub_prefix[6] text
 *   SENT              06 flood[1] expected_ack[4] timeout_ms[4]
 *   SEND_CHANNEL_TXT  03 txt_type channel ts[4] text
 *   CONTACT_MSG_V3    10 snr*4 0 0 pub_prefix[6] path_len txt_type ts[4] [author[4] if signed] text
 *   CHANNEL_MSG_V3    11 snr*4 0 0 channel path_len txt_type ts[4] "name: text"
 *   SEND_CONFIRMED    82 ack[4] trip_ms[4]
 */
#include "mesh/meshcore/mc_companion_i.h"

#define MC_COMP_TMO_MARGIN   1000            /* ms added to the timeout suggested to the app */
#define MC_COMP_V3_EXTRA     3               /* bytes a V3 message has after its code: snr, 2 reserved */
#define MC_COMP_SNR_SCALE    4               /* SNR is reported in quarter dB */
/* offsets in SEND_TXT_MSG and SEND_CHANNEL_TXT */
enum { ST_TYPE = 1, ST_ATTEMPT, ST_TS, ST_PREFIX = ST_TS + 4, ST_TEXT = ST_PREFIX + MC_COMP_PREFIX };
enum { SC_TYPE = 1, SC_CHAN, SC_TS, SC_TEXT = SC_TS + 4 };

/* ------------------------------------------------------------------ send */

/* Answer SEND_TXT_MSG: message `id` is on its way, wait_ms at most until its fate is known. */
static void mc_comp_sent(uint32_t id, bool flood, uint32_t wait_ms)
{
    uint8_t f[10] = { MC_RESP_SENT, flood ? 1 : 0 };
    mc_wr32le(f + 2, id);
    mc_wr32le(f + 6, wait_ms + MC_COMP_TMO_MARGIN);
    mc_comp_out(f, sizeof f);
}

/* SEND_TXT_MSG: a direct text to the contact named by the first bytes of its key. */
void mc_comp_cmd_send_txt(const uint8_t *cmd, int len)
{
    char text[MC_MAX_TEXT + 1];
    bool flood = true;
    const mesh_node_t *nd = mc_comp_contact(cmd + ST_PREFIX, MC_COMP_PREFIX);
    (void)len;
    if (!nd) {
        mc_comp_err(MC_ERR_NOT_FOUND);
        return;
    }
    if (cmd[ST_TYPE] != TXT_PLAIN) {         /* commands for repeaters / room servers: not offered */
        mc_comp_err(MC_ERR_UNSUPPORTED_CMD);
        return;
    }
    mc_copy_text(text, sizeof text, (const char *)cmd + ST_TEXT,
                 mc_utf8_prefix((const char *)cmd + ST_TEXT, MC_MAX_TEXT));
    if (!text[0]) {
        mc_comp_err(MC_ERR_ILLEGAL_ARG);
        return;
    }
    uint32_t app_ts = mc_rd32le(cmd + ST_TS), hash = mc_fnv((const uint8_t *)text, strlen(text));

    /* the app retrying a message we are still retrying ourselves: same answer, nothing sent */
    for (int i = 0; i < MC_COMP_SENT; i++) {
        uint32_t id = mc_comp.sent[i].id;
        if (!id || mc_comp.sent[i].to != nd->id || mc_comp.sent[i].app_ts != app_ts ||
            mc_comp.sent[i].hash != hash)
            continue;
        uint32_t wait = mc_dm_wait_ms(id, &flood);
        if (wait) {
            mc_comp_sent(id, flood, wait);
            return;
        }
    }

    uint32_t to = nd->id, id = mesh_send(to, 0, text);
    if (!id) {
        mc_comp_err(MC_ERR_TABLE_FULL);      /* too many messages waiting for their ACK, or no radio */
        return;
    }
    mc_comp.sent[mc_comp.sent_next].id = id;
    mc_comp.sent[mc_comp.sent_next].to = to;
    mc_comp.sent[mc_comp.sent_next].app_ts = app_ts;
    mc_comp.sent[mc_comp.sent_next].hash = hash;
    mc_comp.sent[mc_comp.sent_next].sent_ms = hal_ms();
    mc_comp.sent_next = (uint8_t)((mc_comp.sent_next + 1) % MC_COMP_SENT);
    mc_comp_sent(id, flood, mc_dm_wait_ms(id, &flood));
}

/* SEND_CHANNEL_TXT: a text on a channel. Answered with OK as MyMesh.cpp does
 * (channel messages have no acknowledgement to wait for). */
void mc_comp_cmd_send_chan(const uint8_t *cmd, int len)
{
    char text[MC_MAX_TEXT + 1];
    (void)len;
    if (cmd[SC_TYPE] != TXT_PLAIN) {
        mc_comp_err(MC_ERR_UNSUPPORTED_CMD);
        return;
    }
    if (cmd[SC_CHAN] >= mc_chan_count()) {
        mc_comp_err(MC_ERR_NOT_FOUND);
        return;
    }
    mc_copy_text(text, sizeof text, (const char *)cmd + SC_TEXT,
                 mc_utf8_prefix((const char *)cmd + SC_TEXT, MC_MAX_TEXT));
    if (!text[0]) {
        mc_comp_err(MC_ERR_ILLEGAL_ARG);
        return;
    }
    if (mesh_send(MESH_BROADCAST, cmd[SC_CHAN], text))
        mc_comp_ok();
    else
        mc_comp_err(MC_ERR_TABLE_FULL);
}

/* A direct message was acknowledged (called by mc_direct.c for every message,
 * also those typed on the device): if the app sent it, tell the app. */
void mc_comp_acked(uint32_t id)
{
    uint8_t f[9] = { MC_PUSH_SEND_CONFIRMED };
    if (!mc_comp.up || !mc_comp.started)
        return;
    for (int i = 0; i < MC_COMP_SENT; i++) {
        if (mc_comp.sent[i].id != id)
            continue;
        mc_wr32le(f + 1, id);
        mc_wr32le(f + 5, hal_ms() - mc_comp.sent[i].sent_ms);   /* round trip time */
        mc_comp_out(f, sizeof f);
        mc_comp.sent[i].id = 0;
        return;
    }
}

/* --------------------------------------------------------------- receive */

/* True if a queued frame is a channel message. */
static bool mc_comp_is_chan(const mc_frame_t *q)
{
    return q->buf[0] == MC_RESP_CHANNEL_MSG_RECV_V3;
}

/* Take entry i out of the queue of received messages. */
static void mc_comp_msg_drop(int i)
{
    memmove(&mc_comp.msgs[i], &mc_comp.msgs[i + 1], sizeof mc_comp.msgs[0] * (size_t)(mc_comp.msg_n - 1 - i));
    mc_comp.msg_n--;
}

/* Queue a received message (a V3 frame of len bytes) for the app and schedule
 * the "messages waiting" push. */
static void mc_comp_msg_add(const uint8_t *f, int len)
{
    if (mc_comp.msg_n == MC_COMP_MSGQ) {
        int i = 0;
        while (i < mc_comp.msg_n && !mc_comp_is_chan(&mc_comp.msgs[i]))
            i++;
        if (i == mc_comp.msg_n)
            return;                          /* only direct messages queued: the new one is not kept */
        mc_comp_msg_drop(i);
    }
    mc_frame_t *q = &mc_comp.msgs[mc_comp.msg_n++];
    q->len = (uint8_t)len;
    memcpy(q->buf, f, (size_t)len);
    mc_comp.tickle = 1;
}

/* Start a V3 message frame at f for packet k: code, SNR in quarter dB, two
 * reserved bytes. Returns the number of bytes written. */
static int mc_comp_msg_head(uint8_t *f, uint8_t code, const mc_pkt_t *k)
{
    f[0] = code;
    f[1] = (uint8_t)(int8_t)CLAMP(k->snr * MC_COMP_SNR_SCALE, INT8_MIN, INT8_MAX);
    f[2] = 0;
    f[3] = 0;
    return 1 + MC_COMP_V3_EXTRA;
}

/* Append as much of text as fits a frame (i bytes used so far), not cutting a
 * UTF-8 sequence, and queue the frame. */
static void mc_comp_msg_finish(uint8_t *f, int i, const char *text)
{
    size_t tl = mc_utf8_prefix(text, (size_t)(MC_COMP_FRAME - i));
    memcpy(f + i, text, tl);
    mc_comp_msg_add(f, i + (int)tl);
}

/* A direct text from node nd was delivered (called by mc_direct.c): k = the
 * packet, txt_type = TXT_PLAIN or TXT_SIGNED, ts = the sender's timestamp,
 * author = the 4 key bytes of the author of a signed text (room server post,
 * NULL otherwise), text = tl bytes followed by a NUL. */
void mc_comp_rx_dm(const mc_pkt_t *k, const mesh_node_t *nd, uint8_t txt_type, uint32_t ts,
                   const uint8_t *author, const char *text, int tl)
{
    uint8_t f[MC_COMP_FRAME];
    (void)tl;
    if (!mc_comp_listed(nd))
        return;
    int i = mc_comp_msg_head(f, MC_RESP_CONTACT_MSG_RECV_V3, k);
    memcpy(f + i, nd->key, MC_COMP_PREFIX);
    i += MC_COMP_PREFIX;
    f[i++] = mc_pkt_flood(k) ? k->path_len : MC_COMP_NO_PATH;
    f[i++] = txt_type;
    mc_wr32le(f + i, ts);
    i += 4;
    if (author) {
        memcpy(f + i, author, MC_TXT_AUTHOR);
        i += MC_TXT_AUTHOR;
    }
    mc_comp_msg_finish(f, i, text);
}

/* A channel text was delivered (called by mc_channel.c): k = the packet, chan =
 * the channel slot, ts = the sender's timestamp, text = "sender name: text" as
 * it came off the air, NUL terminated. */
void mc_comp_rx_chan(const mc_pkt_t *k, int chan, uint32_t ts, const char *text)
{
    uint8_t f[MC_COMP_FRAME];
    int i = mc_comp_msg_head(f, MC_RESP_CHANNEL_MSG_RECV_V3, k);
    f[i++] = (uint8_t)chan;
    f[i++] = mc_pkt_flood(k) ? k->path_len : MC_COMP_NO_PATH;
    f[i++] = TXT_PLAIN;
    mc_wr32le(f + i, ts);
    i += 4;
    mc_comp_msg_finish(f, i, text);
}

/* SYNC_NEXT_MESSAGE: hand the oldest queued message to the app, or tell it
 * there are none. An app that asked for a protocol older than 3 gets the frame
 * without the SNR and reserved bytes, under the old code. */
void mc_comp_cmd_sync_next(void)
{
    uint8_t f[MC_COMP_FRAME] = { MC_RESP_NO_MORE_MESSAGES };
    int len = 1;
    if (mc_comp.msg_n) {
        len = mc_comp.msgs[0].len;
        memcpy(f, mc_comp.msgs[0].buf, (size_t)len);
        mc_comp_msg_drop(0);
        if (mc_comp.app_ver < MC_COMP_V3) {
            f[0] = f[0] == MC_RESP_CHANNEL_MSG_RECV_V3 ? MC_RESP_CHANNEL_MSG_RECV : MC_RESP_CONTACT_MSG_RECV;
            memmove(f + 1, f + 1 + MC_COMP_V3_EXTRA, (size_t)(len - 1 - MC_COMP_V3_EXTRA));
            len -= MC_COMP_V3_EXTRA;
        }
    }
    mc_comp_out(f, len);
}
