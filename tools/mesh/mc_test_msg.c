/* BlackDeck - MeshCore host tests, part of tools/mesh/mc_test.c (included there,
 * not compiled on its own): conversations. Channel and direct messages
 * between simulated devices, with and without a repeater in between: ACKs, path
 * discovery, retries and give-up.
 */

/* ------------------------------------------- channel + direct messages */
static void setup_abc(bool via_repeater)
{
    sim_reset();
    dev_init(A, "Alice", 0x11, 1800000000u);
    dev_init(B, "Bob", 0x22, 0);
    dev_init(C, "Carol", 0x33, 1800000000u);
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            link_up[i][j] = i != j && !via_repeater;
    rep_on = via_repeater;
    run(15000);
}

/* Channel and direct messages between devices in direct radio range. */
static void test_messages(void)
{
    setup_abc(false);
    CHECK(node_of(A, B) && node_of(B, A) && node_of(C, A) && node_of(C, B));

    /* channel message on Public */
    use(A);
    uint32_t id = mesh_mc.send(MESH_BROADCAST, 0, "hello mesh");
    CHECK(id != 0);
    run(500);
    mesh_msg_t *m = last_msg(B);
    CHECK(m && m->to == MESH_BROADCAST && m->chan == 0 && !strcmp(m->sender, "Alice") &&
          !strcmp(m->text, "hello mesh") && m->from == 0);
    CHECK(last_msg(C) && !strcmp(last_msg(C)->text, "hello mesh") && stub_dev[A].n_msgs == 0);
    air_t *g = air_last(A, 0x15);
    CHECK(g && g->pkt[1] == 0 && g->pkt[2] == 0x11 &&
          g->len == 2 + 1 + 2 + 32); /* 4+1+"Alice: hello mesh" = 22 -> 32 */

    /* private channel 1: B has the key, C has another key under the same name */
    use(A);
    mcfg.mc_nchan = 2;
    strcpy(mcfg.mc_chan[1].name, "team");
    memset(mcfg.mc_chan[1].key, 0x5A, 16);
    use(B);
    mcfg.mc_nchan = 2;
    strcpy(mcfg.mc_chan[1].name, "team");
    memset(mcfg.mc_chan[1].key, 0x5A, 16);
    use(C);
    mcfg.mc_nchan = 2;
    strcpy(mcfg.mc_chan[1].name, "team");
    memset(mcfg.mc_chan[1].key, 0x5B, 16);
    use(A);
    CHECK(mesh_mc.chan_count() == 2 && !strcmp(mesh_mc.chan_name(1), "team") && !mesh_mc.chan_name(2)[0]);
    int cb = stub_dev[B].n_msgs, cc = stub_dev[C].n_msgs;
    CHECK(mesh_mc.send(MESH_BROADCAST, 1, "secret: plan") != 0);
    CHECK(mesh_mc.send(MESH_BROADCAST, 2, "x") == 0 && mesh_mc.send(MESH_BROADCAST, -1, "x") == 0);
    run(500);
    m = last_msg(B);
    CHECK(stub_dev[B].n_msgs == cb + 1 && m && m->chan == 1 && !strcmp(m->sender, "Alice") &&
          !strcmp(m->text, "secret: plan"));
    CHECK(stub_dev[C].n_msgs == cc);
    /* tampered channel packet */
    g = air_last(A, 0x15);
    if (g) {
        air_t f = *g;
        f.pkt[8] ^= 1;
        use(B);
        mesh_mc.rx(f.pkt, f.len, -80, 7);
        f = *g;
        f.pkt[3] ^= 1;
        mesh_mc.rx(f.pkt, f.len, -80, 7);
    }
    CHECK(stub_dev[B].n_msgs == cb + 1);
    /* long text is cut to the stock limit (name + ": " + text <= 160 bytes) on a character boundary */
    char big[260];
    memset(big, 'x', sizeof big);
    memcpy(big + 152, "\xC3\xA9", 2);
    big[259] = 0;
    use(A);
    CHECK(mesh_mc.send(MESH_BROADCAST, 0, big) != 0);
    run(500);
    m = last_msg(B);
    CHECK(m && strlen(m->text) == 152 && m->text[151] == 'x');
    g = air_last(A, 0x15);
    CHECK(g && g->len == 2 + 1 + 2 + 176);

    /* ---- direct message, first contact: flood, ACK comes back inside a PATH packet ---- */
    n_air = 0;
    use(A);
    CHECK(mesh_mc.send(0x12345678, 0, "nobody") == 0); /* unknown node */
    id = mesh_mc.send(node_id(B), 0, "hi Bob");
    CHECK(id != 0);
    int cb0 = stub_dev[B].n_msgs;
    cc = stub_dev[C].n_msgs;
    run(3000);
    m = last_msg(B);
    CHECK(stub_dev[B].n_msgs == cb0 + 1 && m && (m->flags & MSG_DM) && m->from == node_id(A) &&
          m->to == node_id(B) && !strcmp(m->text, "hi Bob"));
    CHECK(stub_dev[C].n_msgs == cc); /* not for Carol */
    CHECK(acks_for(A, id, true) == 1 && acks_for(A, id, false) == 0);
    CHECK(air_count(A, 0x09) == 1); /* TXT flood, one attempt */
    CHECK(air_count(B, 0x21) == 1 &&
          air_count(B, 0x0D) == 0); /* PATH flood carrying the ACK, no discrete ACK */
    CHECK(air_count(A, 0x22) == 1); /* reciprocal PATH, direct */
    air_t *t = air_last(A, 0x09);
    CHECK(t && t->pkt[1] == 0 && t->pkt[2] == stub_dev[B].self.ed_pub[0] &&
          t->pkt[3] == stub_dev[A].self.ed_pub[0] && t->len == 2 + 2 + 2 + 16);
    use(A);
    mc_peer_t *pa = mc_peer_find(stub_dev[B].self.ed_pub);
    CHECK(pa && pa->path_len == 0);
    use(B);
    mc_peer_t *pb = mc_peer_find(stub_dev[A].self.ed_pub);
    CHECK(pb && pb->path_len == 0);

    /* ---- second message: direct (zero hop here), answered by a discrete direct ACK ---- */
    n_air = 0;
    use(A);
    id = mesh_mc.send(node_id(B), 0, "direct now");
    run(3000);
    m = last_msg(B);
    CHECK(m && !strcmp(m->text, "direct now") && acks_for(A, id, true) == 1);
    CHECK(air_count(A, 0x0A) == 1 && air_count(A, 0x09) == 0 && air_count(B, 0x0E) == 1 &&
          air_count(B, 0x21) == 0);
    t = air_last(B, 0x0E);
    CHECK(t && t->len == 2 + 6 &&
          mc_rd32le(t->pkt + 2) == id); /* ack = SHA256(ts|flags|text|sender pub)[0..4] */
    /* and the other way round */
    use(B);
    id = mesh_mc.send(node_id(A), 0, "hello Alice");
    run(3000);
    m = last_msg(A);
    CHECK(m && (m->flags & MSG_DM) && m->from == node_id(B) && !strcmp(m->text, "hello Alice") &&
          acks_for(B, id, true) == 1);

    /* ---- tampered / replayed / misaddressed ---- */
    t = air_last(B, 0x0A);
    int ca = stub_dev[A].n_msgs;
    if (t) {
        air_t f = *t;
        use(A);
        memset(mc_state.seen, 0, sizeof mc_state.seen);
        f.pkt[9] ^= 1;
        mesh_mc.rx(f.pkt, f.len, -80, 7); /* ciphertext */
        f = *t;
        f.pkt[4] ^= 1;
        mesh_mc.rx(f.pkt, f.len, -80, 7); /* MAC */
        f = *t;
        f.pkt[3] ^= 1;
        mesh_mc.rx(f.pkt, f.len, -80, 7); /* source hash */
        CHECK(stub_dev[A].n_msgs == ca);
        mesh_mc.rx(t->pkt, t->len, -80, 7); /* exact replay after the packet table forgot it */
        CHECK(stub_dev[A].n_msgs == ca);    /* same sender/time/text: shown once */
        use(C);
        cc = stub_dev[C].n_msgs;
        f = *t;
        f.pkt[2] = stub_dev[C].self.ed_pub[0];
        mesh_mc.rx(f.pkt, f.len, -80, 7); /* re-addressed to Carol: wrong secret */
        CHECK(stub_dev[C].n_msgs == cc);
    }
    /* a stranger (key not known to the recipient) cannot message */
    dev_init(D, "Dave", 0x44, 1800000000u);
    use(D);
    mesh_node_t *nb = mesh_node_get(node_id(B));
    memcpy(nb->key, stub_dev[B].self.ed_pub, 32);
    nb->has_key = 1;
    link_up[D][B] = link_up[B][D] = true;
    cb = stub_dev[B].n_msgs;
    id = mesh_mc.send(node_id(B), 0, "who am I");
    run(200);
    CHECK(id != 0 && stub_dev[B].n_msgs == cb);
    run(60000);
    CHECK(acks_for(D, id, false) == 1 && acks_for(D, id, true) == 0);
    use(A);
    stub_dev[D].self.name = NULL; /* remove Dave */
}

/* Devices that only reach each other through the repeater: paths are learned and used. */
static void test_repeater(void)
{
    setup_abc(true); /* A, B, C only hear the repeater */
    mesh_node_t *n = node_of(A, B);
    CHECK(n && n->hops == 1 && !strcmp(n->name, "Bob"));
    use(A);
    uint32_t id = mesh_mc.send(MESH_BROADCAST, 0, "via repeater");
    run(1000);
    CHECK(last_msg(B) && !strcmp(last_msg(B)->text, "via repeater"));
    CHECK(acks_for(A, id, true) == 1); /* heard our own channel message repeated */
    CHECK(stub_dev[A].n_msgs == 0);    /* ... and did not show it to ourselves */

    n_air = 0;
    use(A);
    id = mesh_mc.send(node_id(B), 0, "flood first");
    run(4000);
    CHECK(last_msg(B) && !strcmp(last_msg(B)->text, "flood first") && acks_for(A, id, true) == 1);
    use(A);
    mc_peer_t *pa = mc_peer_find(stub_dev[B].self.ed_pub);
    CHECK(pa && pa->path_len == 1 && pa->path[0] == 0xAB);
    use(B);
    mc_peer_t *pb = mc_peer_find(stub_dev[A].self.ed_pub);
    CHECK(pb && pb->path_len == 1 && pb->path[0] == 0xAB);
    air_t *t = air_last(A, 0x22); /* reciprocal path goes out direct through the repeater */
    CHECK(t && t->pkt[1] == 1 && t->pkt[2] == 0xAB);

    n_air = 0;
    use(A);
    id = mesh_mc.send(node_id(B), 0, "routed");
    run(4000);
    CHECK(last_msg(B) && !strcmp(last_msg(B)->text, "routed") && acks_for(A, id, true) == 1);
    t = air_last(A, 0x0A);
    CHECK(t && t->pkt[1] == 1 && t->pkt[2] == 0xAB && air_count(A, 0x09) == 0);
    t = air_last(B, 0x0E);
    CHECK(t && t->pkt[1] == 1 && t->pkt[2] == 0xAB && air_count(B, 0x21) == 0);
    n = node_of(B, A);
    CHECK(n && n->hops == 1);

    /* we never repeat: nothing on air from C during all of this except its own advert */
    CHECK(air_count(C, -1) == 0);

    /* 3-byte path hashes (preset "USA - Southern California") */
    use(A);
    mcfg.region = 3;
    mc_preset_apply(6);
    mesh_mc.start();
    use(B);
    mcfg.region = 3;
    mc_preset_apply(6);
    mesh_mc.start();
    n_air = 0;
    run(15000);
    t = air_last(A, 0x11);
    CHECK(t && t->pkt[1] == 0x80);
    n = node_of(B, A);
    CHECK(n && n->hops == 1);
    use(A);
    id = mesh_mc.send(node_id(B), 0, "three byte hashes");
    run(4000);
    CHECK(last_msg(B) && !strcmp(last_msg(B)->text, "three byte hashes") && acks_for(A, id, true) == 1);
    use(A);
    pa = mc_peer_find(stub_dev[B].self.ed_pub);
    CHECK(pa && pa->path_len == 0x81 && !memcmp(pa->path, rep_hash, 3));
    use(A);
    id = mesh_mc.send(node_id(B), 0, "routed 3");
    run(4000);
    CHECK(last_msg(B) && !strcmp(last_msg(B)->text, "routed 3") && acks_for(A, id, true) == 1);
    t = air_last(A, 0x0A);
    CHECK(t && t->pkt[1] == 0x81 && !memcmp(t->pkt + 2, rep_hash, 3));
}

/* Lost packets: retries, the final flood attempt, giving up, and a full pending table. */
static void test_retries(void)
{
    /* no route known, nobody answers: MC_ATTEMPTS floods, then failure */
    setup_abc(false);
    n_air = 0;
    drop_from = -1;
    drop_type = PT_TXT;
    use(A);
    uint32_t id = mesh_mc.send(node_id(B), 0, "lost");
    int cb = stub_dev[B].n_msgs;
    run(30000);
    CHECK(air_count(A, 0x09) == MC_ATTEMPTS && acks_for(A, id, false) == 1 && acks_for(A, id, true) == 0 &&
          stub_dev[B].n_msgs == cb);
    /* attempt number in the flags byte changes the packet: all three differ */
    CHECK(n_air >= 3 && memcmp(air[0].pkt, air[1].pkt, (size_t)air[0].len) &&
          memcmp(air[1].pkt, air[2].pkt, (size_t)air[1].len));

    /* first attempt lost, second gets through */
    n_air = 0;
    drop_limited = true;
    drop_count = 1;
    use(A);
    id = mesh_mc.send(node_id(B), 0, "second try");
    run(30000);
    CHECK(air_count(A, 0x09) == 2 && acks_for(A, id, true) == 1 && acks_for(A, id, false) == 0);
    CHECK(stub_dev[B].n_msgs == cb + 1 && !strcmp(last_msg(B)->text, "second try"));
    drop_limited = false;
    drop_from = -2;

    /* route known: two direct attempts, then the route is dropped and the last attempt floods */
    use(A);
    mc_peer_t *pa = mc_peer_find(stub_dev[B].self.ed_pub);
    CHECK(pa && pa->path_len == 0);
    n_air = 0;
    drop_from = -1;
    drop_type = PT_TXT;
    use(A);
    id = mesh_mc.send(node_id(B), 0, "route broke");
    run(30000);
    CHECK(air_count(A, 0x0A) == 2 && air_count(A, 0x09) == 1 && acks_for(A, id, false) == 1);
    use(A);
    pa = mc_peer_find(stub_dev[B].self.ed_pub);
    CHECK(pa && pa->path_len == MC_PATH_UNKNOWN);
    drop_from = -2;

    /* every ACK lost: the recipient sees three attempts but shows the message once, and ACKs each */
    n_air = 0;
    drop_from = B;
    drop_type = -1;
    cb = stub_dev[B].n_msgs;
    use(A);
    id = mesh_mc.send(node_id(B), 0, "acks lost");
    run(30000);
    CHECK(air_count(A, 0x09) == 3 && air_count(B, 0x21) == 3 && stub_dev[B].n_msgs == cb + 1 &&
          acks_for(A, id, false) == 1);
    drop_from = -2;

    /* first ACK lost, the ACK of the second attempt confirms the message */
    n_air = 0;
    drop_from = B;
    drop_limited = true;
    drop_count = 1;
    use(A);
    id = mesh_mc.send(node_id(B), 0, "late ack");
    run(30000);
    CHECK(acks_for(A, id, true) == 1 && acks_for(A, id, false) == 0);
    drop_limited = false;
    drop_from = -2;

    /* only MC_PENDING messages may wait at once */
    drop_from = -1;
    use(A);
    uint32_t ids[MC_PENDING + 1];
    for (int i = 0; i <= MC_PENDING; i++) {
        char tx[16];
        snprintf(tx, sizeof tx, "m%d", i);
        ids[i] = mesh_mc.send(node_id(B), 0, tx);
    }
    CHECK(ids[0] && ids[MC_PENDING - 1] && ids[MC_PENDING] == 0);
    run(40000);
    for (int i = 0; i < MC_PENDING; i++)
        CHECK(acks_for(A, ids[i], false) == 1);
    drop_from = -2;
}
