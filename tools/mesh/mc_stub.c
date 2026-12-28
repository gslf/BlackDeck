/* BlackDeck - test scaffolding for tools/mesh/mc_test.c (host only, never in the firmware).
 *
 * 1. A fake mesh core: several independent "devices" (settings, identity, node
 *    list, delivered messages, ack results) behind the globals of mesh.h, a
 *    transmit log and a virtual clock. stub_use(i) selects the device.
 *    (The fake phone of the phone app link, hal_bt_link_*, is in mc_test_phone.c.)
 * 2. Unless MC_REAL_CRYPTO is defined: the crypto.h functions the module needs,
 *    on top of OpenSSL, so that the module is tested against an independent
 *    implementation (with MC_REAL_CRYPTO the files of commons/mesh/crypto/ are linked instead).
 *    Ed25519 signing with an expanded key is done by remembering the seed of
 *    every key pair made by bd_ed25519_keypair().
 */
#include "mesh/mesh.h"
#include "mesh/crypto/crypto.h"

/* ------------------------------------------------------------ fake core */
#define STUB_DEVS 4
#define STUB_MSGS 32
#define STUB_TXQ  64
#define STUB_OUTS 8

typedef struct {
    mesh_cfg_t cfg;
    mesh_self_t self;
    mesh_node_t nodes[MESH_NODES_MAX];
    int n_nodes;
    mesh_msg_t msgs[STUB_MSGS];
    int n_msgs;
    struct {
        uint32_t id;
        bool ok;
    } acks[STUB_MSGS];
    int n_acks;
    mesh_msg_t outs[STUB_OUTS]; /* texts sent through mesh_send(): the device's own chat */
    int n_outs;
    uint32_t now; /* unix time, 0 = clock not set */
    bool has_pos;
    int32_t lat, lon;
} stub_dev_t;
typedef struct {
    int dev, len;
    uint32_t due_ms;
    uint8_t pkt[MESH_PKT_MAX];
} stub_tx_t;

stub_dev_t stub_dev[STUB_DEVS];
stub_tx_t stub_txq[STUB_TXQ];
int stub_ntx;
uint32_t stub_ms = 1000;
uint32_t stub_tx_total;
bool stub_tx_discard; /* fuzzing: count transmissions, do not store them */
static int cur;

mesh_cfg_t mcfg;
mesh_self_t mesh_self;
const mesh_region_t mesh_regions[] = {
    { "UNSET", 0, 0, 0, 0 },
    { "EU_868", 863000000, 870000000, 10, 14 },
    { "EU_433", 433050000, 434790000, 10, 10 },
    { "US", 902000000, 928000000, 100, 22 },
    { "ANZ", 915000000, 928000000, 100, 22 },
    { "UK_868", 863000000, 870000000, 10, 14 },
};
const int mesh_n_regions = 6;

/* Make device i the current one: park the globals of the device in use, load those of i. */
void stub_use(int i)
{
    stub_dev[cur].cfg = mcfg;
    stub_dev[cur].self = mesh_self;
    cur = i;
    mcfg = stub_dev[cur].cfg;
    mesh_self = stub_dev[cur].self;
}

/* Index of the current device. */
int stub_cur(void)
{
    return cur;
}

/* ---- the services of mesh.h, each acting on the current device ---- */

/* Settings are never written anywhere: only the number of saves is counted. */
int stub_cfg_saves;
void mesh_cfg_save(void)
{
    stub_cfg_saves++;
}

/* The firmware settings (core/bd.h): the module only touches the device name. */
cfg_t cfg;
void cfg_save(void)
{
    stub_cfg_saves++;
}

/* The core's send: hand the text to the module and keep it as the device's chat would. */
uint32_t mesh_send(uint32_t to, int chan, const char *text)
{
    stub_dev_t *d = &stub_dev[cur];
    uint32_t id = text[0] ? mesh_mc.send(to, chan, text) : 0;
    if (!id)
        return 0;
    if (d->n_outs == STUB_OUTS) {
        memmove(d->outs, d->outs + 1, sizeof d->outs[0] * (STUB_OUTS - 1));
        d->n_outs--;
    }
    mesh_msg_t *m = &d->outs[d->n_outs++];
    memset(m, 0, sizeof *m);
    m->id = id;
    m->to = to;
    m->chan = (uint8_t)chan;
    m->flags = (uint8_t)(MSG_OUT | (to != MESH_BROADCAST ? MSG_DM : 0));
    bd_strlcpy(m->text, text, sizeof m->text);
    return id;
}

/* Battery voltage and file system use: fixed figures the tests look for. */
int mesh_batt_mv(void)
{
    return 3950;
}

bool hal_fs_usage(const char *mount, uint64_t *total, uint64_t *free_)
{
    if (strcmp(mount, "/int"))
        return false;
    *total = 4096 * 1024;
    *free_ = 1024 * 1024;
    return true;
}

/* Node list: number of entries. */
int mesh_node_count(void)
{
    return stub_dev[cur].n_nodes;
}

/* Node list: entry i, NULL when out of range. */
mesh_node_t *mesh_node_at(int i)
{
    return i >= 0 && i < stub_dev[cur].n_nodes ? &stub_dev[cur].nodes[i] : NULL;
}

/* Node list: the entry with this id, NULL if unknown. */
mesh_node_t *mesh_node_find(uint32_t id)
{
    stub_dev_t *d = &stub_dev[cur];
    for (int i = 0; i < d->n_nodes; i++)
        if (d->nodes[i].id == id)
            return &d->nodes[i];
    return NULL;
}

/* Node list: find or create (zeroed); evicts the one heard longest ago when full. */
mesh_node_t *mesh_node_get(uint32_t id)
{
    stub_dev_t *d = &stub_dev[cur];
    mesh_node_t *n = mesh_node_find(id);
    if (n)
        return n;
    if (d->n_nodes < MESH_NODES_MAX)
        n = &d->nodes[d->n_nodes++];
    else {
        n = &d->nodes[0];
        for (int i = 1; i < d->n_nodes; i++)
            if (d->nodes[i].heard_ms < n->heard_ms)
                n = &d->nodes[i];
    }
    memset(n, 0, sizeof *n);
    n->id = id;
    return n;
}

/* Record the signal figures and the time a node was heard. */
void mesh_node_heard(mesh_node_t *n, int rssi, int snr_db, int hops)
{
    n->rssi = (int16_t)rssi;
    n->snr = (int8_t)snr_db;
    n->hops = (uint8_t)hops;
    n->heard_ms = stub_ms;
}

/* Save / unsave a node as a contact. */
void mesh_node_set_fav(mesh_node_t *n, bool fav)
{
    n->fav = fav;
}

/* Node list: remove an entry, telling the module first, as the core does. */
bool mesh_node_delete(uint32_t id)
{
    stub_dev_t *d = &stub_dev[cur];
    mesh_node_t *n = mesh_node_find(id);
    if (!n)
        return false;
    if (mesh_mc.node_removed)
        mesh_mc.node_removed(id);
    memmove(n, n + 1, sizeof *n * (size_t)(d->nodes + d->n_nodes - 1 - n));
    d->n_nodes--;
    return true;
}

/* A text arrived: append it to the list of delivered messages (the oldest is dropped when full). */
void mesh_deliver(const mesh_msg_t *m)
{
    stub_dev_t *d = &stub_dev[cur];
    if (d->n_msgs == STUB_MSGS) {
        memmove(d->msgs, d->msgs + 1, sizeof d->msgs[0] * (STUB_MSGS - 1));
        d->n_msgs--;
    }
    d->msgs[d->n_msgs++] = *m;
}

/* An outgoing message was confirmed (ok) or given up on: append to the list of ack results. */
void mesh_acked(uint32_t id, bool ok)
{
    stub_dev_t *d = &stub_dev[cur];
    if (d->n_acks == STUB_MSGS) {
        memmove(d->acks, d->acks + 1, sizeof d->acks[0] * (STUB_MSGS - 1));
        d->n_acks--;
    }
    d->acks[d->n_acks].id = id;
    d->acks[d->n_acks++].ok = ok;
}

/* Queue a packet for the simulated air, due after delay_ms. Aborts on nonsense arguments. */
bool mesh_tx(const uint8_t *pkt, int len, int delay_ms)
{
    if (len <= 0 || len > MESH_PKT_MAX || delay_ms < 0) {
        fprintf(stderr, "stub: bad mesh_tx(len=%d, delay=%d)\n", len, delay_ms);
        abort();
    }
    stub_tx_total++;
    if (stub_tx_discard)
        return true;
    if (stub_ntx == STUB_TXQ)
        return false;
    stub_tx_t *t = &stub_txq[stub_ntx++];
    t->dev = cur;
    t->len = len;
    t->due_ms = stub_ms + (uint32_t)delay_ms;
    memcpy(t->pkt, pkt, (size_t)len);
    return true;
}

/* Unix time of the current device: its clock offset plus the virtual time, 0 if it has no clock. */
uint32_t mesh_now(void)
{
    return stub_dev[cur].now ? stub_dev[cur].now + stub_ms / 1000 : 0;
}

/* GPS position of the current device, false if it has none. */
bool mesh_my_pos(int32_t *lat_e7, int32_t *lon_e7, int *alt_m)
{
    if (!stub_dev[cur].has_pos)
        return false;
    *lat_e7 = stub_dev[cur].lat;
    *lon_e7 = stub_dev[cur].lon;
    *alt_m = 0;
    return true;
}
static uint64_t rng = 0x9E3779B97F4A7C15ull;
/* Deterministic pseudo-random numbers (xorshift64), so that every run is the same. */
uint64_t stub_rand(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}

/* n pseudo-random bytes. */
void mesh_random(uint8_t *buf, size_t n)
{
    while (n--)
        *buf++ = (uint8_t)(stub_rand() >> 24);
}

/* A made-up time on air: 50 ms plus 2 ms per byte. */
uint32_t mesh_airtime_ms(int len)
{
    return 50 + (uint32_t)len * 2;
}

/* The virtual millisecond clock. */
uint32_t hal_ms(void)
{
    return stub_ms;
}

/* strlcpy, as in core/bd.h. */
size_t bd_strlcpy(char *d, const char *s, size_t n)
{
    size_t l = strlen(s);
    if (n) {
        size_t c = l < n - 1 ? l : n - 1;
        memcpy(d, s, c);
        d[c] = 0;
    }
    return l;
}

/* ------------------------------------------------- crypto over OpenSSL */
#ifndef MC_REAL_CRYPTO
#include <openssl/bn.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/sha.h>

/* AES-ECB in place, at most 16 blocks. */
void bd_aes_ecb(const uint8_t *key, int keylen, bool encrypt, uint8_t *buf, size_t nblocks)
{
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int outl = 0, fin = 0;
    uint8_t tmp[16 * 16];
    if (nblocks > 16)
        abort();
    EVP_CipherInit_ex(c, keylen == 16 ? EVP_aes_128_ecb() : EVP_aes_256_ecb(), NULL, key, NULL, encrypt);
    EVP_CIPHER_CTX_set_padding(c, 0);
    EVP_CipherUpdate(c, tmp, &outl, buf, (int)(nblocks * 16));
    EVP_CipherFinal_ex(c, tmp + outl, &fin);
    memcpy(buf, tmp, nblocks * 16);
    EVP_CIPHER_CTX_free(c);
}

/* SHA-256 */
void bd_sha256(const void *msg, size_t n, uint8_t out[32])
{
    SHA256(msg, n, out);
}

/* SHA-512 */
void bd_sha512(const void *msg, size_t n, uint8_t out[64])
{
    SHA512(msg, n, out);
}

/* HMAC-SHA256 */
void bd_hmac_sha256(const uint8_t *key, size_t keylen, const void *msg, size_t n, uint8_t out[32])
{
    unsigned l = 32;
    HMAC(EVP_sha256(), key, (int)keylen, msg, n, out, &l);
}

/* seeds of the key pairs made so far, looked up by public key when signing */
static struct {
    uint8_t pub[32], seed[32];
} seeds[16];
static int n_seeds;

/* Key pair from a seed; the expanded private key is derived as orlp/ed25519 does. */
void bd_ed25519_keypair(const uint8_t seed[32], uint8_t pub[32], uint8_t prv[64])
{
    size_t l = 32;
    EVP_PKEY *k = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, NULL, seed, 32);
    EVP_PKEY_get_raw_public_key(k, pub, &l);
    EVP_PKEY_free(k);
    SHA512(seed, 32, prv);
    prv[0] &= 248;
    prv[31] &= 63;
    prv[31] |= 64;
    for (int i = 0; i < n_seeds; i++)
        if (!memcmp(seeds[i].pub, pub, 32))
            return;
    if (n_seeds < 16) {
        memcpy(seeds[n_seeds].pub, pub, 32);
        memcpy(seeds[n_seeds++].seed, seed, 32);
    }
}

/* Sign with the seed remembered for pub (OpenSSL cannot sign with an expanded key). */
void bd_ed25519_sign(uint8_t sig[64], const void *msg, size_t n, const uint8_t pub[32], const uint8_t prv[64])
{
    (void)prv;
    for (int i = 0; i < n_seeds; i++)
        if (!memcmp(seeds[i].pub, pub, 32)) {
            size_t l = 64;
            EVP_PKEY *k = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, NULL, seeds[i].seed, 32);
            EVP_MD_CTX *c = EVP_MD_CTX_new();
            EVP_DigestSignInit(c, NULL, NULL, NULL, k);
            EVP_DigestSign(c, sig, &l, msg, n);
            EVP_MD_CTX_free(c);
            EVP_PKEY_free(k);
            return;
        }
    fprintf(stderr, "stub: bd_ed25519_sign with a key not made by bd_ed25519_keypair\n");
    abort();
}

/* Verify a signature. */
bool bd_ed25519_verify(const uint8_t sig[64], const void *msg, size_t n, const uint8_t pub[32])
{
    EVP_PKEY *k = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, pub, 32);
    if (!k)
        return false;
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    bool ok = EVP_DigestVerifyInit(c, NULL, NULL, NULL, k) == 1 && EVP_DigestVerify(c, sig, 64, msg, n) == 1;
    EVP_MD_CTX_free(c);
    EVP_PKEY_free(k);
    return ok;
}

/* Edwards y -> Montgomery u = (1 + y) / (1 - y), then X25519 with the first half of the expanded key */
void bd_ed25519_key_exchange(uint8_t shared[32], const uint8_t pub[32], const uint8_t prv[64])
{
    uint8_t be[32], u[32] = { 0 };
    BN_CTX *ctx = BN_CTX_new();
    BIGNUM *p = BN_new(), *y = BN_new(), *a = BN_new(), *b = BN_new();
    memset(shared, 0, 32);
    BN_set_bit(p, 255);
    BN_sub_word(p, 19);
    for (int i = 0; i < 32; i++)
        be[i] = pub[31 - i];
    be[0] &= 0x7F;
    BN_bin2bn(be, 32, y);
    BN_mod(y, y, p, ctx);
    BN_copy(a, y);
    BN_add_word(a, 1); /* 1 + y */
    BN_set_word(b, 1);
    BN_mod_sub(b, b, y, p, ctx); /* 1 - y */
    if (!BN_is_zero(b) && BN_mod_inverse(b, b, p, ctx)) {
        BN_mod_mul(a, a, b, p, ctx);
        BN_bn2binpad(a, be, 32);
        for (int i = 0; i < 32; i++)
            u[i] = be[31 - i];
        EVP_PKEY *sk = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, prv, 32);
        EVP_PKEY *pk = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, u, 32);
        EVP_PKEY_CTX *d = EVP_PKEY_CTX_new(sk, NULL);
        size_t l = 32;
        uint8_t out[32];
        if (pk && EVP_PKEY_derive_init(d) == 1 && EVP_PKEY_derive_set_peer(d, pk) == 1 &&
            EVP_PKEY_derive(d, out, &l) == 1)
            memcpy(shared, out, 32);
        EVP_PKEY_CTX_free(d);
        EVP_PKEY_free(pk);
        EVP_PKEY_free(sk);
    }
    BN_free(p);
    BN_free(y);
    BN_free(a);
    BN_free(b);
    BN_CTX_free(ctx);
}
#endif
