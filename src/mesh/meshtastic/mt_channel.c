/* BlackDeck - Meshtastic module: channels and the two kinds of encryption.
 *
 * Channels (Channels.cpp/.h): each has a name and a pre-shared key. An empty name stands for the
 * display name of the modem preset. Keys are 0 bytes (no crypto), 16 or 32 bytes; a 1-byte key n is
 * shorthand for the well-known default key with n-1 added to its last byte (0 = no crypto); other
 * short keys are zero-padded to 16 or 32 bytes. The 1-byte channel hash in the radio header is
 * xor(name) ^ xor(expanded key); it only hints at which channel a packet is on.
 *
 * Channel packets are encrypted with AES-CTR (CryptoEngine.cpp):
 *   nonce = id as u64 LE | from u32 LE | 4-byte block counter (big-endian, from 0)
 * Direct messages use PKI: key = SHA-256(X25519(our private, their public)), AES-256-CCM with an
 * 8-byte tag and nonce = id[4] | extraNonce[4] | from[4] | 0. */
#include "mesh/meshtastic/mt_i.h"

#define CHAN_NAME_MAX 12                     /* longest channel name (not 0-terminated in the settings) */

/* The well-known default key ("AQ==", the 1-byte key 1). */
static const uint8_t mt_defaultpsk[16] = { 0xd4, 0xf1, 0xbb, 0x3a, 0x20, 0x29, 0x07, 0x59,
                                           0xf0, 0xbc, 0xff, 0xab, 0xcf, 0x4e, 0x69, 0x01 };

static char chan_names[MESH_CHANS][CHAN_NAME_MAX + 1];   /* 0-terminated copies for mt_chan_label() */

/* Number of configured channels, at least 1. */
int mt_chan_n(void)
{
    return CLAMP(mcfg.mt_nchan, 1, MESH_CHANS);
}

/* Channels::getName(): name of channel i, the preset name if it has none; "" if i is out of range.
 * The result stays valid until the next call for the same channel. */
const char *mt_chan_label(int i)
{
    if (i < 0 || i >= MESH_CHANS)
        return "";
    size_t n = 0;
    while (n < sizeof mcfg.mt_chan[i].name && n < CHAN_NAME_MAX && mcfg.mt_chan[i].name[n])
        n++;
    if (!n)
        return mt_preset()->name;            /* "" = modem preset name */
    memcpy(chan_names[i], mcfg.mt_chan[i].name, n);
    chan_names[i][n] = 0;
    return chan_names[i];
}

/* Channels::getKey(): the expanded key of channel i in k.
 * Returns the key length 0 (no crypto), 16 or 32; -1 for a channel that does not exist. */
int mt_chan_key(int i, uint8_t k[32])
{
    memset(k, 0, 32);
    if (i < 0 || i >= mt_chan_n())
        return -1;
    int n = mcfg.mt_chan[i].psk_len;
    if (mcfg.mt_nchan == 0) {                /* no channel configured at all: the stock default */
        k[0] = 1;
        n = 1;
    } else {
        if (n > 32)
            n = 0;
        memcpy(k, mcfg.mt_chan[i].psk, (size_t)n);
    }
    if (n == 0)
        return i > 0 ? mt_chan_key(0, k) : 0;    /* secondary without a key uses the primary's */
    if (n == 1) {                            /* shorthand for the default key, last byte += index - 1 */
        uint8_t idx = k[0];
        memset(k, 0, 32);
        if (!idx)
            return 0;
        memcpy(k, mt_defaultpsk, 16);
        k[15] = (uint8_t)(k[15] + idx - 1);
        return 16;
    }
    if (n < 16)
        return 16;                           /* zero-padded to AES-128 */
    if (n > 16 && n < 32)
        return 32;                           /* zero-padded to AES-256 */
    return n;
}

/* True when the key of channel i is the well-known default (any of its 1-byte variants). */
bool mt_chan_is_public(int i)
{
    uint8_t k[32];
    return mt_chan_key(i, k) == 16 && !memcmp(k, mt_defaultpsk, 15);
}

/* The channel hash of channel i as it appears in the radio header; -1 for a channel that does not exist. */
int mt_chan_hash(int i)
{
    uint8_t k[32];
    int n = mt_chan_key(i, k);
    if (n < 0)
        return -1;
    const char *name = mt_chan_label(i);
    return mt_xor_hash((const uint8_t *)name, strlen(name)) ^ mt_xor_hash(k, (size_t)n);
}

/* Encrypt or decrypt (the same operation) n bytes in place with a channel key.
 * klen 0 means the channel has no encryption: the bytes are left alone. */
void mt_ctr_crypt(const uint8_t *key, int klen, uint32_t from, uint32_t id, uint8_t *buf, size_t n)
{
    uint8_t iv[16] = { 0 };                  /* id as u64 LE | from u32 LE | block counter 0 */
    mt_put32(iv, id);
    mt_put32(iv + 8, from);
    if (klen > 0)
        bd_aes_ctr(key, klen, iv, buf, n);
}

/* Build the 13-byte CCM nonce of a PKI packet: id[4] | extraNonce[4] | from[4] | 0. */
void mt_pki_nonce(uint8_t n[MT_PKI_NONCE], uint32_t from, uint32_t id, uint32_t extra)
{
    memset(n, 0, MT_PKI_NONCE);
    mt_put32(n, id);
    mt_put32(n + 4, extra);
    mt_put32(n + 8, from);
}

/* The AES-256 key we share with node `peer`, whose X25519 public key is `pub`.
 * The last result is cached, as the key agreement is slow. NULL for a weak public key. */
const uint8_t *mt_pki_key(uint32_t peer, const uint8_t pub[32])
{
    if (mt_s.kc_ok && mt_s.kc_peer == peer && !memcmp(mt_s.kc_pub, pub, 32))
        return mt_s.kc_key;
    uint8_t shared[32], any = 0;
    bd_x25519(shared, mesh_self.x_prv, pub);
    for (int i = 0; i < 32; i++)
        any |= shared[i];
    if (!any)
        return NULL;                         /* weak public key: the shared secret is all zero */
    bd_sha256(shared, 32, mt_s.kc_key);
    memcpy(mt_s.kc_pub, pub, 32);
    mt_s.kc_peer = peer;
    mt_s.kc_ok = true;
    return mt_s.kc_key;
}

#ifdef MT_TEST
/* Host tests only (tools/mesh/mt_test.c): the channel hash and key, to build packets independently. */
int mt_test_chan_hash(int i)
{
    return mt_chan_hash(i);
}

int mt_test_chan_key(int i, uint8_t k[32])
{
    return mt_chan_key(i, k);
}
#endif
