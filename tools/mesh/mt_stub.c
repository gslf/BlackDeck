/* BlackDeck - test scaffolding for the Meshtastic module: a fake mesh core that can hold several
 * independent nodes and a trivial radio simulation between them. Included by mt_test.c (not built alone).
 *
 * Only one copy of the module is linked; each simulated node keeps a private copy of the module state, of mcfg
 * and of mesh_self, swapped in by sim_select().
 *
 * The phone app link (hal_bt_link_*) is a scriptable frame pipe attached to one of the nodes (sim_phone): the test
 * queues ToRadio frames with sim_phone_tx(), reads what the node sent in sim_fr[], and can make the pipe refuse
 * frames (sim_phone_room) to exercise the retry.
 *
 * With -DMT_OPENSSL_CRYPTO the crypto.h functions the module uses are implemented here on top of OpenSSL
 * instead of linking commons/mesh/crypto/ (an independent cross-check of both). */
#include "mesh/mesh.h"
#include "mesh/crypto/crypto.h"

/* accessors the module only has when built with -DMT_TEST, and the functions for the settings UI */
void *mt_test_state(size_t *n);
int mt_test_chan_hash(int i);
uint32_t mt_test_trace_id(void);
int mt_test_chan_key(int i, uint8_t k[32]);
int mt_preset_count(void);
const char *mt_preset_name(int i);

/* ---- what the real core defines ---- */
const mesh_region_t mesh_regions[] = {
    { "UNSET",  0, 0, 0, 0 },
    { "EU_868", 869400000u, 869650000u, 10, 27 },
    { "EU_433", 433000000u, 434000000u, 10, 12 },
    { "US",     902000000u, 928000000u, 100, 30 },
    { "ANZ",    915000000u, 928000000u, 100, 30 },
    { "UK_868", 869400000u, 869650000u, 10, 27 },
    { "MARS",   100000000u, 200000000u, 100, 30 },
};
const int mesh_n_regions = 7;
mesh_cfg_t mcfg;
mesh_self_t mesh_self;
cfg_t cfg;                                   /* core settings: the module only touches cfg.devname */

#define SIM_N    4
#define SIM_MSGS 64
#define SIM_EVS  512
typedef struct {
    mesh_cfg_t  cfg;
    mesh_self_t self;
    char        name[16];
    mesh_node_t nodes[MESH_NODES_MAX];
    int         nn;
    mesh_msg_t  msgs[SIM_MSGS];
    int         nmsg;
    struct { uint32_t id; bool ok; } acks[SIM_MSGS];
    int         nack;
    bool        has_pos;
    int32_t     lat, lon;
    int         alt;
    uint32_t    airtime, ntx;
    int         batt_pct, batt_mv, chan_util, air_util;
    bool        mqtt_up;
    int         ntrace;                      /* mesh_trace_done calls, and the last one */
    uint32_t    tr_to, tr_fwd[8], tr_back[8];
    int8_t      tr_sf[9], tr_sb[9];
    int         tr_nf, tr_nb;
    int         ncfgsave, nrestart, nfav;    /* mesh_cfg_save / mesh_restart / mesh_node_set_fav calls */
    uint8_t    *mt;
} sim_inst_t;
typedef struct { uint32_t t; int src, len; bool done; uint8_t pkt[MESH_PKT_MAX]; } sim_ev_t;
#define SIM_PUBS 256
typedef struct { int src, len; bool done; char topic[80]; uint8_t data[900]; } sim_pub_t;   /* the broker's log */

static sim_inst_t sim[SIM_N];
static int      sim_cur = -1, sim_n;
static uint32_t sim_ms = 1000;
static bool     sim_links[SIM_N][SIM_N];
static int      sim_snr[SIM_N][SIM_N];
static sim_ev_t sim_ev[SIM_EVS];             /* every packet handed to mesh_tx, in order: also the capture log */
static int      sim_nev;
static bool     sim_log_tx = true;
static uint32_t sim_tick;
static sim_pub_t sim_pub[SIM_PUBS];
static int      sim_npub;
static uint64_t sim_rng = 0x9E3779B97F4A7C15ull;

/* the phone app link */
#define SIM_FRAME 512
#define SIM_NTR   64
#define SIM_NFR   1024
typedef struct { int len; uint8_t d[SIM_FRAME]; } sim_frame_t;
static int      sim_phone = -1;              /* the node the phone is connected to, -1 = no phone */
static int      sim_phone_room = 1 << 30;    /* frames the link still accepts before it reports "full" */
static sim_frame_t sim_tr[SIM_NTR];          /* ToRadio frames waiting to be read by the node */
static int      sim_ntr;
static sim_frame_t sim_fr[SIM_NFR];          /* every FromRadio frame the node sent, in order */
static int      sim_nfr;
static int      sim_cfg_saves;               /* cfg_save() calls */

static void sim_phone_tx(const uint8_t *frame, int len)
{
    if (sim_ntr >= SIM_NTR || len < 0 || len > SIM_FRAME) abort();
    sim_tr[sim_ntr].len = len; memcpy(sim_tr[sim_ntr].d, frame, (size_t)len); sim_ntr++;
}
bool hal_bt_link(int kind) { (void)kind; return true; }
bool hal_bt_link_up(void) { return sim_cur >= 0 && sim_cur == sim_phone; }
int hal_bt_link_recv(uint8_t *buf, int max)
{
    if (!hal_bt_link_up() || !sim_ntr) return 0;
    int n = sim_tr[0].len;
    if (n > max) abort();
    memcpy(buf, sim_tr[0].d, (size_t)n);
    memmove(sim_tr, sim_tr + 1, (size_t)(--sim_ntr) * sizeof sim_tr[0]);
    return n ? n : -1;                       /* an empty frame is not "no frame"; the module must cope with <= 0 */
}
bool hal_bt_link_send(const uint8_t *buf, int len)
{
    if (!hal_bt_link_up() || sim_phone_room <= 0) return false;
    if (!buf || len <= 0 || len > SIM_FRAME) abort();
    sim_phone_room--;
    if (!sim_log_tx) { sim_nfr++; return true; }
    if (sim_nfr >= SIM_NFR) abort();
    sim_fr[sim_nfr].len = len; memcpy(sim_fr[sim_nfr].d, buf, (size_t)len); sim_nfr++;
    return true;
}
void cfg_save(void) { sim_cfg_saves++; }

static uint32_t sim_rand(void)
{
    sim_rng ^= sim_rng << 13; sim_rng ^= sim_rng >> 7; sim_rng ^= sim_rng << 17;
    return (uint32_t)(sim_rng >> 16);
}

static void sim_select(int i)
{
    size_t n;
    void *st = mt_test_state(&n);
    if (i == sim_cur) return;
    if (sim_cur >= 0) { sim[sim_cur].cfg = mcfg; sim[sim_cur].self = mesh_self; memcpy(sim[sim_cur].mt, st, n); }
    sim_cur = i;
    mcfg = sim[i].cfg; mesh_self = sim[i].self; memcpy(st, sim[i].mt, n);
}

/* n fresh nodes: default channel, EU_868, LongFast, hop limit 3, nobody hears anybody */
static void sim_reset(int n)
{
    size_t sz;
    mt_test_state(&sz);
    sim_cur = -1; sim_n = n; sim_nev = 0; sim_npub = 0;
    sim_ms = 1000; sim_tick = 0;
    sim_phone = -1; sim_phone_room = 1 << 30; sim_ntr = sim_nfr = 0; sim_cfg_saves = 0;
    memset(&cfg, 0, sizeof cfg);
    memset(sim_links, 0, sizeof sim_links);
    for (int i = 0; i < SIM_N; i++) {
        uint8_t *mt = sim[i].mt ? sim[i].mt : malloc(sz);
        memset(&sim[i], 0, sizeof sim[i]);
        memset(mt, 0, sz);
        sim[i].mt = mt;
        sim[i].cfg.mode = MESH_MT; sim[i].cfg.region = 1; sim[i].cfg.power_dbm = 20; sim[i].cfg.hop_limit = 3;
        sim[i].cfg.mt_nchan = 1; sim[i].cfg.mt_chan[0].psk[0] = 1; sim[i].cfg.mt_chan[0].psk_len = 1;
        snprintf(sim[i].name, sizeof sim[i].name, "Node %c", 'A' + i);
        snprintf(sim[i].cfg.short_name, sizeof sim[i].cfg.short_name, "N%c", 'A' + i);
        sim[i].self.name = sim[i].name;
        sim[i].batt_pct = -1; sim[i].batt_mv = 0;
        memcpy(sim[i].cfg.mqtt_root, "msh", 4); memcpy(sim[i].cfg.mqtt_host, "mqtt.meshtastic.org", 20);
        for (int k = 0; k < 6; k++) sim[i].self.mac[k] = (uint8_t)(0x10 * (i + 1) + k);
        for (int k = 0; k < 32; k++) sim[i].self.x_prv[k] = (uint8_t)sim_rand();
        bd_x25519_base(sim[i].self.x_pub, sim[i].self.x_prv);
        for (int j = 0; j < SIM_N; j++) sim_snr[i][j] = 5;
    }
}
static void sim_link(int a, int b, bool on) { sim_links[a][b] = sim_links[b][a] = on; }
static uint32_t sim_id(int i)
{
    const uint8_t *m = sim[i].self.mac;
    return (uint32_t)m[2] << 24 | (uint32_t)m[3] << 16 | (uint32_t)m[4] << 8 | m[5];
}
static void sim_start_all(void) { for (int i = 0; i < sim_n; i++) { sim_select(i); mesh_mt.start(); } }

static bool sim_topic_match(const char *filter, const char *topic)   /* MQTT '+' wildcard */
{
    for (;;) {
        if (*filter == '+') {
            filter++;
            while (*topic && *topic != '/') topic++;
        } else if (*filter != *topic) return false;
        else if (!*filter) return true;
        else { filter++; topic++; }
        if (!*filter && !*topic) return true;
    }
}
static void sim_run(uint32_t ms)
{
    for (uint32_t end = sim_ms + ms; (int32_t)(end - sim_ms) > 0;) {
        sim_ms += 20;
        for (int e = 0; e < sim_nev; e++) {
            if (sim_ev[e].done || (int32_t)(sim_ms - sim_ev[e].t) < 0) continue;
            sim_ev[e].done = true;
            for (int j = 0; j < sim_n; j++) {
                int src = sim_ev[e].src;
                if (j == src || !sim_links[src][j]) continue;
                sim_select(j);
                mesh_mt.rx(sim_ev[e].pkt, sim_ev[e].len, -90, sim_snr[src][j]);
            }
        }
        for (int e = 0; e < sim_npub; e++) {                         /* the broker: to every subscriber, the publisher too */
            if (sim_pub[e].done) continue;
            sim_pub[e].done = true;
            for (int j = 0; j < sim_n; j++) {
                char topics[8][80];
                if (!sim[j].mqtt_up) continue;
                sim_select(j);
                int nt = mesh_mt.mqtt_subs(topics, 8);
                for (int k = 0; k < nt; k++) if (sim_topic_match(topics[k], sim_pub[e].topic)) { mesh_mt.mqtt_rx(sim_pub[e].topic, sim_pub[e].data, sim_pub[e].len); break; }
            }
        }
        if (sim_ms - sim_tick >= 100) { sim_tick = sim_ms; for (int j = 0; j < sim_n; j++) { sim_select(j); mesh_mt.tick(sim_ms); } }
    }
}

static sim_inst_t *sim_node_of(int i) { return &sim[i]; }
static mesh_node_t *sim_find(int i, uint32_t id)
{
    for (int k = 0; k < sim[i].nn; k++) if (sim[i].nodes[k].id == id) return &sim[i].nodes[k];
    return NULL;
}
static int sim_acked(int i, uint32_t id)     /* 1 confirmed, 0 failed, -1 nothing reported, -2 reported twice */
{
    int r = -1;
    for (int k = 0; k < sim[i].nack; k++) if (sim[i].acks[k].id == id) r = r == -1 ? sim[i].acks[k].ok : -2;
    return r;
}
static int sim_count_tx(int src, uint32_t from, uint32_t id)   /* transmissions by `src` of packet (from, id) */
{
    int c = 0;
    for (int e = 0; e < sim_nev; e++)
        if (sim_ev[e].src == src && !memcmp(sim_ev[e].pkt + 4, &from, 4) && !memcmp(sim_ev[e].pkt + 8, &id, 4)) c++;
    return c;
}

/* ---- the mesh.h services ---- */
uint32_t hal_ms(void) { return sim_ms; }
int mesh_node_count(void) { return sim[sim_cur].nn; }
mesh_node_t *mesh_node_at(int i) { return &sim[sim_cur].nodes[i]; }
mesh_node_t *mesh_node_find(uint32_t id) { return sim_find(sim_cur, id); }
mesh_node_t *mesh_node_get(uint32_t id)
{
    sim_inst_t *s = &sim[sim_cur];
    mesh_node_t *n = sim_find(sim_cur, id);
    if (n) return n;
    if (s->nn < MESH_NODES_MAX) n = &s->nodes[s->nn++];
    else {
        n = &s->nodes[0];
        for (int k = 1; k < s->nn; k++) if ((int32_t)(s->nodes[k].heard_ms - n->heard_ms) < 0) n = &s->nodes[k];
    }
    memset(n, 0, sizeof *n);
    n->id = id;
    n->batt_pct = n->chan_util = n->air_util = n->humidity = MESH_NA;
    n->temp_c10 = INT16_MIN;
    return n;
}
void mesh_node_set_fav(mesh_node_t *n, bool fav) { n->fav = fav; sim[sim_cur].nfav++; }
void mesh_cfg_save(void) { sim[sim_cur].ncfgsave++; }
void mesh_restart(void) { sim[sim_cur].nrestart++; mesh_mt.start(); }   /* the real one reloads nodes and messages too */
void mesh_node_heard(mesh_node_t *n, int rssi, int snr_db, int hops)
{
    n->rssi = (int16_t)rssi; n->snr = (int8_t)snr_db; n->hops = (uint8_t)hops; n->heard_ms = sim_ms;
}
void mesh_deliver(const mesh_msg_t *m)
{
    sim_inst_t *s = &sim[sim_cur];
    if (s->nmsg < SIM_MSGS) s->msgs[s->nmsg] = *m;
    s->nmsg++;
}
uint32_t mesh_send(uint32_t to, int chan, const char *text)   /* as the core: send, then store as outgoing */
{
    mesh_msg_t m = { .to = to, .chan = (uint8_t)chan, .flags = (uint8_t)(MSG_OUT | (to != MESH_BROADCAST ? MSG_DM : 0)) };
    m.id = text[0] ? mesh_mt.send(to, chan, text) : 0;
    if (!m.id) return 0;
    snprintf(m.text, sizeof m.text, "%s", text);
    mesh_deliver(&m);
    return m.id;
}
void mesh_acked(uint32_t id, bool ok)
{
    sim_inst_t *s = &sim[sim_cur];
    if (s->nack < SIM_MSGS) { s->acks[s->nack].id = id; s->acks[s->nack].ok = ok; }
    s->nack++;
}
uint32_t mesh_airtime_ms(int len) { return 150 + (uint32_t)len * 7; }   /* about LongFast */
bool mesh_tx(const uint8_t *pkt, int len, int delay_ms)
{
    if (len < 0 || len > MESH_PKT_MAX || delay_ms < 0) abort();
    sim[sim_cur].ntx++;
    sim[sim_cur].airtime += mesh_airtime_ms(len);
    if (!sim_log_tx) return true;
    if (sim_nev >= SIM_EVS) { memmove(sim_ev, sim_ev + SIM_EVS / 2, sizeof sim_ev / 2); sim_nev = SIM_EVS / 2; }
    sim_ev_t *e = &sim_ev[sim_nev++];
    e->t = sim_ms + (uint32_t)delay_ms; e->src = sim_cur; e->len = len; e->done = false;
    memcpy(e->pkt, pkt, (size_t)len);
    return true;
}
uint32_t mesh_now(void) { return 1700000000u + sim_ms / 1000; }
bool mesh_my_pos(int32_t *lat, int32_t *lon, int *alt)
{
    sim_inst_t *s = &sim[sim_cur];
    if (!s->has_pos) return false;
    *lat = s->lat; *lon = s->lon; *alt = s->alt;
    return true;
}
void mesh_random(uint8_t *buf, size_t n) { while (n--) *buf++ = (uint8_t)sim_rand(); }
int mesh_batt_pct(void) { return sim[sim_cur].batt_pct; }
int mesh_batt_mv(void) { return sim[sim_cur].batt_mv; }
int mesh_chan_util(void) { return sim[sim_cur].chan_util; }
int mesh_air_util(void) { return sim[sim_cur].air_util; }
void mesh_trace_done(uint32_t to, const uint32_t *fwd, const int8_t *snr_fwd, int nf, const uint32_t *back, const int8_t *snr_back, int nb)
{
    sim_inst_t *s = &sim[sim_cur];
    if (nf < 0 || nf > 8 || nb < 0 || nb > 8) abort();
    s->ntrace++; s->tr_to = to; s->tr_nf = nf; s->tr_nb = nb;
    memcpy(s->tr_fwd, fwd, (size_t)nf * 4); memcpy(s->tr_back, back, (size_t)nb * 4);
    memcpy(s->tr_sf, snr_fwd, (size_t)nf + 1); memcpy(s->tr_sb, snr_back, (size_t)nb + 1);
}
bool mesh_mqtt_up(void) { return sim[sim_cur].mqtt_up; }
bool mesh_mqtt_pub(const char *topic, const uint8_t *payload, int len)
{
    if (!sim[sim_cur].mqtt_up) return false;
    if (len < 0 || len > 900 || strlen(topic) >= 80) abort();
    if (!sim_log_tx) return true;
    if (sim_npub >= SIM_PUBS) { memmove(sim_pub, sim_pub + SIM_PUBS / 2, sizeof sim_pub / 2); sim_npub = SIM_PUBS / 2; }
    sim_pub_t *e = &sim_pub[sim_npub++];
    e->src = sim_cur; e->len = len; e->done = false;
    snprintf(e->topic, sizeof e->topic, "%s", topic);
    memcpy(e->data, payload, (size_t)len);
    return true;
}
uint32_t mesh_stat(int what) { return what == 3 ? sim[sim_cur].airtime : 0; }

/* ---- crypto.h on OpenSSL ---- */
#ifdef MT_OPENSSL_CRYPTO
#include <openssl/evp.h>
#include <openssl/sha.h>
void bd_aes_ctr(const uint8_t *key, int keylen, const uint8_t iv[16], uint8_t *buf, size_t n)
{
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int o = 0;
    EVP_EncryptInit_ex(c, keylen == 16 ? EVP_aes_128_ctr() : EVP_aes_256_ctr(), NULL, key, iv);
    EVP_EncryptUpdate(c, buf, &o, buf, (int)n);
    EVP_CIPHER_CTX_free(c);
}
static bool ossl_ccm(bool enc, const uint8_t *key, int keylen, const uint8_t nonce[13], uint8_t *buf, size_t n,
                     uint8_t *tag, int taglen)
{
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int o = 0, ok;
    uint8_t dummy[1];
    EVP_CipherInit_ex(c, keylen == 16 ? EVP_aes_128_ccm() : EVP_aes_256_ccm(), NULL, NULL, NULL, enc);
    EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_CCM_SET_IVLEN, 13, NULL);
    EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_CCM_SET_TAG, taglen, enc ? NULL : tag);
    EVP_CipherInit_ex(c, NULL, NULL, key, nonce, enc);
    EVP_CipherUpdate(c, NULL, &o, NULL, (int)n);
    ok = EVP_CipherUpdate(c, n ? buf : dummy, &o, n ? buf : dummy, (int)n) > 0;
    if (enc) { EVP_CipherFinal_ex(c, buf + o, &o); EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_CCM_GET_TAG, taglen, tag); }
    EVP_CIPHER_CTX_free(c);
    return ok;
}
void bd_aes_ccm_enc(const uint8_t *key, int keylen, const uint8_t nonce[13], const uint8_t *aad, size_t aadlen,
                    uint8_t *buf, size_t n, uint8_t *tag, int taglen)
{
    (void)aad; (void)aadlen;
    ossl_ccm(true, key, keylen, nonce, buf, n, tag, taglen);
}
bool bd_aes_ccm_dec(const uint8_t *key, int keylen, const uint8_t nonce[13], const uint8_t *aad, size_t aadlen,
                    uint8_t *buf, size_t n, const uint8_t *tag, int taglen)
{
    uint8_t t[16];
    (void)aad; (void)aadlen;
    memcpy(t, tag, (size_t)taglen);
    return ossl_ccm(false, key, keylen, nonce, buf, n, t, taglen);
}
void bd_sha256(const void *msg, size_t n, uint8_t out[32]) { SHA256(msg, n, out); }
void bd_x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32])
{
    EVP_PKEY *k = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, scalar, 32);
    EVP_PKEY *p = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, point, 32);
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new(k, NULL);
    size_t n = 32;
    memset(out, 0, 32);
    if (EVP_PKEY_derive_init(c) <= 0 || EVP_PKEY_derive_set_peer(c, p) <= 0 || EVP_PKEY_derive(c, out, &n) <= 0) memset(out, 0, 32);
    EVP_PKEY_CTX_free(c); EVP_PKEY_free(p); EVP_PKEY_free(k);
}
void bd_x25519_base(uint8_t out[32], const uint8_t scalar[32])
{
    EVP_PKEY *k = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, scalar, 32);
    size_t n = 32;
    EVP_PKEY_get_raw_public_key(k, out, &n);
    EVP_PKEY_free(k);
}
#endif
