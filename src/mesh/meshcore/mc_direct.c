/* BlackDeck - MeshCore module: direct messages.
 *
 *   TXT_MSG / PATH / REQ / RESPONSE   dest_hash[1] src_hash[1] MAC[2] ciphertext
 *   ACK      crc[4] (+ 2 more bytes from current firmware: attempt, random)
 *   text     ts[4 LE] flags[1] text ; flags = txt_type<<2 | attempt&3 ; type 0 plain, 2 signed (4-byte
 *            author prefix before the text); attempt > 3 is appended as "\0" attempt after the text
 *   ack crc  SHA256(ts || flags || text || sender pub[32])[0..4]
 *   PATH     plaintext: path_len path extra_type[1] extra ; extra_type 3 = bundled ACK, 0xFF = 4 random bytes
 *
 * The hashes in front of a datagram are only the first byte of each public key,
 * so the receiver finds the sender by trying the secret of every known node with
 * that first byte until a MAC matches.
 *
 * Routing: the first message to a peer is flooded. The receiver answers a
 * flooded text with a PATH datagram (also flooded) that tells the sender which
 * repeaters the text went through and carries the ACK; the sender stores that
 * route and answers with a reciprocal PATH sent along it. From then on both
 * sides send direct, and texts are acknowledged with a plain ACK packet.
 *
 * Reliability: a message is sent up to MC_ATTEMPTS times; the last attempt
 * forgets the stored route and floods.
 *   ack timeout: flood 500 + 16 * airtime ; direct 500 + (6 * airtime + 250) * (hops + 1)
 */
#include "mesh/meshcore/mc_i.h"

#define MC_PATH_EXTRA_NONE  0xFF             /* PATH extra_type: nothing bundled, 4 random bytes follow */
#define MC_ATTEMPT_MASK     3                /* attempt number bits in the text flags byte */

/* ------------------------------------------------------------- transmit */

/* Encrypt data (n bytes) for peer p and send it as a datagram of the given
 * type: dest_hash src_hash MAC cipher(data). Flooded when asked to or when no
 * route to p is known, else sent along the stored path. Returns the wire
 * length, 0 on failure. */
static int mc_tx_datagram(uint8_t type, const mc_peer_t *p, bool flood,
                          const uint8_t *data, int n, int delay_ms)
{
    uint8_t pl[MC_MAX_PAYLOAD + 16];
    if (n + MC_MAC + 15 > MC_MAX_PAYLOAD - 2)
        return 0;
    pl[0] = p->key[0];
    pl[1] = mesh_self.ed_pub[0];
    int len = 2 + mc_encrypt(p->secret, pl + 2, data, n);
    if (flood || p->path_len == MC_PATH_UNKNOWN)
        return mc_tx(type, RT_FLOOD, 0, NULL, pl, len, delay_ms, NULL);
    return mc_tx(type, RT_DIRECT, p->path_len, p->path, pl, len, delay_ms, NULL);
}

/* PATH datagram telling `p` the route `path` (how its packet reached us), optionally
 * carrying an ACK (ack_len bytes, 0 = none). */
static void mc_tx_path_return(const mc_peer_t *p, uint8_t path_len, const uint8_t *path,
                              const uint8_t *ack, int ack_len, bool flood, int delay_ms)
{
    uint8_t d[1 + MC_MAX_PATH + 1 + 8];
    int n = 0, pb = mc_path_bytes(path_len);
    if (!mc_path_len_ok(path_len))
        return;
    d[n++] = path_len;
    memcpy(d + n, path, (size_t)pb);
    n += pb;
    if (ack_len > 0) {
        d[n++] = PT_ACK;
        memcpy(d + n, ack, (size_t)ack_len);
        n += ack_len;
    } else {
        d[n++] = MC_PATH_EXTRA_NONE;         /* dummy type + random blob: unique packet hash */
        mesh_random(d + n, 4);
        n += 4;
    }
    mc_tx_datagram(PT_PATH, p, flood, d, n, delay_ms);
}

/* Send a plain ACK packet (n bytes at ack) to p: along its path if known, else flooded. */
static void mc_tx_ack(const mc_peer_t *p, const uint8_t *ack, int n)
{
    if (p->path_len == MC_PATH_UNKNOWN)
        mc_tx(PT_ACK, RT_FLOOD, 0, NULL, ack, n, MC_ACK_DELAY, NULL);
    else
        mc_tx(PT_ACK, RT_DIRECT, p->path_len, p->path, ack, n, MC_ACK_DELAY, NULL);
}

/* ----------------------------------------------------------------- acks */

/* The pending message that the 4-byte ACK value at crc acknowledges (any of
 * its attempts), NULL if none. */
static mc_pend_t *mc_ack_match(const uint8_t *crc)
{
    uint32_t a = mc_rd32le(crc);
    if (a == 0)
        return NULL;
    for (int i = 0; i < MC_PENDING; i++) {
        mc_pend_t *q = &mc_state.pend[i];
        if (!q->used)
            continue;
        for (int k = 0; k <= q->attempt && k < MC_ATTEMPTS; k++) {
            if (q->ack[k] == a)
                return q;
        }
    }
    return NULL;
}

/* The pending message q was acknowledged: release it and tell the core.
 * Returns the id of the node it was sent to. */
static uint32_t mc_ack_done(mc_pend_t *q)
{
    uint32_t to = q->to, id = q->id;
    q->used = 0;
    mesh_acked(id, true);
    mc_comp_acked(id);
    return to;
}

/* A discrete ACK packet was received; path = the route it took when it was flooded. */
void mc_rx_ack(const uint8_t *crc, bool flood, uint8_t path_len, const uint8_t *path)
{
    mc_pend_t *q = mc_ack_match(crc);
    if (!q)
        return;
    mesh_node_t *nd = mesh_node_find(mc_ack_done(q));
    if (!flood || !nd || !nd->has_key)
        return;
    mc_peer_t *p = mc_peer_find(nd->key);
    /* we know a direct path but the peer still floods: it missed our return path, send it again */
    if (p && p->path_len != MC_PATH_UNKNOWN)
        mc_tx_path_return(p, path_len, path, NULL, 0, false, MC_RPATH_RETRY);
}

/* -------------------------------------------------------------- receive */

/* A text datagram from node nd / peer p was decrypted: d = plaintext (len bytes,
 * padding included, with one spare byte after it). Deliver it unless it is a
 * retry of one we already have, and acknowledge it either way. */
static void mc_rx_text(const mc_pkt_t *k, mesh_node_t *nd, mc_peer_t *p, uint8_t *d, int len)
{
    if (len <= MC_TXT_HDR)
        return;
    uint32_t ts = mc_rd32le(d);
    uint8_t type = d[4] >> 2;
    d[len] = 0;                              /* buffer has one spare byte */
    if (type != TXT_PLAIN && type != TXT_SIGNED)
        return;                              /* CLI data / commands: not for a chat UI */
    int off = type == TXT_SIGNED ? MC_TXT_HDR + MC_TXT_AUTHOR : MC_TXT_HDR;      /* where the text starts */
    if (len <= off)
        return;
    int tl = (int)strlen((char *)d + off);

    /* the ACK value: hash of the plaintext up to the end of the text, plus a public key */
    uint8_t buf[MC_MAX_PAYLOAD + 32], hsh[32], ack[MC_ACK_LEN];
    memcpy(buf, d, (size_t)(off + tl));
    /* plain: hashed with the sender's key; signed (room server post): with ours */
    memcpy(buf + off + tl, type == TXT_SIGNED ? mesh_self.ed_pub : p->key, 32);
    bd_sha256(buf, (size_t)(off + tl + 32), hsh);
    memcpy(ack, hsh, MC_ACK_CRC);
    int ack_len = MC_ACK_CRC;
    if (type == TXT_PLAIN) {
        ack[4] = off + tl + 1 < len ? d[off + tl + 1] : 0;     /* extended attempt byte, if any */
        mesh_random(ack + 5, 1);
        ack_len = MC_ACK_LEN;
    }

    /* a retry carries the same timestamp and text: ACK it again, show it once */
    uint32_t th = mc_fnv(d + off, (size_t)tl);
    bool dup = false;
    for (int i = 0; i < MC_RECENT; i++) {
        if (mc_state.recent[i].from == nd->id && mc_state.recent[i].ts == ts && mc_state.recent[i].h == th)
            dup = true;
    }
    if (!dup) {
        mc_state.recent[mc_state.recent_next].from = nd->id;
        mc_state.recent[mc_state.recent_next].ts = ts;
        mc_state.recent[mc_state.recent_next].h = th;
        mc_state.recent_next = (uint8_t)((mc_state.recent_next + 1) % MC_RECENT);
        static mesh_msg_t m;                 /* too big for the stack */
        memset(&m, 0, sizeof m);
        m.id = ts;
        m.from = nd->id;
        m.to = mc_rd32be(mesh_self.ed_pub);
        m.time = mesh_now() ? mesh_now() : ts;
        m.flags = MSG_DM;
        if (type == TXT_SIGNED) {            /* author = 4-byte key prefix */
            mesh_node_t *au = mesh_node_find(mc_rd32be(d + MC_TXT_HDR));
            if (au && au->name[0])
                bd_strlcpy(m.sender, au->name, sizeof m.sender);
            else
                snprintf(m.sender, sizeof m.sender, "%02X%02X%02X%02X", d[5], d[6], d[7], d[8]);
        }
        mc_copy_text(m.text, sizeof m.text, (char *)d + off, (size_t)tl);
        mesh_deliver(&m);
        mc_comp_rx_dm(k, nd, type, ts, type == TXT_SIGNED ? d + MC_TXT_HDR : NULL, (char *)d + off, tl);
    }
    mc_time_heard(ts);

    /* a flooded text is answered with the route it took (carrying the ACK), a direct one with a bare ACK */
    if (mc_pkt_flood(k))
        mc_tx_path_return(p, k->path_len, k->path, ack, ack_len, true, MC_ACK_DELAY);
    else
        mc_tx_ack(p, ack, ack_len);
}

/* A PATH datagram from peer p was decrypted (d, len): store the route it
 * carries, handle a bundled ACK, and return the favour if it was flooded. */
static void mc_rx_path(const mc_pkt_t *k, mc_peer_t *p, const uint8_t *d, int len)
{
    uint8_t pl = d[0];
    if (!mc_path_len_ok(pl))
        return;
    int pb = mc_path_bytes(pl);
    if (1 + pb + 1 > len)
        return;
    p->path_len = pl;
    memcpy(p->path, d + 1, (size_t)pb);
    mc_comp_path(p->key);
    uint8_t extra_type = d[1 + pb] & 0x0F;   /* a payload type */
    const uint8_t *extra = d + 1 + pb + 1;
    int extra_len = len - (1 + pb + 1);
    if (extra_type == PT_ACK && extra_len >= MC_ACK_CRC) {
        mc_pend_t *q = mc_ack_match(extra);
        if (q)
            mc_ack_done(q);
    }
    /* reciprocal path, sent directly along the route just learned */
    if (mc_pkt_flood(k))
        mc_tx_path_return(p, k->path_len, k->path, NULL, 0, false, MC_RPATH_DELAY);
}

/* A TXT / PATH / REQ / RESPONSE packet was received (h = its packet hash). If it
 * is for us, find out who sent it by trial decryption and handle the content. */
void mc_rx_datagram(const mc_pkt_t *k, const uint8_t h[MC_HASH_LEN], int rssi, int snr)
{
    static uint8_t d[MC_MAX_PAYLOAD + 1];    /* plaintext + a terminating NUL */
    if (k->n <= 2 + MC_MAC)
        return;
    if (mc_seen(h))
        return;
    mc_mark(h);
    if (k->type != PT_TXT && k->type != PT_PATH)
        return;                              /* REQ / RESPONSE: not supported */
    if (k->pl[0] != mesh_self.ed_pub[0])
        return;                              /* dest_hash is not ours */
    int tried = 0, cnt = mesh_node_count();
    for (int i = 0; i < cnt && tried < MC_MATCH_MAX; i++) {
        mesh_node_t *nd = mesh_node_at(i);
        if (!nd || !nd->has_key || nd->key[0] != k->pl[1])
            continue;                        /* src_hash does not match this node */
        tried++;
        mc_peer_t *p = mc_peer_get(nd->key);
        if (!p)
            continue;
        int len = mc_decrypt(p->secret, d, k->pl + 2, k->n - 2);
        if (len <= 0)
            continue;
        int hops;
        if (mc_pkt_flood(k))
            hops = k->path_len & MC_PATH_COUNT;
        else
            hops = p->path_len != MC_PATH_UNKNOWN ? (p->path_len & MC_PATH_COUNT) : 0;
        mesh_node_heard(nd, rssi, snr, hops);
        if (k->type == PT_PATH)
            mc_rx_path(k, p, d, len);
        else
            mc_rx_text(k, nd, p, d, len);
        return;
    }
}

/* ----------------------------------------------------------------- send */

/* One attempt of a pending direct message: build the text datagram, note the
 * ACK to expect and set the retry deadline. false if it could not be queued. */
static bool mc_dm_attempt(mc_pend_t *q)
{
    mesh_node_t *nd = mesh_node_find(q->to);
    if (!nd || !nd->has_key)
        return false;
    mc_peer_t *p = mc_peer_get(nd->key);
    if (!p)
        return false;
    uint8_t d[MC_TXT_HDR + MC_MAX_TEXT + 32], hsh[32];
    int tl = (int)strlen(q->text);
    mc_wr32le(d, q->ts);
    d[4] = q->attempt & MC_ATTEMPT_MASK;     /* TXT_TYPE_PLAIN */
    memcpy(d + MC_TXT_HDR, q->text, (size_t)tl);
    /* expected ACK = SHA256(ts || flags || text || our public key)[0..4]; the key is not sent */
    memcpy(d + MC_TXT_HDR + tl, mesh_self.ed_pub, 32);
    bd_sha256(d, (size_t)(MC_TXT_HDR + tl + 32), hsh);
    q->ack[q->attempt] = mc_rd32le(hsh);
    if (q->ack[q->attempt] == 0)
        q->ack[q->attempt] = 1;              /* 0 means "none" */

    /* the last attempt gives up on the stored route and floods */
    if (q->attempt > 0 && q->attempt == MC_ATTEMPTS - 1 && q->direct)
        p->path_len = MC_PATH_UNKNOWN;
    q->direct = p->path_len != MC_PATH_UNKNOWN;
    int wire = mc_tx_datagram(PT_TXT, p, false, d, MC_TXT_HDR + tl, 0);
    if (!wire)
        return false;
    q->wire = (uint8_t)wire;
    uint32_t air = mesh_airtime_ms(wire);
    uint32_t tmo;                            /* ms to wait for the ACK, as the stock firmware */
    if (q->direct)
        tmo = 500 + (air * 6 + 250) * ((uint32_t)(p->path_len & MC_PATH_COUNT) + 1);
    else
        tmo = 500 + 16 * air;
    q->deadline_ms = hal_ms() + tmo;
    return true;
}

/* Send text to node `to`. Returns the message id (the expected ACK of the first
 * attempt), 0 on failure: no free slot, unknown node, nothing to send. */
uint32_t mc_dm_send(uint32_t to, const char *text)
{
    mc_pend_t *q = NULL;
    for (int i = 0; i < MC_PENDING; i++) {
        if (!mc_state.pend[i].used) {
            q = &mc_state.pend[i];
            break;
        }
    }
    if (!q)
        return 0;                            /* too many messages still waiting for their ACK */
    memset(q, 0, sizeof *q);
    q->to = to;
    q->ts = mc_next_ts();
    size_t tl = mc_utf8_prefix(text, MC_MAX_TEXT);
    memcpy(q->text, text, tl);
    if (!tl || !mc_dm_attempt(q))
        return 0;
    q->id = q->ack[0];
    q->used = 1;
    return q->id;
}

/* How long, at most, until the fate of the pending message `id` is known: the
 * rest of the current attempt plus every attempt still to come (each taken as
 * the slower of a flood and a repeat of the current one). 0 if `id` is not
 * pending. *flood (optional): the current attempt was flooded. */
uint32_t mc_dm_wait_ms(uint32_t id, bool *flood)
{
    for (int i = 0; i < MC_PENDING; i++) {
        mc_pend_t *q = &mc_state.pend[i];
        if (!q->used || q->id != id)
            continue;
        uint32_t now = hal_ms();
        uint32_t left = mc_after(now, q->deadline_ms) ? 0 : q->deadline_ms - now;
        uint32_t flood_tmo = 500 + 16 * mesh_airtime_ms(q->wire);
        if (flood)
            *flood = !q->direct;
        return left + (uint32_t)(MC_ATTEMPTS - 1 - q->attempt) * MAX(left, flood_tmo) + 1;
    }
    return 0;
}

/* Node `to` is being deleted: give up on the messages still waiting for its ACK. */
void mc_dm_forget(uint32_t to)
{
    for (int i = 0; i < MC_PENDING; i++) {
        mc_pend_t *q = &mc_state.pend[i];
        if (!q->used || q->to != to)
            continue;
        q->used = 0;
        mesh_acked(q->id, false);
    }
}

/* Periodic work: send the next attempt of every message whose ACK did not come
 * in time, or report it as failed when the attempts are used up. */
void mc_dm_tick(uint32_t now_ms)
{
    for (int i = 0; i < MC_PENDING; i++) {
        mc_pend_t *q = &mc_state.pend[i];
        if (!q->used || !mc_after(now_ms, q->deadline_ms))
            continue;
        if (q->attempt + 1 < MC_ATTEMPTS) {
            q->attempt++;
            if (mc_dm_attempt(q))
                continue;
        }
        q->used = 0;
        mesh_acked(q->id, false);
    }
}
