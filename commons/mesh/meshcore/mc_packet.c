/* BlackDeck - MeshCore module: packet framing.
 *
 *   [header][transport codes 4, only route 0/3][path_len][path][payload <= 184]
 *   header   = ver<<6 | payload_type<<2 | route      (only ver 0 is accepted)
 *   path_len = (hash_size-1)<<6 | hash_count ; hash_size 1..3, count*size <= 64
 *
 * This file builds and queues outgoing packets (mc_tx), takes incoming ones
 * apart and hands the payload to the handler of its type (mc_rx), and keeps the
 * table of packet hashes that makes every packet count only once however many
 * repeaters relay it. A packet hash is SHA256(payload_type || payload)[0..8]: it
 * does not cover the path, which changes at every hop.
 *
 * Also here: the helpers for text fields that go on or come off the air.
 */
#include "mesh/meshcore/mc_i.h"

#define MC_HDR_VER_SHIFT   6                 /* header: payload version in bits 6..7 */
#define MC_HDR_TYPE_SHIFT  2                 /* header: payload type in bits 2..5 */
#define MC_HDR_TYPE_MASK   15
#define MC_HDR_ROUTE_MASK  3                 /* header: route type in bits 0..1 */

/* ----------------------------------------------------------------- text */

/* Longest prefix of s (at most max bytes) that does not cut a UTF-8 sequence. */
size_t mc_utf8_prefix(const char *s, size_t max)
{
    size_t n = strlen(s);
    if (n <= max)
        return n;
    n = max;
    while (n > 0 && ((uint8_t)s[n] & 0xC0) == 0x80)      /* s[n] is a continuation byte: back up */
        n--;
    return n;
}

/* Copy text that came off the air (n bytes at s, not necessarily terminated)
 * into d (dsz bytes): stop at NUL, replace control characters by spaces,
 * always terminate. */
void mc_copy_text(char *d, size_t dsz, const char *s, size_t n)
{
    size_t o = 0;
    for (size_t i = 0; i < n && s[i] && o + 1 < dsz; i++) {
        uint8_t c = (uint8_t)s[i];
        d[o++] = (c < 0x20 && c != '\n') || c == 0x7F ? ' ' : (char)c;
    }
    while (o > 0 && ((uint8_t)d[o - 1] & 0xC0) == 0xC0)   /* a lead byte cut off by the limit */
        o--;
    d[o] = 0;
}

/* 32-bit FNV-1a hash (a cheap fingerprint of a text, not a security measure). */
uint32_t mc_fnv(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    while (n--)
        h = (h ^ *p++) * 16777619u;
    return h;
}

/* --------------------------------------------------------- seen packets */

/* Packet hash of a payload (n bytes, at most MC_MAX_PAYLOAD) of the given type. */
void mc_pkt_hash(uint8_t type, const uint8_t *pl, int n, uint8_t out[MC_HASH_LEN])
{
    uint8_t buf[1 + MC_MAX_PAYLOAD], h[32];
    buf[0] = type;
    memcpy(buf + 1, pl, (size_t)n);
    bd_sha256(buf, (size_t)n + 1, h);
    memcpy(out, h, MC_HASH_LEN);
}

/* True if a packet with this hash was received (or sent) before. */
bool mc_seen(const uint8_t h[MC_HASH_LEN])
{
    for (int i = 0; i < MC_SEEN; i++) {
        if (!memcmp(mc_state.seen[i], h, MC_HASH_LEN))
            return true;
    }
    return false;
}

/* Remember a packet hash, overwriting the oldest one. */
void mc_mark(const uint8_t h[MC_HASH_LEN])
{
    memcpy(mc_state.seen[mc_state.seen_next], h, MC_HASH_LEN);
    mc_state.seen_next = (uint16_t)((mc_state.seen_next + 1) % MC_SEEN);
}

/* ------------------------------------------------------------- transmit */

/* Frame a payload (n bytes of the given PT_* type) and queue it for
 * transmission after delay_ms.
 * route = RT_FLOOD (path empty, our hash size) or RT_DIRECT (path given; path_len 0 = zero hop).
 * Returns the wire length, 0 on failure. hash_out (optional) gets the packet hash. */
int mc_tx(uint8_t type, uint8_t route, uint8_t path_len, const uint8_t *path,
          const uint8_t *pl, int n, int delay_ms, uint8_t *hash_out)
{
    uint8_t raw[MESH_PKT_MAX], h[MC_HASH_LEN];
    int i = 0;
    if (n <= 0 || n > MC_MAX_PAYLOAD)
        return 0;
    raw[i++] = (uint8_t)(type << MC_HDR_TYPE_SHIFT | route);
    if (route == RT_FLOOD) {
        raw[i++] = (uint8_t)((mc_state.hash_sz - 1) << 6);       /* no hops yet: repeaters append theirs */
    } else {
        if (!mc_path_len_ok(path_len))
            return 0;
        raw[i++] = path_len;
        memcpy(raw + i, path, (size_t)mc_path_bytes(path_len));
        i += mc_path_bytes(path_len);
    }
    if (i + n > MESH_PKT_MAX)
        return 0;
    memcpy(raw + i, pl, (size_t)n);
    i += n;
    mc_pkt_hash(type, pl, n, h);
    if (!mesh_tx(raw, i, delay_ms))
        return 0;
    mc_mark(h);                              /* so a repeat of our own packet is not processed */
    if (hash_out)
        memcpy(hash_out, h, MC_HASH_LEN);
    return i;
}

/* -------------------------------------------------------------- receive */

/* mesh_proto_t.rx: a packet came off the radio. Parse the frame, drop what is
 * not for a chat node, and pass the payload to the handler of its type. */
void mc_rx(const uint8_t *raw, int len, int rssi, int snr)
{
    mc_pkt_t k;
    uint8_t h[MC_HASH_LEN];
    int i = 0;
    if (!raw || len < 2 || len > MESH_PKT_MAX)
        return;
    uint8_t hdr = raw[i++];
    if (hdr >> MC_HDR_VER_SHIFT)
        return;                              /* only payload version 1 */
    k.snr = (int8_t)CLAMP(snr, INT8_MIN, INT8_MAX);
    k.route = hdr & MC_HDR_ROUTE_MASK;
    k.type = (hdr >> MC_HDR_TYPE_SHIFT) & MC_HDR_TYPE_MASK;
    if (k.route == RT_TFLOOD || k.route == RT_TDIRECT) {
        if (len < i + MC_TRANSPORT_LEN + 1)
            return;
        i += MC_TRANSPORT_LEN;               /* transport codes: region scoping, only repeaters care */
    }
    k.path_len = raw[i++];
    if (!mc_path_len_ok(k.path_len))
        return;
    int pb = mc_path_bytes(k.path_len), hops = k.path_len & MC_PATH_COUNT;
    if (i + pb > len)
        return;
    k.path = raw + i;
    i += pb;
    k.pl = raw + i;
    k.n = len - i;
    if (k.n <= 0 || k.n > MC_MAX_PAYLOAD)
        return;
    bool flood = mc_pkt_flood(&k);

    if (!flood) {
        if (k.type == PT_TRACE)
            return;
        if (k.type == PT_CONTROL && (k.pl[0] & 0x80))
            return;
        if (hops > 0) {
            /* addressed to a repeater on the way; an ACK overheard early still counts */
            if (k.type == PT_ACK && k.n >= MC_ACK_CRC)
                mc_rx_ack(k.pl, false, 0, NULL);
            return;
        }
    }
    mc_pkt_hash(k.type, k.pl, k.n, h);
    switch (k.type) {
    case PT_ACK:
        if (k.n < MC_ACK_CRC || mc_seen(h))
            break;
        mc_mark(h);
        mc_rx_ack(k.pl, flood, k.path_len, k.path);
        break;
    case PT_PATH:
    case PT_REQ:
    case PT_RESPONSE:
    case PT_TXT:
        mc_rx_datagram(&k, h, rssi, snr);
        break;
    case PT_GRP_TXT:
    case PT_GRP_DATA:
        mc_rx_group(&k, h);
        break;
    case PT_ADVERT:
        mc_rx_advert(k.pl, k.n, h, flood ? hops : 0, rssi, snr);
        break;
    case PT_MULTIPART:
        /* payload: (remaining << 4 | type)[1] + the payload of that type */
        if (k.n >= 1 + MC_ACK_CRC && (k.pl[0] & 0x0F) == PT_ACK) {   /* one of several copies of an ACK */
            mc_pkt_hash(k.type, k.pl + 1, k.n - 1, h);
            if (mc_seen(h))
                break;
            mc_mark(h);
            mc_rx_ack(k.pl + 1, false, 0, NULL);
        }
        break;
    default:
        break;
    }
}
