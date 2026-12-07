/* BlackDeck - MeshCore module: payload encryption and the peer table.
 *
 * Every encrypted payload (direct datagram or channel message) uses the same
 * envelope, built from a 32-byte secret:
 *
 *   MAC[2] ciphertext
 *   ciphertext = AES-128-ECB(key = secret[0..16], plaintext zero padded to 16 bytes)
 *   MAC        = HMAC-SHA256(key = secret[0..32], ciphertext)[0..2]   (encrypt-then-MAC)
 *
 * For a direct message the secret is X25519(our Ed25519 key, peer Ed25519 key),
 * as computed by orlp's ed25519_key_exchange; for a channel it is the 16-byte
 * channel key followed by 16 zero bytes (mc_channel.c).
 *
 * The key exchange is expensive, so the secrets are cached in a small peer
 * table, which also remembers the route to each peer once it is known.
 */
#include "mesh/meshcore/mc_i.h"

#define MC_AES_BLOCK  16
#define MC_AES_KEY    16                     /* bytes of the secret used as the AES key */

/* --------------------------------------------------------------- cipher */

/* Encrypt the n bytes at src into dst as MAC + ciphertext. dst must hold MC_MAC
 * + n rounded up to 16; returns the length written. */
int mc_encrypt(const uint8_t secret[32], uint8_t *dst, const uint8_t *src, int n)
{
    int enc = (n + MC_AES_BLOCK - 1) / MC_AES_BLOCK * MC_AES_BLOCK;
    uint8_t mac[32];
    memset(dst + MC_MAC, 0, (size_t)enc);
    memcpy(dst + MC_MAC, src, (size_t)n);
    bd_aes_ecb(secret, MC_AES_KEY, true, dst + MC_MAC, (size_t)enc / MC_AES_BLOCK);
    bd_hmac_sha256(secret, 32, dst + MC_MAC, (size_t)enc, mac);
    memcpy(dst, mac, MC_MAC);
    return MC_MAC + enc;
}

/* Check the MAC of the n bytes at src (MAC + ciphertext) and decrypt them into
 * dst, which must hold n - MC_MAC + 1 bytes. Returns the plaintext length (a
 * multiple of 16, padding included), 0 = rejected. */
int mc_decrypt(const uint8_t secret[32], uint8_t *dst, const uint8_t *src, int n)
{
    uint8_t mac[32];
    int enc = n - MC_MAC;
    if (enc <= 0 || enc % MC_AES_BLOCK || enc > MC_MAX_PAYLOAD)
        return 0;
    bd_hmac_sha256(secret, 32, src + MC_MAC, (size_t)enc, mac);
    if (((mac[0] ^ src[0]) | (mac[1] ^ src[1])) != 0)
        return 0;
    memcpy(dst, src + MC_MAC, (size_t)enc);
    bd_aes_ecb(secret, MC_AES_KEY, false, dst, (size_t)enc / MC_AES_BLOCK);
    return enc;
}

/* ---------------------------------------------------------------- peers */

/* The table entry of a public key, NULL if there is none. Does not count as a
 * use (for looking at the table: listing routes, forgetting a peer). */
mc_peer_t *mc_peer_peek(const uint8_t key[32])
{
    for (int i = 0; i < MC_PEERS; i++) {
        mc_peer_t *p = &mc_state.peers[i];
        if (p->used && !memcmp(p->key, key, 32))
            return p;
    }
    return NULL;
}

/* The table entry of a public key, NULL if there is none. Counts as a use. */
mc_peer_t *mc_peer_find(const uint8_t key[32])
{
    mc_peer_t *p = mc_peer_peek(key);
    if (p)
        p->lru = ++mc_state.lru;
    return p;
}

/* Secret + route for a public key, computing the secret and taking a free (or
 * the least recently used) entry when the key is new. NULL if the key is
 * unusable (all-zero shared secret). */
mc_peer_t *mc_peer_get(const uint8_t key[32])
{
    mc_peer_t *p = mc_peer_find(key);
    if (p)
        return p;
    uint8_t secret[32];
    bd_ed25519_key_exchange(secret, key, mesh_self.ed_prv);
    if (mc_all_zero(secret, 32))
        return NULL;
    p = &mc_state.peers[0];
    for (int i = 0; i < MC_PEERS; i++) {
        if (!mc_state.peers[i].used) {
            p = &mc_state.peers[i];
            break;
        }
        if (mc_state.peers[i].lru < p->lru)
            p = &mc_state.peers[i];
    }
    memset(p, 0, sizeof *p);
    p->used = 1;
    p->path_len = MC_PATH_UNKNOWN;
    memcpy(p->key, key, 32);
    memcpy(p->secret, secret, 32);
    p->lru = ++mc_state.lru;
    return p;
}
