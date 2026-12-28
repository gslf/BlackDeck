/* BlackDeck - Meshtastic module: reading a packet - the radio header, decryption, the Data message
 * inside, and the hop arithmetic based on the header.
 *
 * On air: 16-byte header (see MT_OFF_* in mt_i.h) followed by the encrypted Data message; for PKI
 * packets the ciphertext is followed by an 8-byte CCM tag and the 4-byte extra nonce. */
#include "mesh/meshtastic/mt_i.h"

uint8_t mt_plain[256];                       /* decrypted payload of the packet being received */
int     mt_plain_n;                          /* its length */

/* Field numbers of the Data message (mesh.proto). */
enum {
    DATA_PORTNUM = 1, DATA_PAYLOAD = 2, DATA_WANT_RESPONSE = 3, DATA_DEST = 4, DATA_SOURCE = 5,
    DATA_REQUEST_ID = 6, DATA_REPLY_ID = 7, DATA_EMOJI = 8, DATA_BITFIELD = 9, DATA_XEDDSA_SIG = 10
};
#define DATA_SIG_MAX 64                      /* longest signature nanopb accepts in field 10 */

/* Unpack the 16-byte radio header at p. */
void mt_hdr_parse(mt_hdr_t *h, const uint8_t *p)
{
    uint8_t flags = p[MT_OFF_FLAGS];
    h->to = mt_get32(p + MT_OFF_TO);
    h->from = mt_get32(p + MT_OFF_FROM);
    h->id = mt_get32(p + MT_OFF_ID);
    h->hop_limit = flags & MT_FLAG_HOP_MASK;
    h->want_ack = (flags >> 3) & 1;          /* MT_FLAG_WANT_ACK */
    h->hop_start = flags >> MT_FLAG_START_SHIFT;
    h->chash = p[MT_OFF_CHASH];
    h->next_hop = p[MT_OFF_NEXT_HOP];
    h->relay = p[MT_OFF_RELAY];
}

/* Parse a Data message. This is how we tell the right key from a wrong one, so it is as strict as
 * nanopb: known fields must have the right wire type, and the port number must be present.
 * d->payload points into buf. */
bool mt_data_decode(const uint8_t *buf, int n, mt_data_t *d)
{
    /* expected wire type of fields 1..10, indexed by field number */
    static const int8_t wire_type[DATA_XEDDSA_SIG + 1] = {
        -1, MT_WT_VARINT, MT_WT_BYTES, MT_WT_VARINT, MT_WT_FIXED32, MT_WT_FIXED32, MT_WT_FIXED32,
        MT_WT_FIXED32, MT_WT_FIXED32, MT_WT_VARINT, MT_WT_BYTES
    };
    mt_pbr_t r = { buf, buf + n };
    mt_pbf_t f;
    int rc;
    memset(d, 0, sizeof *d);
    while ((rc = mt_pb_next(&r, &f)) > 0) {
        if (f.field <= DATA_XEDDSA_SIG && wire_type[f.field] != f.wt)
            return false;
        switch (f.field) {
        case DATA_PORTNUM:
            d->port = (uint32_t)f.val;
            break;
        case DATA_PAYLOAD:
            if (f.len > MT_DATA_MAX)
                return false;
            d->payload = f.data;
            d->plen = (int)f.len;
            break;
        case DATA_WANT_RESPONSE:
            d->want_response = f.val != 0;
            break;
        case DATA_REQUEST_ID:
            d->request_id = (uint32_t)f.val;
            break;
        case DATA_REPLY_ID:
            d->reply_id = (uint32_t)f.val;
            break;
        case DATA_BITFIELD:
            d->has_bitfield = true;
            d->bitfield = (uint32_t)f.val;
            break;
        case DATA_XEDDSA_SIG:
            if (f.len > DATA_SIG_MAX)
                return false;
            break;
        default:
            break;
        }
    }
    if (rc < 0 || !d->port)
        return false;
    if (d->has_bitfield && (d->bitfield & MT_BITFIELD_WANT_RESPONSE))
        d->want_response = true;
    return true;
}

/* Router perhapsDecode(): decrypt the n payload bytes at enc of a packet with header *h.
 * A packet with channel hash 0 addressed to us is tried as PKI first (when we know the sender's
 * key), then every channel whose hash matches is tried in turn. A channel-encrypted text addressed
 * to us alone is accepted (the firmware refuses it outside licensed mode: see mt_i.h).
 * Returns 1: decoded (mt_plain holds the plaintext, *d the Data message, *chan the channel index),
 * 0: no key fits. */
int mt_pkt_decode(const mt_hdr_t *h, const uint8_t *enc, int n, mt_data_t *d, int *chan)
{
    if (n <= 0 || n > MESH_PKT_MAX - MT_HDR)
        return 0;
    *chan = 0;
    if (h->chash == 0 && h->to == mt_s.me && n > MT_PKC_OVERHEAD) {
        mesh_node_t *sender = mesh_node_find(h->from);
        const uint8_t *key = sender && sender->has_key ? mt_pki_key(h->from, sender->key) : NULL;
        if (key) {
            uint8_t nonce[MT_PKI_NONCE];
            int m = n - MT_PKC_OVERHEAD;     /* ciphertext length; the tag follows, then the extra nonce */
            memcpy(mt_plain, enc, (size_t)n);
            mt_pki_nonce(nonce, h->from, h->id, mt_get32(mt_plain + n - 4));
            if (bd_aes_ccm_dec(key, 32, nonce, NULL, 0, mt_plain, (size_t)m, mt_plain + m, MT_PKC_TAG))
                return mt_data_decode(mt_plain, mt_plain_n = m, d) ? 1 : 0;
        }
    }
    uint8_t key[32];
    for (int i = 0; i < mt_chan_n(); i++) {
        int klen = mt_chan_key(i, key);
        if (klen < 0 || mt_chan_hash(i) != h->chash)
            continue;
        memcpy(mt_plain, enc, (size_t)n);
        mt_ctr_crypt(key, klen, h->from, h->id, mt_plain, (size_t)n);
        if (!mt_data_decode(mt_plain, n, d))
            continue;                        /* same hash, different key */
        *chan = i;
        mt_plain_n = n;
        return 1;
    }
    return 0;
}

/* NodeDB getHopsAway(): how many hops the packet has travelled; -1 = unknown.
 * hop_start 0 only means "zero hops allowed" when the sender is recent enough to send a bitfield. */
int mt_hops_away(const mt_hdr_t *h, bool has_bitfield)
{
    if (h->hop_start == 0 && !has_bitfield)
        return -1;
    if (h->hop_start < h->hop_limit)
        return -1;
    return h->hop_start - h->hop_limit;
}

/* The hop limit for packets we originate: the setting (at most 7), 3 if it is not set. */
uint8_t mt_cfg_hops(void)
{
    return mcfg.hop_limit ? (uint8_t)MIN(mcfg.hop_limit, MT_HOPS_MAX) : 3;
}

/* RoutingModule::getHopLimitForResponse(): the hop limit for an answer to the packet with header *h,
 * which reached us over `hops` hops (-1 unknown): a little more than the way in, never less. */
uint8_t mt_resp_hops(const mt_hdr_t *h, int hops)
{
    if (hops >= 0) {
        if (hops > mt_cfg_hops())
            return (uint8_t)hops;
        if (h->hop_start == 0)
            return 0;
        if (hops + 2 < mt_cfg_hops())
            return (uint8_t)(hops + 2);
    }
    return mt_cfg_hops();
}
