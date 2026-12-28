/* BlackDeck - MeshCore module: channel (group) messages.
 *
 * A channel is a name and a 16-byte key shared by its members; slot 0 is the
 * well-known Public channel unless the user gave it a key of its own.
 *
 *   GRP_TXT  channel_hash[1] MAC[2] ciphertext ; channel_hash = SHA256(key16)[0]
 *   secret   the 16-byte key followed by 16 zero bytes (envelope: mc_crypt.c)
 *   plain    ts[4 LE] 0 "sender name: text"       (text part <= 160 bytes, MAX_TEXT_LEN)
 *
 * Channel messages are always flooded and never acknowledged. The closest thing
 * to a confirmation is hearing a repeater relay our own packet, which is
 * reported to the core as "acked".
 */
#include "mesh/meshcore/mc_i.h"

#define MC_CHAN_KEY   16                     /* channel key bytes */
#define MC_NAME_MAX   31                     /* bytes of our name put in front of a channel text */

/* Public channel key (base64 "izOH6cXN6mrJ5e26oRXNcg=="), channel hash 0x11 */
static const uint8_t mc_public_key[MC_CHAN_KEY] = {
    0x8b, 0x33, 0x87, 0xe9, 0xc5, 0xcd, 0xea, 0x6a, 0xc9, 0xe5, 0xed, 0xba, 0xa1, 0x15, 0xcd, 0x72 };

/* mesh_proto_t.chan_count: number of channel slots in use (at least the Public one). */
int mc_chan_count(void)
{
    return CLAMP((int)mcfg.mc_nchan, 1, MESH_CHANS);
}

/* mesh_proto_t.chan_name: display name of channel i, "" when out of range. */
const char *mc_chan_name(int i)
{
    if (i < 0 || i >= mc_chan_count())
        return "";
    if (i == 0 && !mcfg.mc_chan[0].name[0])
        return "Public";
    return mcfg.mc_chan[i].name;
}

/* Secret and channel hash of slot i. false: the slot has no key.
 * secret = key followed by 16 zero bytes. */
bool mc_chan_secret(int i, uint8_t secret[32], uint8_t *hash)
{
    uint8_t h[32];
    const uint8_t *k = mcfg.mc_chan[i].key;
    if (mc_all_zero(k, MC_CHAN_KEY)) {
        if (i != 0)
            return false;
        k = mc_public_key;
    }
    memcpy(secret, k, MC_CHAN_KEY);
    memset(secret + MC_CHAN_KEY, 0, 32 - MC_CHAN_KEY);
    bd_sha256(k, MC_CHAN_KEY, h);
    *hash = h[0];
    return true;
}

/* A GRP_TXT / GRP_DATA packet was received (h = its packet hash): find the
 * channel it belongs to by trial decryption and deliver the text. */
void mc_rx_group(const mc_pkt_t *k, const uint8_t h[MC_HASH_LEN])
{
    static uint8_t d[MC_MAX_PAYLOAD + 1];    /* plaintext + a terminating NUL */
    if (k->n <= 1 + MC_MAC)
        return;
    if (mc_seen(h)) {
        for (int i = 0; i < MC_SENT; i++) {                     /* a repeater relayed our message */
            if (mc_state.sent[i].id && !memcmp(mc_state.sent[i].hash, h, MC_HASH_LEN)) {
                uint32_t id = mc_state.sent[i].id;
                mc_state.sent[i].id = 0;
                mesh_acked(id, true);
            }
        }
        return;
    }
    mc_mark(h);
    if (k->type != PT_GRP_TXT)
        return;
    for (int c = 0; c < mc_chan_count(); c++) {
        uint8_t secret[32], ch;
        if (!mc_chan_secret(c, secret, &ch) || ch != k->pl[0])
            continue;
        int len = mc_decrypt(secret, d, k->pl + 1, k->n - 1);
        if (len < MC_TXT_HDR)
            continue;                        /* wrong MAC: another channel with the same hash byte */
        if (d[4] >> 2)
            return;                          /* only plain text */
        d[len] = 0;
        static mesh_msg_t m;                 /* too big for the stack */
        memset(&m, 0, sizeof m);
        uint32_t ts = mc_rd32le(d);
        /* the text is "sender name: text"; without a separator the sender stays empty */
        const char *t = (const char *)d + MC_TXT_HDR, *sep = strstr(t, ": ");
        m.id = ts;
        m.to = MESH_BROADCAST;
        m.chan = (uint8_t)c;
        m.time = mesh_now() ? mesh_now() : ts;
        if (sep && sep > t) {
            mc_copy_text(m.sender, sizeof m.sender, t, (size_t)(sep - t));
            t = sep + 2;
        }
        mc_copy_text(m.text, sizeof m.text, t, strlen(t));
        mesh_deliver(&m);
        mc_comp_rx_chan(k, c, ts, (const char *)d + MC_TXT_HDR);
        return;
    }
}

/* Send text on channel chan, prefixed with our name. Returns the message id (a
 * counter with the top bit set, so never 0), 0 on failure. */
uint32_t mc_chan_send(int chan, const char *text)
{
    uint8_t secret[32], pl[1 + MC_MAC + MC_TXT_HDR + MC_MAX_TEXT + 16], d[MC_TXT_HDR + MC_MAX_TEXT + 1];
    uint8_t h[MC_HASH_LEN];
    if (chan < 0 || chan >= mc_chan_count() || !mc_chan_secret(chan, secret, &pl[0]))
        return 0;
    const char *name = mesh_self.name ? mesh_self.name : "";
    size_t nl = mc_utf8_prefix(name, MC_NAME_MAX);
    mc_wr32le(d, mc_next_ts());
    d[4] = 0;                                /* flags: plain text, attempt 0 */
    memcpy(d + MC_TXT_HDR, name, nl);
    memcpy(d + MC_TXT_HDR + nl, ": ", 2);
    size_t tl = mc_utf8_prefix(text, MC_MAX_TEXT - nl - 2);     /* name, separator and text share the limit */
    if (!tl)
        return 0;
    memcpy(d + MC_TXT_HDR + nl + 2, text, tl);
    int n = 1 + mc_encrypt(secret, pl + 1, d, (int)(MC_TXT_HDR + nl + 2 + tl));
    if (!mc_tx(PT_GRP_TXT, RT_FLOOD, 0, NULL, pl, n, 0, h))
        return 0;
    /* remember the packet so that a repeat of it can be reported as delivered */
    uint32_t id = ++mc_state.seq | 0x80000000u;
    memcpy(mc_state.sent[mc_state.sent_next].hash, h, MC_HASH_LEN);
    mc_state.sent[mc_state.sent_next].id = id;
    mc_state.sent_next = (uint8_t)((mc_state.sent_next + 1) % MC_SENT);
    return id;
}
