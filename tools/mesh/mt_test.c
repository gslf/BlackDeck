/* BlackDeck - host tests for the Meshtastic module (commons/mesh/meshtastic/).
 *
 * Build and run from the repository root:
 *
 *   gcc -std=c11 -g -O1 -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined \
 *       -DMT_TEST -Icommons -Iflavours/tdeck tools/mesh/mt_test.c commons/mesh/meshtastic/mt*.c commons/mesh/crypto/[a-z]*.c \
 *       -o /tmp/mt_test && /tmp/mt_test
 *
 * Same tests with OpenSSL in place of commons/mesh/crypto/ (cross-checks both):
 *
 *   gcc ... -DMT_TEST -DMT_OPENSSL_CRYPTO -Icommons -Iflavours/tdeck tools/mesh/mt_test.c commons/mesh/meshtastic/mt*.c -lcrypto \
 *       -o /tmp/mt_test_ossl && /tmp/mt_test_ossl
 *
 * -DMT_TEST adds a few accessors to the module (mt_test_state() in mt.c, mt_test_chan_hash() /
 * mt_test_chan_key() in mt_channel.c, mt_test_trace_id() in mt_trace.c); they are declared in mt_stub.c.
 *
 * The tests of the secondary channels and channel-encrypted direct messages are in mt_test_chan.c,
 * those of the phone app link in mt_test_phone.c and mt_test_phone_fuzz.c; all are fragments included below.
 *
 * Arguments: the number of fuzz inputs (default 4500000: 7 in 9 through rx(), 2 in 9 through mqtt_rx(),
 *   and one ToRadio frame from a connected phone app for every 8 of them; 0 skips the fuzz loop).
 * MT_DUMP=1 prints the protobufs we emit as "PROTOC <message> <hex>" lines, to pipe through
 *   xxd -r -p | protoc -I <protobufs> --decode=meshtastic.<message> meshtastic/mesh.proto
 *   (Telemetry is in telemetry.proto, ServiceEnvelope in mqtt.proto, AdminMessage in admin.proto;
 *   FromRadio and ToRadio, the frames of the phone app link, are in mesh.proto)
 *
 * The 38-byte PKI packet in t_vector() is the one in meshtastic/firmware test/test_crypto/test_main.cpp. */
#define _POSIX_C_SOURCE 200809L
#include "mt_stub.c"
#include <unistd.h>

static int n_ok, n_bad;
#define CHECK(c) do { if (c) n_ok++; else { n_bad++; printf("  FAIL %s:%d: %s\n", __func__, __LINE__, #c); } } while (0)

static const uint8_t defaultpsk[16] = { 0xd4, 0xf1, 0xbb, 0x3a, 0x20, 0x29, 0x07, 0x59, 0xf0, 0xbc, 0xff, 0xab, 0xcf, 0x4e, 0x69, 0x01 };

/* ---- an independent, minimal packet builder / reader ---- */
static void le32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void ctr(const uint8_t *key, int klen, uint32_t from, uint32_t id, uint8_t *buf, int n)
{
    uint8_t iv[16] = { 0 };                  /* CryptoEngine::initNonce: id as u64 LE, from u32 LE, counter 0 */
    le32(iv, id); le32(iv + 8, from);
    bd_aes_ctr(key, klen, iv, buf, (size_t)n);
}
static int mk_data(uint8_t *b, uint32_t port, const uint8_t *pl, int n, bool want_resp, uint32_t req_id)
{
    int o = 0;
    b[o++] = 0x08; b[o++] = (uint8_t)port;
    b[o++] = 0x12; b[o++] = (uint8_t)n; memcpy(b + o, pl, (size_t)n); o += n;
    if (want_resp) { b[o++] = 0x18; b[o++] = 1; }
    if (req_id) { b[o++] = 0x35; le32(b + o, req_id); o += 4; }
    b[o++] = 0x48; b[o++] = want_resp ? 2 : 0;
    return o;
}
static int mk_pkt(uint8_t *out, uint32_t to, uint32_t from, uint32_t id, uint8_t flags, uint8_t chash,
                  const uint8_t *plain, int n, const uint8_t *key, int klen)
{
    le32(out, to); le32(out + 4, from); le32(out + 8, id);
    out[12] = flags; out[13] = chash; out[14] = 0; out[15] = (uint8_t)from;
    memcpy(out + 16, plain, (size_t)n);
    if (klen) ctr(key, klen, from, id, out + 16, n);
    return 16 + n;
}
static sim_ev_t *find_ev(int src, uint32_t from, uint32_t to, int nth)
{
    for (int e = 0; e < sim_nev; e++)
        if (sim_ev[e].src == src && rd32(sim_ev[e].pkt + 4) == from && rd32(sim_ev[e].pkt) == to && nth-- == 0) return &sim_ev[e];
    return NULL;
}
static int ev_plain(const sim_ev_t *e, uint8_t *buf)   /* decrypt with the default channel key */
{
    int n = e->len - 16;
    memcpy(buf, e->pkt + 16, (size_t)n);
    ctr(defaultpsk, 16, rd32(e->pkt + 4), rd32(e->pkt + 8), buf, n);
    return n;
}
static sim_ev_t *find_port(int src, uint32_t from, int port, int nth);
static int count_bc(int src, uint32_t from, int port)
{
    int c = 0;
    for (int n = 0; ; n++) { sim_ev_t *e = find_port(src, from, port, n); if (!e) return c; if (rd32(e->pkt) == MESH_BROADCAST) c++; }
}
static void evlog(int from)
{
    uint8_t p[256];
    for (int k = from; k < sim_nev; k++) { sim_ev_t *q = &sim_ev[k]; ev_plain(q, p); printf("    ev %d src %d to %08x from %08x id %08x flags %02x hash %02x port %d len %d t %u\n", k, q->src, rd32(q->pkt), rd32(q->pkt + 4), rd32(q->pkt + 8), q->pkt[12], q->pkt[13], p[1], q->len, (unsigned)q->t); }
}
static void dump(const char *what, const uint8_t *b, int n)
{
    if (!getenv("MT_DUMP")) return;
    printf("PROTOC %s ", what);
    for (int i = 0; i < n; i++) printf("%02x", b[i]);
    printf("\n");
}
static void hex(uint8_t *out, const char *s) { for (; s[0] && s[1]; s += 2) { unsigned v; sscanf(s, "%2x", &v); *out++ = (uint8_t)v; } }
static uint32_t djb2_t(const char *s) { uint32_t h = 5381; for (; *s; s++) h = h * 33 + (unsigned char)*s; return h; }
static sim_inst_t *I(int i) { return sim_node_of(i); }
static uint32_t send_from(int i, uint32_t to, int chan, const char *text) { sim_select(i); return mesh_mt.send(to, chan, text); }
static sim_ev_t *find_port(int src, uint32_t from, int port, int nth)   /* default-channel packets only */
{
    uint8_t p[256];
    for (int e = 0; e < sim_nev; e++)
        if (sim_ev[e].src == src && rd32(sim_ev[e].pkt + 4) == from && sim_ev[e].pkt[13] == 0x08 && ev_plain(&sim_ev[e], p) > 2 && p[0] == 0x08 && p[1] == port && nth-- == 0) return &sim_ev[e];
    return NULL;
}

/* ------------------------------------------------------------------ known answers */
static void t_kat(void)
{
    uint8_t k[32];
    hal_lora_cfg_t c;
    sim_reset(1); sim_select(0);

    CHECK(mt_test_chan_key(0, k) == 16 && !memcmp(k, defaultpsk, 16));
    CHECK(mt_test_chan_hash(0) == 0x08);                             /* LongFast + AQ== */
    CHECK(!strcmp(mesh_mt.chan_name(0), "LongFast") && mesh_mt.chan_count() == 1);
    mcfg.mt_chan[0].psk[0] = 2;
    CHECK(mt_test_chan_key(0, k) == 16 && k[15] == 0x02 && !memcmp(k, defaultpsk, 15));
    mcfg.mt_chan[0].psk[0] = 0;
    CHECK(mt_test_chan_key(0, k) == 0);                              /* 1-byte key 0: encryption off */
    memset(mcfg.mt_chan[0].psk, 0xAB, 32); mcfg.mt_chan[0].psk_len = 5;
    CHECK(mt_test_chan_key(0, k) == 16 && k[4] == 0xAB && k[5] == 0); /* short key zero-padded */
    mcfg.mt_chan[0].psk_len = 20;
    CHECK(mt_test_chan_key(0, k) == 32 && k[19] == 0xAB && k[20] == 0);
    mcfg.mt_chan[0].psk_len = 32; memcpy(mcfg.mt_chan[0].name, "admin", 6);
    CHECK(mt_test_chan_key(0, k) == 32 && mt_test_chan_hash(0) == ('a' ^ 'd' ^ 'm' ^ 'i' ^ 'n'));   /* xor of 32 equal bytes = 0 */
    mcfg.mt_nchan = 2; mcfg.mt_chan[1].psk_len = 0; memcpy(mcfg.mt_chan[1].name, "two", 4);
    CHECK(mt_test_chan_key(1, k) == 32 && k[0] == 0xAB);             /* secondary without key: the primary's */
    CHECK(mt_test_chan_key(2, k) == -1);
    memcpy(mcfg.mt_chan[1].name, "ABCDEFGHIJKL", 12);                /* no terminator: must not run off */
    CHECK(strlen(mesh_mt.chan_name(1)) == 12 && mesh_mt.chan_name(2)[0] == 0 && mesh_mt.chan_name(-1)[0] == 0);

    sim_reset(1); sim_select(0);
    CHECK(mesh_mt.radio(&c) && c.freq_hz == 869525000u && c.bw_hz == 250000 && c.sf == 11 && c.cr == 5);
    CHECK(c.sync == 0x2B && c.preamble == 16 && c.power_dbm == 20);
    mcfg.power_dbm = 30; CHECK(mesh_mt.radio(&c) && c.power_dbm == 22);
    mcfg.region = 2; CHECK(mesh_mt.radio(&c) && c.power_dbm == 10 && c.freq_hz == 433125000u + 3 * 250000u);  /* EU_433: 4 slots, djb2 % 4 = 3 */
    CHECK(djb2_t("LongFast") % 4 == 3 && djb2_t("LongFast") % 104 == 19);
    mcfg.region = 3; mcfg.power_dbm = 20;
    CHECK(mesh_mt.radio(&c) && c.freq_hz == 906875000u);             /* US LongFast = slot 20 */
    for (int i = 0; i < mt_preset_count(); i++) {
        mcfg.mt_preset = (uint8_t)i;
        bool ok = mesh_mt.radio(&c);
        printf("  US %-10s %s %9u Hz  bw %6u sf %2u cr 4/%u  hash 0x%02x\n", mt_preset_name(i), ok ? "ok" : "--",
               (unsigned)c.freq_hz, (unsigned)c.bw_hz, c.sf, c.cr, mt_test_chan_hash(0));
        CHECK(ok && c.freq_hz == 902000000u + c.bw_hz / 2 + (djb2_t(mt_preset_name(i)) % (26000000u / c.bw_hz)) * c.bw_hz);
    }
    mcfg.mt_preset = 0; memcpy(mcfg.mt_chan[0].name, "MyMesh", 7);
    CHECK(mesh_mt.radio(&c) && c.freq_hz == 902125000u + (djb2_t("MyMesh") % 104) * 250000u);
    mcfg.region = 0; CHECK(!mesh_mt.radio(&c));                      /* UNSET */
    mcfg.region = 6; CHECK(!mesh_mt.radio(&c));                      /* a name we have no band plan for */
    mcfg.region = 200; CHECK(!mesh_mt.radio(&c));
    mcfg.region = 5; memset(mcfg.mt_chan[0].name, 0, 12); CHECK(mesh_mt.radio(&c) && c.freq_hz == 869525000u);   /* UK_868 */
    mcfg.region = 1; mcfg.mt_preset = 3; CHECK(!mesh_mt.radio(&c));  /* 500 kHz does not fit EU_868 */
    mcfg.mt_preset = 99; CHECK(mesh_mt.radio(&c) && c.sf == 11);     /* out of range = LongFast */
    CHECK(mt_preset_count() == 9 && !strcmp(mt_preset_name(0), "LongFast") && mt_preset_name(99)[0] == 0);
}

/* ------------------------------------------------------------------ a real PKI packet */
static void vector_setup(bool know_sender)
{
    sim_reset(1);
    hex(I(0)->self.mac + 2, "7a6d648c");
    hex(I(0)->self.x_prv, "a00330633e63522f8a4d81ec6d9d1e6617f6c8ffd3a4c698229537d44e522277");
    bd_x25519_base(I(0)->self.x_pub, I(0)->self.x_prv);
    sim_select(0); mesh_mt.start();
    if (know_sender) {
        mesh_node_t *n = mesh_node_get(0x929);
        hex(n->key, "db18fc50eea47f00251cb784819a3cf5fc361882597f589f0d7ff820e8064457");
        n->has_key = 1;
    }
}
static void t_vector(void)
{
    uint8_t rb[38], p[64];
    static const uint8_t want_ack[] = { 0x08, 0x05, 0x12, 0x02, 0x18, 0x00, 0x35, 0x62, 0xd6, 0xb2, 0x13, 0x48, 0x00 };
    hex(rb, "8c646d7a2909000062d6b2136b00000040df24abfcc30a17a3d9046726099e796a1c036a792b");

    vector_setup(true);
    mesh_mt.rx(rb, 38, -80, 6);
    CHECK(I(0)->nmsg == 1 && !strcmp(I(0)->msgs[0].text, "test") && I(0)->msgs[0].from == 0x929);
    CHECK(I(0)->msgs[0].to == 0x7a6d648c && (I(0)->msgs[0].flags & MSG_DM) && I(0)->msgs[0].id == 0x13b2d662);
    sim_run(2000);
    sim_ev_t *e = find_ev(0, 0x7a6d648c, 0x929, 0);
    CHECK(e && e->len == 16 + 13 && e->pkt[12] == (2 | 8 | 2 << 5) && e->pkt[13] == 0x08 && e->pkt[15] == 0x8c);
    CHECK(e && ev_plain(e, p) == 13 && !memcmp(p, want_ack, 13));    /* ACK: Routing{NONE}, request_id, want_ack */
    mesh_mt.rx(rb, 38, -80, 6);                                      /* the origin retries: no second delivery, a 0-hop ACK */
    sim_run(2000);
    CHECK(I(0)->nmsg == 1);
    e = find_ev(0, 0x7a6d648c, 0x929, 1);
    CHECK(e && (e->pkt[12] & 0xEF) == 0 && ev_plain(e, p) == 13 && !memcmp(p, want_ack, 13));

    vector_setup(true);                                              /* one bit wrong: authentication fails */
    rb[20] ^= 1;
    mesh_mt.rx(rb, 38, -80, 6);
    sim_run(2000);
    e = find_ev(0, 0x7a6d648c, 0x929, 0);
    CHECK(I(0)->nmsg == 0 && e && ev_plain(e, p) == 13 && p[5] == 6);   /* NAK NO_CHANNEL */
    rb[20] ^= 1;

    vector_setup(false);                                             /* sender unknown */
    mesh_mt.rx(rb, 38, -80, 6);
    sim_run(2000);
    e = find_ev(0, 0x7a6d648c, 0x929, 0);
    CHECK(I(0)->nmsg == 0 && e && ev_plain(e, p) == 13 && p[5] == 35 && !(e->pkt[12] & 8));   /* NAK PKI_UNKNOWN_PUBKEY */
}

/* ------------------------------------------------------------------ two nodes */
static void t_pair(void)
{
    uint8_t p[256];
    uint32_t A, B, id;
    sim_reset(2); sim_link(0, 1, true);
    A = sim_id(0); B = sim_id(1);
    CHECK(A == 0x12131415 && B == 0x22232425);
    sim_start_all();
    sim_run(29000);
    CHECK(sim_nev == 0);                                             /* nothing before 30 s */
    sim_run(12000);

    /* node info both ways */
    mesh_node_t *nb = sim_find(0, B), *na = sim_find(1, A);
    CHECK(nb && !strcmp(nb->name, "Node B") && !strcmp(nb->tag, "NB") && nb->has_key && !memcmp(nb->key, I(1)->self.x_pub, 32));
    CHECK(na && !strcmp(na->name, "Node A") && na->has_key && !memcmp(na->key, I(0)->self.x_pub, 32) && na->hops == 0);
    sim_ev_t *e = find_ev(0, A, MESH_BROADCAST, 0);
    CHECK(e && e->pkt[12] == (3 | 3 << 5) && e->pkt[13] == 0x08 && e->pkt[14] == 0 && e->pkt[15] == 0x15);
    if (e) {
        int n = ev_plain(e, p);
        CHECK(p[0] == 0x08 && p[1] == 4 && p[2] == 0x12 && p[3] == n - 8 && p[n - 4] == 0x18 && p[n - 3] == 1 && p[n - 2] == 0x48 && p[n - 1] == 2);
        CHECK(!memcmp(p + 4, "\x0a\x09!12131415\x12\x06Node A\x1a\x02NA\x22\x06\x10\x11\x12\x13\x14\x15\x28\x32\x42\x20", 35));
        CHECK(!memcmp(p + 39, I(0)->self.x_pub, 32) && p[71] == 0x48 && p[72] == 0 && p[3] == 69);
        dump("Data", p, n);
        dump("User", p + 4, p[3]);
    }
    sim_select(0); CHECK(mesh_mt.can_dm(nb) && !mesh_mt.can_dm(NULL));

    /* channel text; B relays it, which A takes as the implicit ACK */
    int ev0 = sim_nev;
    id = send_from(0, MESH_BROADCAST, 0, "hello");
    CHECK(id != 0 && mesh_mt.send(MESH_BROADCAST, 1, "x") == 0 && mesh_mt.send(MESH_BROADCAST, 0, "") == 0);
    sim_run(20000);
    CHECK(I(1)->nmsg == 1 && !strcmp(I(1)->msgs[0].text, "hello") && I(1)->msgs[0].from == A && I(1)->msgs[0].to == MESH_BROADCAST);
    CHECK(I(1)->msgs[0].chan == 0 && I(1)->msgs[0].flags == 0 && I(1)->msgs[0].id == id && I(1)->msgs[0].time != 0);
    CHECK(sim_acked(0, id) == 1 && sim_count_tx(0, A, id) == 1 && sim_count_tx(1, A, id) == 1);
    e = &sim_ev[ev0];
    CHECK(rd32(e->pkt + 8) == id && !(e->pkt[12] & 8) && ev_plain(e, p) == 11 && !memcmp(p, "\x08\x01\x12\x05hello\x48\x00", 11));
    dump("Data", p, 11);

    /* direct message: PKI, ACK with want_ack, 0-hop ACK of the ACK, no retransmission */
    ev0 = sim_nev;
    id = send_from(0, B, 0, "secret");
    CHECK(id != 0);
    sim_run(60000);
    CHECK(I(1)->nmsg == 2 && !strcmp(I(1)->msgs[1].text, "secret") && (I(1)->msgs[1].flags & MSG_DM) && I(1)->msgs[1].to == B);
    CHECK(sim_acked(0, id) == 1 && sim_count_tx(0, A, id) == 1 && sim_count_tx(1, A, id) == 0);
    e = &sim_ev[ev0];
    CHECK(e->len == 16 + 12 + 12 && e->pkt[13] == 0 && (e->pkt[12] & 8) && rd32(e->pkt) == B);
    CHECK(sim_nev == ev0 + 3);                                       /* DM, ACK, ACK of the ACK - and nothing else */
    CHECK(sim_ev[ev0 + 1].src == 1 && (sim_ev[ev0 + 1].pkt[12] & 8) && sim_ev[ev0 + 2].src == 0 && (sim_ev[ev0 + 2].pkt[12] & 0x0F) == 0);
    {   /* the ciphertext really is AES-256-CCM under SHA-256(X25519): open it by hand */
        uint8_t sh[32], key[32], nonce[13] = { 0 }, ct[32];
        bd_x25519(sh, I(1)->self.x_prv, I(0)->self.x_pub);
        bd_sha256(sh, 32, key);
        le32(nonce, id); memcpy(nonce + 4, e->pkt + 16 + 20, 4); le32(nonce + 8, A);
        memcpy(ct, e->pkt + 16, 24);
        CHECK(bd_aes_ccm_dec(key, 32, nonce, NULL, 0, ct, 12, ct + 12, 8) && !memcmp(ct, "\x08\x01\x12\x06secret\x48\x00", 12));
    }
    id = send_from(1, A, 0, "reply \xF0\x9F\x91\x8D");
    sim_run(30000);
    CHECK(I(0)->nmsg == 1 && !strcmp(I(0)->msgs[0].text, "reply \xF0\x9F\x91\x8D") && sim_acked(1, id) == 1);

    /* the ACK never comes back: 3 transmissions, one delivery, then failure */
    sim_links[1][0] = false;
    id = send_from(0, B, 0, "lost ack");
    sim_run(90000);
    CHECK(sim_count_tx(0, A, id) == 3 && sim_acked(0, id) == 0 && I(1)->nmsg == 3);
    id = send_from(0, MESH_BROADCAST, 0, "nobody relays");
    sim_run(90000);
    CHECK(sim_count_tx(0, A, id) == 3 && sim_acked(0, id) == 0 && I(1)->nmsg == 4);
    sim_links[1][0] = true;

    /* position: B gets a fix, A learns it (13 bits of precision on the public channel) */
    I(1)->has_pos = true; I(1)->lat = 454642000; I(1)->lon = 91900000; I(1)->alt = 122;
    sim_run(10000);
    nb = sim_find(0, B);
    CHECK(nb && nb->has_pos && labs((long)nb->lat_e7 - 454642000) < (1 << 19) && labs((long)nb->lon_e7 - 91900000) < (1 << 19) && nb->alt_m == 122);
    CHECK(nb && nb->lat_e7 != 454642000 && (nb->lat_e7 & 0x7FFFF) == 0x40000);
    e = find_port(1, B, 3, 0);
    CHECK(e && rd32(e->pkt) == MESH_BROADCAST && e->pkt[12] == (3 | 3 << 5));
    if (e) { ev_plain(e, p); dump("Position", p + 4, p[3]); }
    sim_run(3600000);                                                /* an hour on: exactly one more */
    CHECK(find_port(1, B, 3, 1) && !find_port(1, B, 3, 2));
    I(1)->lat += 30000;                                              /* ~330 m: the smart broadcast, 5 min after the last */
    sim_run(200000);
    CHECK(!find_port(1, B, 3, 2));
    sim_run(200000);
    CHECK(find_port(1, B, 3, 2) && !find_port(1, B, 3, 3));
    I(1)->has_pos = false;
    CHECK(count_bc(0, A, 4) == 1 && count_bc(1, B, 4) == 1);          /* B's came 10 min after its reply to A */
    sim_run(3 * 3600000u);                                           /* node info again 3 h after the first */
    CHECK(count_bc(0, A, 4) == 2 && count_bc(1, B, 4) == 2);

    /* announce(): node info now, but not twice within a minute */
    sim_select(0); ev0 = sim_nev;
    mesh_mt.announce(); mesh_mt.announce();
    sim_run(6000);
    if (sim_nev != ev0 + 2) evlog(ev0);
    CHECK(sim_nev == ev0 + 2);                                       /* A's node info + B's rebroadcast */

    /* duty cycle: EU_868 allows 10 % = 360 s an hour */
    I(0)->airtime = 361000;
    CHECK(send_from(0, MESH_BROADCAST, 0, "over budget") == 0);
    I(0)->airtime = 0;
}

/* ------------------------------------------------------------------ crafted requests from a stock-like node */
static void t_requests(void)
{
    uint8_t d[256], pk[256], p[256], user[128];
    const uint32_t X = 0xdeadbe01;
    uint8_t xprv[32], xpub[32];
    int n, un = 0;
    sim_reset(1); sim_start_all(); sim_select(0);
    uint32_t A = sim_id(0);
    for (int i = 0; i < 32; i++) xprv[i] = (uint8_t)(i * 7 + 1);
    bd_x25519_base(xpub, xprv);
    memcpy(user + un, "\x0a\x09!deadbe01\x12\x04Xena\x1a\x02XE\x28\x2b\x38\x02\x42\x20", 27); un += 27;
    memcpy(user + un, xpub, 32); un += 32;

    /* NODEINFO with want_response -> our User comes back, addressed to X, request_id set */
    n = mk_data(d, 4, user, un, true, 0);
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x1001, 3 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    mesh_node_t *x = mesh_node_find(X);
    CHECK(x && !strcmp(x->name, "Xena") && !strcmp(x->tag, "XE") && x->has_key && !memcmp(x->key, xpub, 32) && x->kind == NODE_REPEATER);
    sim_run(2000);
    sim_ev_t *e = find_ev(0, A, X, 0);
    CHECK(e && (n = ev_plain(e, p)) > 70 && p[1] == 4 && p[n - 7] == 0x35 && rd32(p + n - 6) == 0x1001 && e->pkt[12] == (2 | 2 << 5));
    CHECK(find_ev(0, X, MESH_BROADCAST, 0) != NULL);                 /* and we relay the broadcast */
    e = find_ev(0, X, MESH_BROADCAST, 0);
    CHECK(e && e->pkt[12] == (2 | 3 << 5) && e->pkt[15] == (A & 0xFF) && !memcmp(e->pkt + 16, pk + 16, (size_t)e->len - 16));
    /* asked again: suppressed (12 h per node, and we sent one less than 10 min ago) */
    n = mk_data(d, 4, user, un, true, 0);
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x1002, 3 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    sim_run(2000);
    CHECK(find_ev(0, A, X, 1) == NULL);

    /* same node, different key: ignored (the firmware never replaces a known key) */
    user[30] ^= 0xFF; user[13] = 'Z';
    n = mk_data(d, 4, user, un, false, 0);
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x1003, 3 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    CHECK(!memcmp(x->key, xpub, 32) && !strcmp(x->name, "Xena"));

    /* POSITION request without a fix -> NAK NO_RESPONSE; with a fix -> our position */
    n = mk_data(d, 3, (const uint8_t *)"\x0d\x00\x00\x00\x10\x15\x00\x00\x00\x05", 10, true, 0);
    n = mk_pkt(pk, A, X, 0x1004, 3 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    sim_run(2000);
    e = find_ev(0, A, X, 1);
    CHECK(e && ev_plain(e, p) == 13 && p[1] == 5 && p[5] == 8 && rd32(p + 7) == 0x1004);
    CHECK(x->has_pos && x->lat_e7 == 0x10000000 && x->lon_e7 == 0x05000000);
    I(0)->has_pos = true; I(0)->lat = -338688000; I(0)->lon = 1512093000; I(0)->alt = -5;
    n = mk_data(d, 3, (const uint8_t *)"", 0, true, 0);
    n = mk_pkt(pk, A, X, 0x1005, 3 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    sim_run(2000);
    e = find_ev(0, A, X, 2);
    CHECK(e && (n = ev_plain(e, p)) > 20 && p[1] == 3 && p[4] == 0x0d && p[9] == 0x15 && rd32(p + n - 6) == 0x1005);
    if (e) dump("Position", p + 4, p[3]);

    /* channel text DM to us (no want_ack): accepted as a direct message, nothing sent back; the ACK path of
     * such a message is in t_chan_dm() */
    n = mk_data(d, 1, (const uint8_t *)"legacy", 6, false, 0);
    n = mk_pkt(pk, A, X, 0x1006, 3 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    sim_run(2000);
    CHECK(I(0)->nmsg == 1 && !strcmp(I(0)->msgs[0].text, "legacy") && (I(0)->msgs[0].flags & MSG_DM) && find_ev(0, A, X, 3) == NULL);
    I(0)->nmsg = 0;

    /* text: delivered once however often it arrives; invalid UTF-8 and control bytes are cleaned */
    n = mk_data(d, 1, (const uint8_t *)"a\xff" "b\x01\xc3\xa9\xe2\x82", 8, false, 0);
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x1007, 1 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3); mesh_mt.rx(pk, n, -70, 3); mesh_mt.rx(pk, n, -70, 3);
    CHECK(I(0)->nmsg == 1 && !strcmp(I(0)->msgs[0].text, "a?b \xc3\xa9??") && x->hops == 2);
    /* wrong key / wrong hash / plaintext garbage: nothing */
    pk[13] = 0x09; le32(pk + 8, 0x1008); mesh_mt.rx(pk, n, -70, 3);
    pk[13] = 0x08; le32(pk + 8, 0x1009); mesh_mt.rx(pk, n, -70, 3);
    CHECK(I(0)->nmsg == 1);
    sim_run(6000);
    CHECK(sim_count_tx(0, X, 0x1007) == 0);                          /* heard it again from someone else: relay cancelled */
    CHECK(sim_count_tx(0, X, 0x1008) == 1 && sim_count_tx(0, X, 0x1009) == 1);   /* relayed even though unreadable */

    /* a second channel with its own key; the hash picks it */
    mcfg.mt_nchan = 2; memcpy(mcfg.mt_chan[1].name, "priv", 5); memset(mcfg.mt_chan[1].psk, 0x5A, 32); mcfg.mt_chan[1].psk_len = 32;
    n = mk_data(d, 1, (const uint8_t *)"on two", 6, false, 0);
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x100a, 0, 'p' ^ 'r' ^ 'i' ^ 'v', d, n, mcfg.mt_chan[1].psk, 32);
    mesh_mt.rx(pk, n, -70, 3);
    CHECK(I(0)->nmsg == 2 && I(0)->msgs[1].chan == 1 && !strcmp(I(0)->msgs[1].text, "on two"));
    int ev0 = sim_nev;
    sim_run(3000);
    if (sim_nev != ev0) evlog(ev0);
    CHECK(sim_nev == ev0);                                           /* hop_limit 0: not relayed */
    uint32_t id = send_from(0, MESH_BROADCAST, 1, "back on two");
    sim_run(1000);
    e = find_ev(0, A, MESH_BROADCAST, 0);
    for (int k = 0; k < sim_nev; k++) if (rd32(sim_ev[k].pkt + 8) == id) e = &sim_ev[k];
    CHECK(id && e && e->pkt[13] == ('p' ^ 'r' ^ 'i' ^ 'v'));
    if (e) { memcpy(p, e->pkt + 16, (size_t)e->len - 16); ctr(mcfg.mt_chan[1].psk, 32, A, id, p, e->len - 16); CHECK(!memcmp(p, "\x08\x01\x12\x0b" "back on two", 15)); }

    /* a PKI DM from X, built by hand, and X's NAK for an unknown key makes us send our node info */
    {
        uint8_t sh[32], key[32], nonce[13] = { 0 };
        bd_x25519(sh, xprv, I(0)->self.x_pub); bd_sha256(sh, 32, key);
        n = mk_data(d, 1, (const uint8_t *)"pki by hand", 11, false, 0);
        le32(pk, A); le32(pk + 4, X); le32(pk + 8, 0x100b); pk[12] = 3 | 8 | 3 << 5; pk[13] = 0; pk[14] = 0; pk[15] = 1;
        le32(nonce, 0x100b); le32(nonce + 4, 0xCAFEF00D); le32(nonce + 8, X);
        memcpy(pk + 16, d, (size_t)n);
        bd_aes_ccm_enc(key, 32, nonce, NULL, 0, pk + 16, (size_t)n, pk + 16 + n, 8);
        le32(pk + 16 + n + 8, 0xCAFEF00D);
        mesh_mt.rx(pk, 16 + n + 12, -70, 3);
        CHECK(I(0)->nmsg == 3 && !strcmp(I(0)->msgs[2].text, "pki by hand") && (I(0)->msgs[2].flags & MSG_DM));
    }
    sim_run(700000);                                                 /* past the 10 min / 60 s node info windows */
    id = send_from(0, X, 0, "do you know me");
    sim_run(500);
    ev0 = sim_nev;
    n = mk_data(d, 5, (const uint8_t *)"\x18\x23", 2, false, id);
    n = mk_pkt(pk, A, X, 0x100c, 3 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    sim_run(2000);
    CHECK(sim_acked(0, id) == 0 && sim_nev == ev0 + 1 && rd32(sim_ev[ev0].pkt) == X && ev_plain(&sim_ev[ev0], p) > 60 && p[1] == 4);
    /* a real ACK from X for the next one */
    id = send_from(0, X, 0, "now you do");
    sim_run(500);
    n = mk_data(d, 5, (const uint8_t *)"\x18\x00", 2, false, id);
    n = mk_pkt(pk, A, X, 0x100d, 3 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    CHECK(sim_acked(0, id) == 1);
    ev0 = sim_nev; sim_run(60000);
    CHECK(sim_nev == ev0 && sim_count_tx(0, A, id) == 1);
}

/* ------------------------------------------------------------------ relaying */
static void t_chain(void)
{
    uint8_t p[256];
    sim_reset(3); sim_link(0, 1, true); sim_link(1, 2, true);        /* A - B - C */
    uint32_t A = sim_id(0), B = sim_id(1), C = sim_id(2), id;
    sim_start_all();
    sim_run(700000);                                                 /* whoever answered a request broadcasts 10 min later */
    mesh_node_t *nc = sim_find(0, C), *na = sim_find(2, A);
    if (!nc || !na || !nc->has_key || !na->has_key) { printf("    nc %p na %p\n", (void *)nc, (void *)na); evlog(0); }
    CHECK(nc && nc->has_key && nc->hops == 1 && !strcmp(nc->name, "Node C") && na && na->has_key && na->hops == 1);
    CHECK(sim_find(0, B) && sim_find(0, B)->hops == 0);

    id = send_from(0, MESH_BROADCAST, 0, "over the hill");
    sim_run(30000);
    CHECK(I(2)->nmsg == 1 && !strcmp(I(2)->msgs[0].text, "over the hill") && I(2)->msgs[0].from == A && I(1)->nmsg == 1);
    CHECK(sim_count_tx(0, A, id) == 1 && sim_count_tx(1, A, id) == 1 && sim_count_tx(2, A, id) == 1 && sim_acked(0, id) == 1);
    for (int k = 0; k < sim_nev; k++) {
        sim_ev_t *e = &sim_ev[k];
        if (rd32(e->pkt + 8) != id) continue;
        if (e->src == 1) CHECK(e->pkt[12] == (2 | 3 << 5) && e->pkt[15] == (B & 0xFF) && e->pkt[14] == 0);
        if (e->src == 2) CHECK(e->pkt[12] == (1 | 3 << 5) && e->pkt[15] == (C & 0xFF));
        if (e->src == 0) CHECK(e->pkt[12] == (3 | 3 << 5) && e->pkt[15] == (A & 0xFF));
    }

    /* DM across the relay, ACK back across it */
    int ev0 = sim_nev;
    id = send_from(0, C, 0, "for C only");
    sim_run(60000);
    CHECK(I(2)->nmsg == 2 && !strcmp(I(2)->msgs[1].text, "for C only") && (I(2)->msgs[1].flags & MSG_DM) && I(1)->nmsg == 1);
    CHECK(sim_acked(0, id) == 1 && sim_count_tx(0, A, id) == 1 && sim_count_tx(1, A, id) == 1 && sim_count_tx(2, A, id) == 0);
    int acks = 0;
    for (int k = ev0; k < sim_nev; k++) if (sim_ev[k].src == 2 && rd32(sim_ev[k].pkt) == A && ev_plain(&sim_ev[k], p) == 13 && p[1] == 5 && p[5] == 0) acks++;
    CHECK(acks == 1);                                                /* C's ACK (want_ack) heard relayed: no retry */
    printf("  chain DM: %d packets on air\n", sim_nev - ev0);
    CHECK(sim_nev - ev0 <= 6);

    /* hop limit 1 from A: B relays with 0, C must not relay further (nobody would hear it anyway: count) */
    sim_select(0); mcfg.hop_limit = 1;
    id = send_from(0, MESH_BROADCAST, 0, "one hop");
    sim_run(30000);
    CHECK(I(2)->nmsg == 3 && sim_count_tx(1, A, id) == 1 && sim_count_tx(2, A, id) == 0);

    /* triangle: everybody hears everybody. One relay goes first, the other cancels. */
    sim_reset(3); sim_link(0, 1, true); sim_link(1, 2, true); sim_link(0, 2, true);
    A = sim_id(0);
    sim_start_all();
    sim_run(45000);
    int single = 0, rounds = 20;
    for (int r = 0; r < rounds; r++) {
        char t[32];
        snprintf(t, sizeof t, "round %d", r);
        id = send_from(0, MESH_BROADCAST, 0, t);
        sim_run(15000);
        int relays = sim_count_tx(1, A, id) + sim_count_tx(2, A, id);
        CHECK(relays >= 1 && relays <= 2 && sim_count_tx(0, A, id) == 1 && sim_acked(0, id) == 1);
        if (relays == 1) single++;
    }
    printf("  triangle: second relay cancelled in %d of %d rounds\n", single, rounds);
    CHECK(single >= rounds * 3 / 4 && I(1)->nmsg == rounds && I(2)->nmsg == rounds);

    /* a duplicate with more hops left upgrades the queued rebroadcast instead of cancelling it */
    sim_reset(1); sim_start_all(); sim_select(0);
    uint8_t d[32], pk[64];
    int n = mk_data(d, 1, (const uint8_t *)"up", 2, false, 0);
    n = mk_pkt(pk, MESH_BROADCAST, 0xdeadbe02, 0x2001, 1 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 10);
    pk[12] = 2 | 3 << 5;
    mesh_mt.rx(pk, n, -70, 10);
    sim_run(10000);
    CHECK(sim_nev == 1 && sim_ev[0].pkt[12] == (1 | 3 << 5) && I(0)->nmsg == 1);   /* 10 s: before our first node info */
    /* next_hop names somebody else: not ours to relay */
    le32(pk + 8, 0x2002); pk[14] = 0x77;
    mesh_mt.rx(pk, n, -70, 10);
    sim_run(20000);
    CHECK(sim_count_tx(0, 0xdeadbe02, 0x2002) == 0 && sim_count_tx(0, 0xdeadbe02, 0x2001) == 1);
}

/* ------------------------------------------------------------------ telemetry */
static int put_f(uint8_t *b, uint8_t tag, float v) { b[0] = tag; memcpy(b + 1, &v, 4); return 5; }
static void t_telemetry(void)
{
    uint8_t p[256], d[256], pk[256], t[64];
    sim_reset(2); sim_link(0, 1, true);
    uint32_t A = sim_id(0), B = sim_id(1);
    I(0)->cfg.telemetry = 1; I(0)->batt_pct = 87; I(0)->batt_mv = 4012; I(0)->chan_util = 7; I(0)->air_util = 2;
    sim_start_all();
    sim_run(59000);
    CHECK(!find_port(0, A, 67, 0));
    sim_run(11000);
    sim_ev_t *e = find_port(0, A, 67, 0);
    mesh_node_t *na = sim_find(1, A);
    CHECK(e && rd32(e->pkt) == MESH_BROADCAST && !find_port(1, B, 67, 0));
    CHECK(na && na->batt_pct == 87 && na->batt_mv == 4012 && na->chan_util == 7 && na->air_util == 2 && na->uptime_s >= 60 && na->uptime_s <= 75 && na->telem_ms);
    CHECK(na && na->temp_c10 == INT16_MIN && na->humidity == MESH_NA);
    if (e) {
        int n = ev_plain(e, p);
        float v;
        CHECK(n == 4 + 26 + 2 && p[1] == 67 && p[3] == 26 && p[4] == 0x0d && p[9] == 0x12 && p[10] == 19 && p[11] == 0x08 && p[12] == 87 && p[13] == 0x15);
        memcpy(&v, p + 14, 4); CHECK(v > 4.0119f && v < 4.0121f);
        memcpy(&v, p + 19, 4); CHECK(p[18] == 0x1d && v == 7.0f);
        memcpy(&v, p + 24, 4); CHECK(p[23] == 0x25 && v == 2.0f && p[28] == 0x28);
        dump("Telemetry", p + 4, p[3]);
    }
    /* battery unknown: the fields are left out */
    sim_select(1); mesh_mt.telemetry();
    sim_run(3000);
    e = find_port(1, B, 67, 0);
    mesh_node_t *nb = sim_find(0, B);
    CHECK(e && ev_plain(e, p) > 20 && p[9] == 0x12 && p[11] == 0x1d && nb && nb->batt_pct == MESH_NA && nb->chan_util == 0 && nb->telem_ms);
    /* hourly; not when the channel is busy (25 %) */
    sim_run(3600000);
    CHECK(find_port(0, A, 67, 1) && !find_port(0, A, 67, 2));
    I(0)->chan_util = 30;
    sim_run(3700000);
    CHECK(!find_port(0, A, 67, 2));
    I(0)->chan_util = 0;
    sim_run(120000);
    CHECK(find_port(0, A, 67, 2) != NULL);

    /* environment metrics from a stock-like node, hostile floats ignored */
    const uint32_t X = 0xdeadbe03;
    uint8_t xprv[32], xpub[32], user[80];
    int n, un = 0, tn = 0, en = 0;
    for (int i = 0; i < 32; i++) xprv[i] = (uint8_t)(i * 5 + 3);
    bd_x25519_base(xpub, xprv);
    memcpy(user, "\x0a\x09!deadbe03\x12\x02Wx\x1a\x02WX\x42\x20", 21); un = 21;
    memcpy(user + un, xpub, 32); un += 32;
    sim_select(0);
    n = mk_data(d, 4, user, un, false, 0);
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x3001, 0, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    uint8_t env[32];
    en += put_f(env + en, 0x0d, -2.3f); en += put_f(env + en, 0x15, 71.2f); en += put_f(env + en, 0x1d, 842.5f);
    t[tn++] = 0x1a; t[tn++] = (uint8_t)en; memcpy(t + tn, env, (size_t)en); tn += en;
    n = mk_data(d, 67, t, tn, false, 0);
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x3002, 0, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    mesh_node_t *x = mesh_node_find(X);
    CHECK(x && x->temp_c10 == -23 && x->humidity == 71 && x->press_hpa == 843 && x->batt_pct == MESH_NA && x->telem_ms);
    en = 0; tn = 0;
    en += put_f(env + en, 0x0d, 0.0f / 0.0f * 0 + (float)(1e30 * 1e30)); en += put_f(env + en, 0x15, 500.0f);
    { uint32_t nan = 0x7fc00000; env[en++] = 0x1d; memcpy(env + en, &nan, 4); en += 4; }
    t[tn++] = 0x1a; t[tn++] = (uint8_t)en; memcpy(t + tn, env, (size_t)en); tn += en;
    n = mk_data(d, 67, t, tn, false, 0);
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x3003, 0, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    CHECK(x->temp_c10 == -23 && x->humidity == 71 && x->press_hpa == 843);
    /* powered node: battery 101 and above */
    n = mk_data(d, 67, (const uint8_t *)"\x12\x03\x08\xe7\x07", 5, false, 0);
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x3004, 0, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    CHECK(x->batt_pct == 101);

    /* a request addressed to us: answered with our DeviceMetrics, PKI like any other DM payload */
    int ev0 = sim_nev;
    n = mk_data(d, 67, (const uint8_t *)"\x12\x00", 2, true, 0);
    n = mk_pkt(pk, A, X, 0x3005, 3 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    CHECK(x->batt_pct == 101);                                       /* the request itself is not data */
    sim_run(2000);
    e = NULL;
    for (int k = ev0; k < sim_nev; k++) if (sim_ev[k].src == 0 && rd32(sim_ev[k].pkt) == X) e = &sim_ev[k];
    CHECK(e && e->pkt[13] == 0 && find_ev(0, A, X, 1) == NULL);
    if (e) {
        uint8_t sh[32], key[32], nonce[13] = { 0 }, ct[128];
        int cn = e->len - 16 - 12;
        bd_x25519(sh, xprv, I(0)->self.x_pub); bd_sha256(sh, 32, key);
        memcpy(nonce, e->pkt + 8, 4); memcpy(nonce + 4, e->pkt + e->len - 4, 4); le32(nonce + 8, A);
        memcpy(ct, e->pkt + 16, (size_t)e->len - 16);
        CHECK(bd_aes_ccm_dec(key, 32, nonce, NULL, 0, ct, (size_t)cn, ct + cn, 8) && ct[1] == 67 && ct[4] == 0x0d && ct[9] == 0x12 && ct[11] == 0x08 && ct[12] == 87);
        CHECK(ct[cn - 7] == 0x35 && rd32(ct + cn - 6) == 0x3005);
    }
    /* a broadcast request that travelled: ignored without a NAK; an environment request to us: NAK NO_RESPONSE */
    n = mk_data(d, 67, (const uint8_t *)"\x12\x00", 2, true, 0);
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x3006, 0 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    sim_run(2000);
    CHECK(find_ev(0, A, X, 1) == NULL);
    n = mk_data(d, 67, (const uint8_t *)"\x1a\x00", 2, true, 0);
    n = mk_pkt(pk, A, X, 0x3007, 3 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 3);
    sim_run(2000);
    e = find_ev(0, A, X, 1);
    CHECK(e && !find_ev(0, A, X, 2) && ev_plain(e, p) == 13 && p[1] == 5 && p[5] == 8);
}

/* ------------------------------------------------------------------ traceroute */
static void trace_net(int n)                 /* a chain of n nodes, every link with its own SNR in each direction */
{
    sim_reset(n);
    for (int i = 0; i + 1 < n; i++) { sim_link(i, i + 1, true); sim_snr[i][i + 1] = 3 + 2 * i; sim_snr[i + 1][i] = -4 - i; }
    sim_start_all();
    sim_run(1300000);                        /* node info everywhere (two 10 min rounds at worst) */
}
static void t_trace(void)
{
    uint8_t p[256], d[64], pk[128];
    trace_net(2);
    uint32_t A = sim_id(0), B = sim_id(1), C = sim_id(2), D = sim_id(3);
    sim_select(0);
    CHECK(!mesh_mt.trace(A) && !mesh_mt.trace(0x55555555) && !mesh_mt.trace(MESH_BROADCAST));
    int ev0 = sim_nev;
    CHECK(mesh_mt.trace(B) && !mesh_mt.trace(B));                    /* one at a time */
    sim_run(30000);
    CHECK(I(0)->ntrace == 1 && I(0)->tr_to == B && I(0)->tr_nf == 0 && I(0)->tr_nb == 0 && I(0)->tr_sf[0] == 12 && I(0)->tr_sb[0] == -16);
    sim_ev_t *e = &sim_ev[ev0];                                      /* request: on the channel, not PKI; no payload */
    CHECK(rd32(e->pkt) == B && e->pkt[13] == 0x08 && (e->pkt[12] & 8) && ev_plain(e, p) == 6 && !memcmp(p, "\x08\x46\x18\x01\x48\x02", 6));
    e = find_port(1, B, 70, 0);                                      /* reply: snr_towards = [12], request_id */
    CHECK(e && rd32(e->pkt) == A && ev_plain(e, p) == 14 && !memcmp(p, "\x08\x46\x12\x03\x12\x01\x0c\x35", 8) && rd32(p + 8) == rd32(sim_ev[ev0].pkt + 8));
    CHECK(sim_nev - ev0 <= 3);                                       /* request, reply, 0-hop ACK of the reply */
    sim_select(0);
    CHECK(mesh_mt.trace(B));                                         /* the answer freed the slot */
    sim_run(30000);
    CHECK(I(0)->ntrace == 2);

    trace_net(3);                                                    /* A - B - C */
    sim_select(0);
    CHECK(mesh_mt.trace(C));
    sim_run(40000);
    CHECK(I(0)->ntrace == 1 && I(0)->tr_to == C && I(0)->tr_nf == 1 && I(0)->tr_fwd[0] == B && I(0)->tr_nb == 1 && I(0)->tr_back[0] == B);
    CHECK(I(0)->tr_sf[0] == 3 * 4 && I(0)->tr_sf[1] == 5 * 4 && I(0)->tr_sb[0] == -5 * 4 && I(0)->tr_sb[1] == -4 * 4);
    e = find_port(2, C, 70, 0);
    if (e) { ev_plain(e, p); dump("RouteDiscovery", p + 4, p[3]); }
    CHECK(e != NULL && I(1)->ntrace == 0 && I(2)->ntrace == 0);

    trace_net(4);                                                    /* A - B - C - D */
    sim_select(0);
    CHECK(mesh_mt.trace(D));
    sim_run(60000);
    CHECK(I(0)->ntrace == 1 && I(0)->tr_to == D && I(0)->tr_nf == 2 && I(0)->tr_fwd[0] == B && I(0)->tr_fwd[1] == C);
    CHECK(I(0)->tr_nb == 2 && I(0)->tr_back[0] == C && I(0)->tr_back[1] == B);
    CHECK(I(0)->tr_sf[0] == 12 && I(0)->tr_sf[1] == 20 && I(0)->tr_sf[2] == 28 && I(0)->tr_sb[0] == -24 && I(0)->tr_sb[1] == -20 && I(0)->tr_sb[2] == -16);
    e = find_port(3, D, 70, 0);
    if (e) { ev_plain(e, p); dump("RouteDiscovery", p + 4, p[3]); }
    /* nobody answers: the slot comes back after 90 s */
    sim_link(0, 1, false);
    sim_select(0);
    CHECK(mesh_mt.trace(D));
    sim_run(80000);
    sim_select(0);
    CHECK(!mesh_mt.trace(B));
    sim_run(15000);
    sim_select(0);
    CHECK(mesh_mt.trace(B) && I(0)->ntrace == 1);

    /* we are the destination of a request that lost a hop on the way: unknown hop and SNR padded in */
    sim_reset(1); sim_start_all(); sim_select(0);
    A = sim_id(0);
    const uint32_t X = 0xdeadbe04;
    int n = mk_data(d, 70, (const uint8_t *)"\x0a\x04\x11\x11\x11\x11\x12\x01\x14", 9, true, 0);
    n = mk_pkt(pk, A, X, 0x4001, 1 | 8 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, -7);
    sim_run(2000);
    e = find_ev(0, A, X, 0);
    static const uint8_t want[] = { 0x08, 0x46, 0x12, 0x21, 0x0a, 0x08, 0x11, 0x11, 0x11, 0x11, 0xff, 0xff, 0xff, 0xff, 0x12, 0x15, 0x14,
                                    0x80, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x01, 0xe4, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x01,
                                    0x35, 0x01, 0x40, 0x00, 0x00, 0x48, 0x00 };
    CHECK(e && e->pkt[13] == 0x08 && (e->pkt[12] & 8) && ev_plain(e, p) == (int)sizeof want && !memcmp(p, want, sizeof want));
    if (e) dump("RouteDiscovery", p + 4, p[3]);
    CHECK(sim_nev == 1);                                             /* the reply is the ACK */
    /* a reply passing through us: we go into route_back, the rest of the Data message survives */
    n = mk_data(d, 70, (const uint8_t *)"\x12\x01\x08", 3, false, 0x77);
    n = mk_pkt(pk, 0xdeadbe05, X, 0x4002, 3 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 2);
    sim_run(6000);
    e = find_ev(0, X, 0xdeadbe05, 0);
    CHECK(e && e->pkt[12] == (2 | 3 << 5) && ev_plain(e, p) == 23 && !memcmp(p, "\x08\x46\x12\x0c\x12\x01\x08\x1a\x04", 9) && rd32(p + 9) == A);
    CHECK(e && !memcmp(p + 13, "\x22\x01\x08\x35\x77\x00\x00\x00\x48\x00", 10));
    /* a broken RouteDiscovery is relayed untouched */
    n = mk_data(d, 70, (const uint8_t *)"\x0a\x03\x01\x02\x03", 5, false, 0);
    n = mk_pkt(pk, 0xdeadbe05, X, 0x4003, 2 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -70, 2);
    sim_run(6000);
    e = find_ev(0, X, 0xdeadbe05, 1);
    CHECK(e && e->len == n && !memcmp(e->pkt + 16, pk + 16, (size_t)n - 16));
    (void)C;
}

/* ------------------------------------------------------------------ MQTT */
static int mk_env(uint8_t *out, const uint8_t *pkt, int len, const char *chan, const char *gw)
{
    uint8_t m[400];
    int o = 0, e = 0;
    m[o++] = 0x0d; memcpy(m + o, pkt + 4, 4); o += 4;
    m[o++] = 0x15; memcpy(m + o, pkt, 4); o += 4;
    m[o++] = 0x18; m[o++] = pkt[13] & 0x7f; if (pkt[13] & 0x80) { m[o - 1] |= 0x80; m[o++] = 1; }
    m[o++] = 0x2a; m[o++] = (uint8_t)((len - 16) & 0x7f); if (len - 16 > 127) { m[o - 1] |= 0x80; m[o++] = (uint8_t)((len - 16) >> 7); }
    memcpy(m + o, pkt + 16, (size_t)len - 16); o += len - 16;
    m[o++] = 0x35; memcpy(m + o, pkt + 8, 4); o += 4;
    m[o++] = 0x48; m[o++] = pkt[12] & 7;
    if (pkt[12] & 8) { m[o++] = 0x50; m[o++] = 1; }
    m[o++] = 0x78; m[o++] = pkt[12] >> 5;
    out[e++] = 0x0a; out[e++] = (uint8_t)(o & 0x7f); if (o > 127) { out[e - 1] |= 0x80; out[e++] = (uint8_t)(o >> 7); }
    memcpy(out + e, m, (size_t)o); e += o;
    out[e++] = 0x12; out[e++] = (uint8_t)strlen(chan); memcpy(out + e, chan, strlen(chan)); e += (int)strlen(chan);
    out[e++] = 0x1a; out[e++] = (uint8_t)strlen(gw); memcpy(out + e, gw, strlen(gw)); e += (int)strlen(gw);
    return e;
}
static int count_pub(int src, uint32_t id)   /* publishes by src whose envelope carries packet id */
{
    int c = 0;
    for (int k = 0; k < sim_npub; k++) {
        if (sim_pub[k].src != src) continue;
        for (int i = 0; i + 5 <= sim_pub[k].len; i++) if (sim_pub[k].data[i] == 0x35 && rd32(sim_pub[k].data + i + 1) == id) { c++; break; }
    }
    return c;
}
static void mqtt_on(int i, bool down) { I(i)->cfg.mqtt_on = 1; I(i)->cfg.mqtt_up = 1; I(i)->cfg.mqtt_down = down; I(i)->mqtt_up = true; }
static void t_mqtt(void)
{
    char topics[8][80];
    uint8_t d[256], pk[256], env[600], p[256];
    int n, en;
    sim_reset(1); sim_start_all(); sim_select(0);
    CHECK(mesh_mt.mqtt_subs(topics, 8) == 0);                        /* gateway off */
    mcfg.mqtt_on = 1;
    CHECK(mesh_mt.mqtt_subs(topics, 8) == 2 && !strcmp(topics[0], "msh/EU_868/2/e/LongFast/+") && !strcmp(topics[1], "msh/EU_868/2/e/PKI/+"));
    mcfg.region = 5; memcpy(mcfg.mqtt_root, "0123456789abcdef", 16);
    mcfg.mt_nchan = 3; memcpy(mcfg.mt_chan[1].name, "priv", 5); memcpy(mcfg.mt_chan[2].name, "a/b", 4);
    CHECK(mesh_mt.mqtt_subs(topics, 8) == 3 && !strcmp(topics[0], "0123456789abcdef/EU_868/2/e/LongFast/+") && !strcmp(topics[1], "0123456789abcdef/EU_868/2/e/PKI/+"));
    CHECK(!strcmp(topics[2], "0123456789abcdef/EU_868/2/e/priv/+") && mesh_mt.mqtt_subs(topics, 2) == 2 && mesh_mt.mqtt_subs(topics, 0) == 0);
    mcfg.region = 0; CHECK(mesh_mt.mqtt_subs(topics, 8) == 0);

    /* three nodes. A and B share only the broker; C hears B on the radio and has no broker. */
    sim_reset(3); sim_link(1, 2, true);
    uint32_t A = sim_id(0), B = sim_id(1), id;
    mqtt_on(0, false); mqtt_on(1, false);
    sim_start_all();
    sim_run(700000);
    mesh_node_t *na = sim_find(1, A), *nb = sim_find(0, B);
    CHECK(na && na->has_key && !strcmp(na->name, "Node A") && nb && nb->has_key);         /* node info through the broker */
    CHECK(sim_find(2, A) == NULL);                                   /* mqtt_down off: nothing of A on B's radio */
    int pub0 = sim_npub;
    id = send_from(0, MESH_BROADCAST, 0, "via broker");
    sim_run(60000);
    CHECK(I(1)->nmsg == 1 && !strcmp(I(1)->msgs[0].text, "via broker") && I(1)->msgs[0].from == A && I(0)->nmsg == 0 && I(2)->nmsg == 0);
    CHECK(count_pub(0, id) == 1 && count_pub(1, id) == 0 && sim_count_tx(1, A, id) == 0 && sim_count_tx(0, A, id) == 3);
    CHECK(sim_acked(0, id) == 0);                                    /* the broker is no implicit ACK */
    sim_pub_t *pb = &sim_pub[pub0];
    CHECK(!strcmp(pb->topic, "msh/EU_868/2/e/LongFast/!12131415") && pb->len > 40 && !memcmp(pb->data + pb->len - 11, "\x1a\x09!12131415", 11));
    dump("ServiceEnvelope", pb->data, pb->len);
    for (int k = 0; k < sim_nev; k++) if (rd32(sim_ev[k].pkt + 8) == id) { n = ev_plain(&sim_ev[k], p); CHECK(n == 16 && p[n - 2] == 0x48 && p[n - 1] == 1); break; }   /* ok_to_mqtt */

    /* DM through the broker, and the ACK back the same way */
    id = send_from(0, B, 0, "dm via broker");
    sim_run(30000);
    CHECK(I(1)->nmsg == 2 && (I(1)->msgs[1].flags & MSG_DM) && sim_acked(0, id) == 1 && count_pub(0, id) == 1);
    for (int k = 0; k < sim_npub; k++) if (sim_pub[k].src == 0 && count_pub(0, id) && strstr(sim_pub[k].topic, "/PKI/")) { CHECK(!strcmp(sim_pub[k].topic, "msh/EU_868/2/e/PKI/!12131415")); break; }

    /* downlink to the radio: public server + public key = sent once with no hops left, marked via_mqtt */
    I(1)->cfg.mqtt_down = 1; sim_select(0); sim_select(1);
    id = send_from(0, MESH_BROADCAST, 0, "to the radio");
    sim_run(60000);
    CHECK(I(1)->nmsg == 3 && sim_count_tx(1, A, id) == 1 && I(2)->nmsg == 1 && !strcmp(I(2)->msgs[0].text, "to the radio"));
    for (int k = 0; k < sim_nev; k++) if (sim_ev[k].src == 1 && rd32(sim_ev[k].pkt + 8) == id) CHECK(sim_ev[k].pkt[12] == (0 | 0x10 | 3 << 5) && sim_ev[k].pkt[15] == (B & 0xFF));
    CHECK(sim_count_tx(2, A, id) == 0);
    /* a private broker: normal flooding, hop_limit - 1 */
    sim_select(1); memcpy(mcfg.mqtt_host, "10.1.2.3:1884", 14);
    id = send_from(0, MESH_BROADCAST, 0, "private");
    sim_run(60000);
    for (int k = 0; k < sim_nev; k++) if (sim_ev[k].src == 1 && rd32(sim_ev[k].pkt + 8) == id) CHECK(sim_ev[k].pkt[12] == (2 | 0x10 | 3 << 5));
    CHECK(sim_count_tx(1, A, id) == 1 && sim_count_tx(2, A, id) == 1 && I(2)->nmsg == 2);
    /* C gets a broker of its own (other root): what it heard with via_mqtt set never goes back up */
    mqtt_on(2, true); sim_select(1); sim_select(2); memcpy(mcfg.mqtt_root, "other", 6);
    pub0 = sim_npub;
    id = send_from(0, MESH_BROADCAST, 0, "no loop");
    sim_run(60000);
    CHECK(I(2)->nmsg == 3 && count_pub(2, id) == 0 && count_pub(1, id) == 0 && count_pub(0, id) == 1);

    /* uplink of what we hear on the radio: only with the sender's ok_to_mqtt bit on a public server */
    sim_reset(1); mqtt_on(0, true); sim_start_all(); sim_select(0);
    A = sim_id(0);
    const uint32_t X = 0xdeadbe06;
    n = mk_data(d, 1, (const uint8_t *)"keep me off", 11, false, 0);
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x5001, 3 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -91, 4);
    CHECK(I(0)->nmsg == 1 && sim_npub == 0);
    n = mk_data(d, 1, (const uint8_t *)"uplink me", 9, false, 0); d[n - 1] = 1;
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x5002, 2 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -91, 4);
    CHECK(I(0)->nmsg == 2 && sim_npub == 1 && !strcmp(sim_pub[0].topic, "msh/EU_868/2/e/LongFast/!12131415") && count_pub(0, 0x5002) == 1);
    dump("ServiceEnvelope", sim_pub[0].data, sim_pub[0].len);
    CHECK(sim_pub[0].len > 30 && !memcmp(sim_pub[0].data + 2, "\x0d\x06\xbe\xad\xde\x15\xff\xff\xff\xff\x18\x08\x2a", 13) && !memcmp(sim_pub[0].data + 16, pk + 16, (size_t)n - 16));
    n = mk_data(d, 66, (const uint8_t *)"seq 1", 5, false, 0); d[n - 1] = 1;           /* RANGE_TEST never, on the default server */
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x5003, 0, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -91, 4);
    pk[12] |= 0x10; le32(pk + 8, 0x5004);                                               /* via_mqtt on air: never */
    mesh_mt.rx(pk, n, -91, 4);
    CHECK(sim_npub == 1);
    le32(pk, 0xdeadbe07); pk[13] = 0; pk[12] = 3 | 3 << 5; le32(pk + 8, 0x5005);        /* someone else's PKI DM: PKI topic */
    mesh_mt.rx(pk, n, -91, 4);
    CHECK(sim_npub == 2 && !strcmp(sim_pub[1].topic, "msh/EU_868/2/e/PKI/!12131415"));
    memcpy(mcfg.mqtt_host, "192.168.1.10", 13);                                         /* private server: the bit does not matter */
    n = mk_data(d, 1, (const uint8_t *)"lan", 3, false, 0);
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x5006, 0, 0x08, d, n, defaultpsk, 16);
    mesh_mt.rx(pk, n, -91, 4);
    CHECK(sim_npub == 3);
    memcpy(mcfg.mqtt_host, "192.168.1.999", 14);                                        /* not an address */
    le32(pk + 8, 0x5007); mesh_mt.rx(pk, n, -91, 4);
    mcfg.mqtt_up = 0; memcpy(mcfg.mqtt_host, "192.168.1.10", 13);
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x5008, 0, 0x08, d, mk_data(d, 1, (const uint8_t *)"lan", 3, false, 0), defaultpsk, 16);
    mesh_mt.rx(pk, n, -91, 4);
    CHECK(sim_npub == 3);
    mcfg.mqtt_up = 1; memcpy(mcfg.mqtt_host, "mqtt.meshtastic.org", 20);

    /* envelopes by hand: what must be ignored */
    int m0 = I(0)->nmsg, ev0;
    sim_ev_t *e2;
    n = mk_data(d, 1, (const uint8_t *)"from the net", 12, false, 0);
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x6001, 3 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    en = mk_env(env, pk, n, "LongFast", "!12131415");   mesh_mt.mqtt_rx("t", env, en);  /* our own gateway id */
    en = mk_env(env, pk, n, "Elsewhere", "!0badcafe");  mesh_mt.mqtt_rx("t", env, en);  /* not one of our channels */
    pk[12] |= 0; { uint8_t sv = pk[4]; le32(pk + 4, A); en = mk_env(env, pk, n, "LongFast", "!0badcafe"); mesh_mt.mqtt_rx("t", env, en); le32(pk + 4, X); (void)sv; }   /* claims to be from us */
    en = mk_env(env, pk, n, "LongFast", "!0badcafe");
    for (int i = 0; i < en; i++) if (env[i] == 0x48 && env[i + 1] == 3 && env[i + 2] == 0x78) { env[i + 1] = 9; mesh_mt.mqtt_rx("t", env, en); env[i + 1] = 3; }   /* hop_limit 9 */
    for (int i = 0; i < en; i++) if (env[i] == 0x2a && env[i + 2] == pk[16]) { env[i] = 0x22; mesh_mt.mqtt_rx("t", env, en); env[i] = 0x2a; break; }   /* decoded variant */
    mesh_mt.mqtt_rx("t", env, en - 1); mesh_mt.mqtt_rx("t", env, 0); mesh_mt.mqtt_rx("t", NULL, 5);
    pk[16] ^= 0x55; { int e2 = mk_env(env + 300, pk, n, "LongFast", "!0badcafe"); mesh_mt.mqtt_rx("t", env + 300, e2); } pk[16] ^= 0x55;   /* does not decrypt */
    mcfg.mqtt_on = 0; mesh_mt.mqtt_rx("t", env, en); mcfg.mqtt_on = 1;
    CHECK(I(0)->nmsg == m0);
    ev0 = sim_nev;
    mesh_mt.mqtt_rx("t", env, en); mesh_mt.mqtt_rx("t", env, en);                       /* accepted once; channel name any case */
    en = mk_env(env, pk, n, "LONGFAST", "!0badcafe"); mesh_mt.mqtt_rx("t", env, en);
    CHECK(I(0)->nmsg == m0 + 1 && !strcmp(I(0)->msgs[m0].text, "from the net") && sim_npub == 3);
    sim_run(5000);
    e2 = NULL;
    for (int k = ev0; k < sim_nev; k++) if (rd32(sim_ev[k].pkt + 8) == 0x6001) e2 = &sim_ev[k];
    CHECK(sim_count_tx(0, X, 0x6001) == 1 && e2 && e2->pkt[12] == (0 | 0x10 | 3 << 5));   /* mqtt_down: once, zero hops */
    mesh_mt.rx(pk, n, -80, 5);                                                          /* the same packet from the radio: a duplicate */
    CHECK(I(0)->nmsg == m0 + 1);
    le32(pk + 8, 0x6002); mesh_mt.rx(pk, n, -80, 5);                                    /* garbage now, but the id is new: relay queued */
    n = mk_pkt(pk, MESH_BROADCAST, X, 0x6003, 3 | 3 << 5, 0x08, d, mk_data(d, 1, (const uint8_t *)"radio first", 11, false, 0), defaultpsk, 16);
    mesh_mt.rx(pk, n, -80, 5);
    en = mk_env(env, pk, n, "LongFast", "!0badcafe"); mesh_mt.mqtt_rx("t", env, en);    /* broker copy must not cancel the relay */
    ev0 = sim_nev;
    sim_run(8000);
    CHECK(I(0)->nmsg == m0 + 2 && sim_count_tx(0, X, 0x6003) == 1);
    /* a DM for us from the broker with want_ack: one ACK, on the radio and up to the broker */
    int np0 = sim_npub;
    n = mk_data(d, 4, (const uint8_t *)"\x12\x01Q", 3, false, 0);
    n = mk_pkt(pk, A, X, 0x6004, 3 | 8 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    en = mk_env(env, pk, n, "LongFast", "!0badcafe");
    ev0 = sim_nev;
    mesh_mt.mqtt_rx("t", env, en); mesh_mt.mqtt_rx("t", env, en);
    sim_run(3000);
    CHECK(sim_nev == ev0 + 1 && rd32(sim_ev[ev0].pkt) == X && ev_plain(&sim_ev[ev0], p) == 13 && p[1] == 5 && sim_npub == np0 + 1);
}

/* ------------------------------------------------------------------ fuzz */
#include "mt_test_chan.c"
#include "mt_test_phone.c"
#include "mt_test_phone_fuzz.c"

static int fuzz_rd(uint8_t *b)                /* a RouteDiscovery, mostly well-formed */
{
    int o = 0;
    for (int f = 1; f <= 4; f++) {
        int cnt = (int)(sim_rand() % 11);
        if (!(sim_rand() & 3)) continue;
        b[o++] = (uint8_t)(f << 3 | 2);
        if (f & 1) { b[o++] = (uint8_t)(cnt * 4); for (int i = 0; i < cnt * 4; i++) b[o++] = (uint8_t)sim_rand(); }
        else {
            int lp = o++;
            for (int i = 0; i < cnt; i++) { if (sim_rand() & 1) b[o++] = (uint8_t)(sim_rand() & 0x7f); else { memset(b + o, 0xff, 9); b[o] = (uint8_t)(0x80 | sim_rand()); b[o + 9] = 1; o += 10; } }
            b[lp] = (uint8_t)(o - lp - 1);
        }
    }
    return o;
}
static int fuzz_tel(uint8_t *b)               /* a Telemetry with device or environment metrics, any float */
{
    int o = 0, v = 2 + (int)(sim_rand() % 3), lp;
    b[o++] = (uint8_t)(v << 3 | 2); lp = o++;
    for (int f = 1; f <= 5; f++) {
        if (!(sim_rand() & 3)) continue;
        if ((sim_rand() & 7) == 0 || (v == 2 && (f == 1 || f == 5))) { b[o++] = (uint8_t)(f << 3); b[o++] = (uint8_t)(sim_rand() & 0x7f); }
        else { uint32_t u = sim_rand(); float x = (float)(int)(sim_rand() % 2000) / 7.0f - 100.0f; b[o++] = (uint8_t)(f << 3 | 5); if (sim_rand() & 3) memcpy(b + o, &x, 4); else memcpy(b + o, &u, 4); o += 4; }
    }
    b[lp] = (uint8_t)(o - lp - 1);
    return o;
}
static void t_fuzz(long total)
{
    enum { CORPUS = 48 };
    static uint8_t corpus[CORPUS][MESH_PKT_MAX];
    static int clen[CORPUS];
    int nc = 0;
    uint8_t d[300], pk[300], sh[32], pkey[32];
    sim_reset(2); sim_link(0, 1, true);
    I(0)->cfg.region = I(1)->cfg.region = 3;                         /* US: no duty cycle, keep it transmitting */
    I(0)->has_pos = I(1)->has_pos = true; I(0)->lat = 1; I(1)->lat = 450000000; I(1)->lon = 90000000;
    I(0)->cfg.telemetry = I(1)->cfg.telemetry = 1; I(1)->batt_pct = 50; I(1)->batt_mv = 3900;
    mqtt_on(0, true); mqtt_on(1, true);
    uint32_t A = sim_id(0), B = sim_id(1);
    sim_start_all();
    sim_run(70000);
    send_from(0, MESH_BROADCAST, 0, "corpus text"); send_from(0, B, 0, "corpus dm");
    sim_select(0); mesh_mt.trace(B);
    sim_run(20000);
    for (int k = 0; k < sim_nev && nc < CORPUS; k++) { memcpy(corpus[nc], sim_ev[k].pkt, (size_t)sim_ev[k].len); clen[nc++] = sim_ev[k].len; }
    CHECK(nc >= 8);
    bd_x25519(sh, I(0)->self.x_prv, I(1)->self.x_pub); bd_sha256(sh, 32, pkey);
    sim_select(1);
    mcfg.mt_nchan = 3; memcpy(mcfg.mt_chan[1].name, "f", 2); mcfg.mt_chan[1].psk_len = 0;
    memcpy(mcfg.mt_chan[2].name, "g", 2); memset(mcfg.mt_chan[2].psk, 7, 16); mcfg.mt_chan[2].psk_len = 16;
    mesh_cfg_t keep = mcfg;                                          /* the phone fuzz changes the settings */
    sim_log_tx = false;
    fuzz_phone_start(1, B, A);
    alarm(1500);                                                     /* a hang kills the test */
    uint32_t delivered0 = (uint32_t)I(1)->nmsg, tx0 = I(1)->ntx, seq = 0x40000000, last_sent = 0;
    long n_mq = 0, n_rx = 0, n_ph = 0;
    uint32_t last_trace = 0;
    int tr0 = I(1)->ntrace;
    for (long it = 0; it < total; it++) {
        int len = 0, kind = (int)(it % 9);
        bool mqk = kind >= 7;                                         /* 2 in 9 go through mqtt_rx as envelopes */
        if (mqk) kind = (sim_rand() % 8) ? 2 + (int)(sim_rand() % 5) : 0;
        uint32_t r = sim_rand();
        uint32_t to = (r & 3) == 0 ? MESH_BROADCAST : (r & 3) == 1 ? B : (r & 3) == 2 ? A : sim_rand();
        uint32_t from = (r >> 2 & 3) == 0 ? sim_rand() : (r >> 2 & 3) == 1 ? B : A;
        uint8_t flags = (uint8_t)(r >> 8);
        if (kind == 0) {                                             /* noise of any length */
            len = (int)(sim_rand() % 257); if (len > 255) len = 255;
            for (int i = 0; i < len; i++) pk[i] = (uint8_t)sim_rand();
        } else if (kind == 1) {                                      /* plausible header, random body */
            len = 16 + (int)(sim_rand() % 240);
            for (int i = 16; i < len; i++) pk[i] = (uint8_t)sim_rand();
            le32(pk, to); le32(pk + 4, from); le32(pk + 8, seq++); pk[12] = flags;
            pk[13] = (r >> 16 & 1) ? 0x08 : (r >> 17 & 1) ? 0 : (uint8_t)(r >> 20); pk[14] = (r >> 18 & 1) ? 0 : (uint8_t)B; pk[15] = (uint8_t)(r >> 24);
        } else if (kind == 2) {                                      /* a real packet with a few bytes changed */
            int c = (int)(sim_rand() % (uint32_t)nc);
            len = clen[c]; memcpy(pk, corpus[c], (size_t)len);
            for (int m = (int)(sim_rand() % 4); m >= 0; m--) pk[sim_rand() % (uint32_t)len] ^= (uint8_t)(1u << (sim_rand() & 7));
            if (sim_rand() & 1) len = (int)(sim_rand() % (uint32_t)(len + 1));
        } else {                                                     /* correctly encrypted, hostile inside */
            int n, pl = (int)(sim_rand() % 200);
            uint8_t inner[256];
            for (int i = 0; i < pl; i++) inner[i] = (uint8_t)sim_rand();
            if (kind == 3) { n = (int)(sim_rand() % 236); for (int i = 0; i < n; i++) d[i] = (uint8_t)sim_rand(); }
            else {
                static const uint8_t ports[] = { 1, 3, 4, 5, 5, 67, 70, 0 };
                uint32_t port = ports[sim_rand() & 7];
                if (sim_rand() & 1) {                                /* start from something valid */
                    int c = (int)(sim_rand() % (uint32_t)nc);
                    if (corpus[c][13] == 0x08 && clen[c] > 20) {
                        uint8_t t[256];
                        int tn = clen[c] - 16;
                        memcpy(t, corpus[c] + 16, (size_t)tn); ctr(defaultpsk, 16, rd32(corpus[c] + 4), rd32(corpus[c] + 8), t, tn);
                        pl = t[3] < 200 ? t[3] : 0; memcpy(inner, t + 4, (size_t)pl); port = t[1];
                        for (int m = (int)(sim_rand() % 3); m > 0 && pl; m--) inner[sim_rand() % (uint32_t)pl] = (uint8_t)sim_rand();
                    }
                }
                if (port == 70 && (sim_rand() & 3)) { pl = fuzz_rd(inner); if (pl > 199) pl = 199; }
                if (port == 67 && (sim_rand() & 3)) pl = fuzz_tel(inner);
                if (pl > 120) { d[0] = 0x08; d[1] = (uint8_t)port; d[2] = 0x12; d[3] = (uint8_t)(0x80 | (pl & 0x7F)); d[4] = (uint8_t)(pl >> 7); memcpy(d + 5, inner, (size_t)pl); n = 5 + pl; }
                else n = mk_data(d, port, inner, pl, sim_rand() & 1, (sim_rand() & 3) ? 0 : (sim_rand() & 1) ? last_sent : (sim_rand() & 1) ? last_trace : sim_rand());
                if (!(sim_rand() & 7)) n = (int)(sim_rand() % (uint32_t)(n + 1));                 /* truncated */
                if (!(sim_rand() & 7) && n) d[sim_rand() % (uint32_t)n] ^= (uint8_t)sim_rand();
            }
            if (kind == 6 && n <= 220) {                             /* PKI from A to B */
                uint8_t nonce[13] = { 0 };
                uint32_t id = seq++, extra = sim_rand();
                le32(pk, B); le32(pk + 4, A); le32(pk + 8, id); pk[12] = flags; pk[13] = 0; pk[14] = 0; pk[15] = (uint8_t)A;
                le32(nonce, id); le32(nonce + 4, extra); le32(nonce + 8, A);
                memcpy(pk + 16, d, (size_t)n);
                bd_aes_ccm_enc(pkey, 32, nonce, NULL, 0, pk + 16, (size_t)n, pk + 16 + n, 8);
                le32(pk + 16 + n + 8, extra);
                len = 16 + n + 12;
            } else {
                int ch = (int)(sim_rand() % 3);
                uint8_t key[32];
                int kl = mt_test_chan_key(ch, key);
                len = mk_pkt(pk, to, from, seq++, flags, (uint8_t)mt_test_chan_hash(ch), d, n, key, kl);
            }
        }
        sim_select(1);
        if (mqk) {
            static const char *chans[] = { "LongFast", "PKI", "f", "g", "longfast", "nope", "", "PKI" };
            static uint8_t env[700];
            char gw[16];
            int en;
            snprintf(gw, sizeof gw, "!%08x", (unsigned)((sim_rand() & 15) ? sim_rand() : B));
            if (len >= 16) {
                en = mk_env(env, pk, len, chans[sim_rand() & 7], gw);
                if (!(sim_rand() & 3)) for (int m = (int)(sim_rand() % 4); m >= 0; m--) env[sim_rand() % (uint32_t)en] ^= (uint8_t)(1u << (sim_rand() & 7));
                if (!(sim_rand() & 7)) en = (int)(sim_rand() % (uint32_t)(en + 1));
                if (en > 0 && !(sim_rand() & 15)) for (int m = 0; m < 3; m++) env[sim_rand() % (uint32_t)en] = (uint8_t)sim_rand();
            } else { en = (int)(sim_rand() % 600); for (int i = 0; i < en; i++) env[i] = (uint8_t)sim_rand(); }
            if (en < 0) en = 0;
            uint8_t *exact = malloc((size_t)en + 1);                 /* exact size: ASan sees any over-read */
            memcpy(exact, env, (size_t)en);
            mesh_mt.mqtt_rx("msh/US/2/e/LongFast/!00000000", en || (it & 1) ? exact : NULL, en);
            free(exact);
            n_mq++;
        } else {
            uint8_t *exact = malloc((size_t)len + 1);
            memcpy(exact, pk, (size_t)len);
            mesh_mt.rx(len || (it & 1) ? exact : NULL, len, (int)(sim_rand() % 300) - 200, (int)(sim_rand() % 400) - 200);
            free(exact);
            n_rx++;
        }
        if ((it & 7) == 3 && fuzz_phone(B, A)) n_ph++;                /* and a ToRadio frame from the phone app */
        sim_select(1);
        if ((it & 15) == 0) { sim_ms += 50; mesh_mt.tick(sim_ms); }
        if ((it & 4095) == 0) { last_sent = mesh_mt.send((it & 4096) ? A : MESH_BROADCAST, (int)(sim_rand() % 4), "fuzz"); mesh_mt.announce(); mesh_mt.chan_name((int)(sim_rand() % 8) - 2); mesh_mt.telemetry();
            if (mesh_mt.trace(A)) { for (int q = 0; q < 8; q++) { sim_ms += 100; mesh_mt.tick(sim_ms); } }
            char tp[8][80]; mesh_mt.mqtt_subs(tp, (int)(sim_rand() % 9)); }
        last_trace = mt_test_trace_id();
    }
    alarm(0);
    printf("  fuzz: %ld through rx(), %ld through mqtt_rx(), %ld phone frames (%d answers, %d restarts); %u texts delivered, %u packets transmitted, %d nodes, %d ack reports, %d traces\n",
           n_rx, n_mq, n_ph, sim_nfr, I(1)->nrestart, (unsigned)I(1)->nmsg - delivered0, (unsigned)(I(1)->ntx - tx0), I(1)->nn, I(1)->nack, I(1)->ntrace - tr0);
    CHECK(I(1)->nn <= MESH_NODES_MAX);
    if (total >= 100000) CHECK((uint32_t)I(1)->nmsg - delivered0 > 100 && I(1)->ntx - tx0 > 1000);   /* the fuzz reached the handlers */
    for (int k = 0; k < I(1)->nn; k++) {                             /* everything stored is terminated, clean text */
        mesh_node_t *nd = &I(1)->nodes[k];
        CHECK(memchr(nd->name, 0, sizeof nd->name) && memchr(nd->tag, 0, sizeof nd->tag));
    }
    /* and it still works */
    sim_log_tx = true; sim_nev = 0; I(1)->nmsg = 0;
    sim_phone = -1; sim_ntr = 0;
    sim_select(1); mcfg = keep; mcfg.mt_nchan = 1; mesh_mt.start();
    sim_run(700000);
    uint32_t id = send_from(0, MESH_BROADCAST, 0, "still alive");
    sim_run(20000);
    if (!id || I(1)->nmsg < 1) { printf("    id %08x nmsg %d\n", (unsigned)id, I(1)->nmsg); evlog(0); }
    CHECK(id && I(1)->nmsg >= 1 && !strcmp(I(1)->msgs[I(1)->nmsg - 1].text, "still alive"));
}


int main(int argc, char **argv)
{
    long fuzz = argc > 1 ? atol(argv[1]) : 4500000;
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("known answers\n");  t_kat();
    printf("firmware PKI test vector\n"); t_vector();
    printf("two nodes\n");      t_pair();
    printf("requests\n");       t_requests();
    printf("relaying\n");       t_chain();
    printf("telemetry\n");      t_telemetry();
    printf("traceroute\n");     t_trace();
    printf("mqtt\n");           t_mqtt();
    printf("secondary channels\n"); t_channels();
    printf("channel-encrypted direct messages\n"); t_chan_dm();
    printf("phone app link\n"); t_phone();
    if (fuzz > 0) { printf("fuzz\n"); t_fuzz(fuzz); }
    printf("%d checks passed, %d failed\n", n_ok, n_bad);
    return n_bad ? 1 : 0;
}
