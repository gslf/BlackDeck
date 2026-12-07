/* BlackDeck - host tests for the Meshtastic module: secondary channels and channel-encrypted direct
 * messages. A fragment of mt_test.c (included by it, not built alone): it uses its CHECK macro, its
 * packet helpers and the simulated nodes of mt_stub.c. */

/* XOR of n bytes: the building block of the channel hash (Channels::generateHash). */
static uint8_t xor_t(const uint8_t *p, int n)
{
    uint8_t h = 0;
    while (n--) h ^= *p++;
    return h;
}

/* Give node i a secondary channel in slot `slot`. */
static void set_chan(int i, int slot, const char *name, const uint8_t *key, int klen)
{
    sim_select(i);
    memset(&mcfg.mt_chan[slot], 0, sizeof mcfg.mt_chan[slot]);
    memcpy(mcfg.mt_chan[slot].name, name, strlen(name));
    if (klen) memcpy(mcfg.mt_chan[slot].psk, key, (size_t)klen);
    mcfg.mt_chan[slot].psk_len = (uint8_t)klen;
    if (mcfg.mt_nchan < slot + 1) mcfg.mt_nchan = (uint8_t)(slot + 1);
}

/* The event (transmission by node src) of packet id from node `from`; NULL if there is none. */
static sim_ev_t *find_id(int src, uint32_t from, uint32_t id)
{
    for (int e = 0; e < sim_nev; e++)
        if (sim_ev[e].src == src && rd32(sim_ev[e].pkt + 4) == from && rd32(sim_ev[e].pkt + 8) == id) return &sim_ev[e];
    return NULL;
}

/* ------------------------------------------------------------------ secondary channels */
static void t_channels(void)
{
    uint8_t side[16], k1[16], k2[16], p[256], k[32];
    uint32_t A, B, id;
    sim_ev_t *e;
    for (int i = 0; i < 16; i++) { side[i] = (uint8_t)(0x50 + i * 3); k1[i] = (uint8_t)(i + 1); k2[i] = (uint8_t)(16 - i); }

    /* A - C - B in a line; A and B share the channel "side" (in different slots), C only has the primary */
    sim_reset(3); sim_link(0, 1, true); sim_link(1, 2, true);
    A = sim_id(0); B = sim_id(2);
    set_chan(0, 1, "side", side, 16);
    set_chan(2, 1, "other", k1, 16);
    set_chan(2, 2, "side", side, 16);
    sim_start_all();

    /* hash = xor(name) ^ xor(key), per channel; the key is the configured one */
    sim_select(0);
    uint8_t h_side = (uint8_t)(xor_t((const uint8_t *)"side", 4) ^ xor_t(side, 16));
    CHECK(mesh_mt.chan_count() == 2 && !strcmp(mesh_mt.chan_name(1), "side") && !strcmp(mesh_mt.chan_name(0), "LongFast"));
    CHECK(mt_test_chan_hash(1) == h_side && mt_test_chan_hash(0) == 0x08 && h_side != 0x08);
    CHECK(mt_test_chan_key(1, k) == 16 && !memcmp(k, side, 16));
    sim_select(2);
    CHECK(mesh_mt.chan_count() == 3 && mt_test_chan_hash(2) == h_side && mt_test_chan_hash(1) != h_side);
    /* the frequency slot comes from the primary channel's name only */
    hal_lora_cfg_t c0, c1;
    sim_select(0); CHECK(mesh_mt.radio(&c0));
    sim_select(1); CHECK(mesh_mt.radio(&c1) && c0.freq_hz == c1.freq_hz);

    /* a text on the secondary channel: the header carries its hash, the body is encrypted with its key */
    id = send_from(0, MESH_BROADCAST, 1, "on the side");
    sim_run(20000);
    e = find_id(0, A, id);
    CHECK(id && e && e->pkt[13] == h_side && rd32(e->pkt) == MESH_BROADCAST);
    if (e) {
        int n = e->len - 16;
        memcpy(p, e->pkt + 16, (size_t)n); ctr(side, 16, A, id, p, n);
        CHECK(n > 15 && p[0] == 0x08 && p[1] == 1 && p[2] == 0x12 && p[3] == 11 && !memcmp(p + 4, "on the side", 11));
        ev_plain(e, p);
        CHECK(memcmp(p + 4, "on the side", 11) != 0);                /* not readable with the primary key */
    }
    /* C cannot read it but relays it untouched (one hop less); B reads it and files it under its own slot */
    e = find_id(1, A, id);
    CHECK(I(1)->nmsg == 0 && e && e->pkt[13] == h_side && (e->pkt[12] & 7) == 2 && sim_count_tx(1, A, id) == 1);
    CHECK(I(2)->nmsg == 1 && I(2)->msgs[0].chan == 2 && !strcmp(I(2)->msgs[0].text, "on the side") && I(2)->msgs[0].from == A);
    CHECK(sim_acked(0, id) == 1);                                    /* C's relay is the implicit ACK */

    /* and back: B answers on its slot 2, A files it under its slot 1; the primary still works */
    id = send_from(2, MESH_BROADCAST, 2, "side reply");
    sim_run(20000);
    e = find_id(2, B, id);
    CHECK(id && e && e->pkt[13] == h_side && I(0)->nmsg == 1 && I(0)->msgs[0].chan == 1 && !strcmp(I(0)->msgs[0].text, "side reply"));
    id = send_from(2, MESH_BROADCAST, 0, "primary");
    sim_run(20000);
    e = find_id(2, B, id);
    CHECK(e && e->pkt[13] == 0x08 && I(0)->nmsg == 2 && I(0)->msgs[1].chan == 0 && I(1)->nmsg == 1);
    CHECK(send_from(0, MESH_BROADCAST, 2, "no such channel") == 0 && send_from(2, MESH_BROADCAST, 3, "no such channel") == 0);
    /* B's channel "other" is not A's: A hears nothing of it */
    id = send_from(2, MESH_BROADCAST, 1, "elsewhere");
    sim_run(20000);
    CHECK(id && I(0)->nmsg == 2 && sim_count_tx(1, B, id) == 1);

    /* two channels with the same hash and different keys: the key that decodes picks the channel */
    sim_reset(2); sim_link(0, 1, true);
    A = sim_id(0);
    set_chan(0, 1, "ab", k1, 16); set_chan(0, 2, "ba", k2, 16);
    set_chan(1, 1, "ab", k1, 16); set_chan(1, 2, "ba", k2, 16);
    sim_start_all();
    sim_select(0);
    CHECK(mt_test_chan_hash(1) == mt_test_chan_hash(2));
    id = send_from(0, MESH_BROADCAST, 2, "second of the twins");
    sim_run(5000);
    CHECK(id && I(1)->nmsg == 1 && I(1)->msgs[0].chan == 2);
    id = send_from(0, MESH_BROADCAST, 1, "first of the twins");
    sim_run(5000);
    CHECK(id && I(1)->nmsg == 2 && I(1)->msgs[1].chan == 1);

    /* a secondary channel without a key uses the primary's key, but has its own hash (its name) */
    set_chan(0, 3, "open", NULL, 0); set_chan(1, 3, "open", NULL, 0);
    sim_select(0);
    CHECK(mt_test_chan_key(3, k) == 16 && !memcmp(k, defaultpsk, 16));
    CHECK(mt_test_chan_hash(3) == (uint8_t)(xor_t((const uint8_t *)"open", 4) ^ xor_t(defaultpsk, 16)));
    id = send_from(0, MESH_BROADCAST, 3, "keyless");
    sim_run(5000);
    CHECK(id && I(1)->nmsg == 3 && I(1)->msgs[2].chan == 3);

    /* node info, heard on the primary, records the channel; a channel packet to that node goes there.
     * A node known on a secondary channel gets its channel-encrypted packets on that one. */
    sim_run(45000);
    mesh_node_t *nb = sim_find(0, sim_id(1));
    CHECK(nb && nb->has_key && nb->proto[1] == 0);
    if (nb) {
        nb->proto[1] = 2;
        sim_select(0);
        CHECK(mesh_mt.trace(sim_id(1)));                             /* traceroute: never PKI */
        sim_run(3000);
        e = find_ev(0, A, sim_id(1), 0);
        for (int n = 1; e && e->pkt[13] == 0x08; n++) e = find_ev(0, A, sim_id(1), n);   /* skip earlier primary-channel ones */
        CHECK(e && e->pkt[13] == (uint8_t)mt_test_chan_hash(2));
    }
}

/* ------------------------------------------------------------------ channel-encrypted direct messages */
static void t_chan_dm(void)
{
    uint8_t p[256], d[64], pk[128], side[16];
    uint32_t A, B, id;
    sim_ev_t *e;
    int n;
    for (int i = 0; i < 16; i++) side[i] = (uint8_t)(0xA0 + i);
    sim_reset(2); sim_link(0, 1, true);
    A = sim_id(0); B = sim_id(1);
    sim_start_all();

    /* can_dm: any real node but ourselves, with or without a public key */
    sim_select(0);
    mesh_node_t *nb = mesh_node_get(B), self = { .id = A }, bc = { .id = MESH_BROADCAST }, zero = { .id = 0 };
    CHECK(!nb->has_key && mesh_mt.can_dm(nb) && !mesh_mt.can_dm(&self) && !mesh_mt.can_dm(&bc) && !mesh_mt.can_dm(&zero) && !mesh_mt.can_dm(NULL));

    /* before any node info: no key, so the DM goes channel-encrypted on the primary, addressed to B, want_ack */
    id = send_from(0, B, 0, "no key yet");
    sim_run(100);
    e = find_id(0, A, id);
    CHECK(id && e && rd32(e->pkt) == B && e->pkt[13] == 0x08 && (e->pkt[12] & 8) && e->len == 16 + 16);
    if (e) { n = ev_plain(e, p); CHECK(n == 16 && !memcmp(p, "\x08\x01\x12\x0ano key yet\x48\x00", 16)); dump("Data", p, n); }
    sim_run(12000);
    /* B takes it as a direct message and acknowledges on the same channel; the ACK of a text DM wants an ACK,
     * which A gives with no hops */
    CHECK(I(1)->nmsg == 1 && !strcmp(I(1)->msgs[0].text, "no key yet") && (I(1)->msgs[0].flags & MSG_DM) && I(1)->msgs[0].from == A && I(1)->msgs[0].to == B);
    e = find_ev(1, B, A, 0);
    CHECK(e && e->pkt[13] == 0x08 && (e->pkt[12] & 8) && ev_plain(e, p) == 13 && p[1] == 5 && p[5] == 0 && rd32(p + 7) == id);
    CHECK(sim_acked(0, id) == 1 && sim_count_tx(0, A, id) == 1);
    e = find_ev(0, A, B, 1);
    CHECK(e && (e->pkt[12] & 0x0F) == 0 && ev_plain(e, p) == 13 && p[1] == 5 && p[5] == 0);
    CHECK(find_ev(0, A, B, 2) == NULL && find_ev(1, B, A, 1) == NULL);   /* and that is all */

    /* nobody answers (and nobody relays): three transmissions, then it is reported failed */
    sim_link(0, 1, false);
    sim_select(0); mesh_node_get(0x99aabbcc);
    id = send_from(0, 0x99aabbcc, 0, "anyone?");
    sim_run(28000);
    CHECK(id && sim_count_tx(0, A, id) == 3 && sim_acked(0, id) == 0);

    /* a current stock node refuses such a DM with a NO_CHANNEL NAK: reported failed at once */
    id = send_from(0, 0x99aabbcc, 0, "stock");
    sim_run(1000);
    d[0] = 0x18; d[1] = 6;
    n = mk_data(p, 5, d, 2, false, id);
    n = mk_pkt(pk, A, 0x99aabbcc, 0x5001, 3 | 3 << 5, 0x08, p, n, defaultpsk, 16);
    sim_select(0); mesh_mt.rx(pk, n, -80, 4);
    sim_run(20000);
    CHECK(sim_acked(0, id) == 0 && sim_count_tx(0, A, id) == 1);
    sim_link(0, 1, true);

    /* a node known on a secondary channel gets the DM there */
    set_chan(0, 1, "side", side, 16); set_chan(1, 1, "side", side, 16);
    sim_select(0); nb = mesh_node_find(B);
    nb->proto[1] = 1;
    int msgs0 = I(1)->nmsg;
    id = send_from(0, B, 0, "side dm");
    sim_run(12000);
    e = find_id(0, A, id);
    sim_select(0);
    CHECK(e && e->pkt[13] == (uint8_t)mt_test_chan_hash(1) && e->pkt[13] != 0x08 && sim_acked(0, id) == 1);
    CHECK(I(1)->nmsg == msgs0 + 1 && I(1)->msgs[msgs0].chan == 1 && (I(1)->msgs[msgs0].flags & MSG_DM));
    nb->proto[1] = 0;

    /* once the node info went round (the first broadcasts fell in the time without a link), the key is known
     * and DMs are PKI again (hash 0, 12 bytes longer) */
    sim_run(60000);
    sim_select(0); mesh_mt.announce();
    sim_select(1); mesh_mt.announce();
    sim_run(20000);
    nb = sim_find(0, B);
    CHECK(nb && nb->has_key && sim_find(1, A) && sim_find(1, A)->has_key);
    msgs0 = I(1)->nmsg;
    id = send_from(0, B, 0, "now with pki");
    sim_run(12000);
    e = find_id(0, A, id);
    CHECK(id && e && e->pkt[13] == 0 && e->len == 16 + 18 + 12 && sim_acked(0, id) == 1);
    CHECK(I(1)->nmsg == msgs0 + 1 && !strcmp(I(1)->msgs[msgs0].text, "now with pki"));

    /* B knows A's key, but a channel-encrypted DM from A is still accepted (A may not have ours) */
    n = mk_data(d, 1, (const uint8_t *)"fallback", 8, false, 0);
    n = mk_pkt(pk, B, A, 0x5002, 3 | 8 | 3 << 5, 0x08, d, n, defaultpsk, 16);
    sim_select(1); mesh_mt.rx(pk, n, -80, 4);
    sim_run(3000);
    CHECK(I(1)->nmsg == msgs0 + 2 && !strcmp(I(1)->msgs[msgs0 + 1].text, "fallback") && (I(1)->msgs[msgs0 + 1].flags & MSG_DM));
    e = NULL;
    for (int k = 0; k < sim_nev; k++) if (sim_ev[k].src == 1 && rd32(sim_ev[k].pkt) == A && ev_plain(&sim_ev[k], p) == 13 && rd32(p + 7) == 0x5002) e = &sim_ev[k];
    CHECK(e && ev_plain(e, p) == 13 && p[1] == 5 && p[5] == 0 && (e->pkt[12] & 8));   /* ACKed, and the ACK wants an ACK */
}
