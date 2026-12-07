/* BlackDeck - MeshCore host tests, part of tools/mesh/mc_test.c (included there,
 * not compiled on its own): hostile input. Hand-built packets the
 * round trips do not produce, a fuzzer that mutates recorded traffic and one
 * that plays a hostile phone app (the sanitizers do the checking).
 */

/* hand-built packets the round trips do not produce */
static void test_crafted(void)
{
    uint8_t d[200], pl[200], raw[255];
    setup_abc(false);
    use(A);
    mc_peer_t *pa = mc_peer_get(stub_dev[B].self.ed_pub);
    uint8_t sec[32];
    memcpy(sec, pa->secret, 32);

    /* TXT from A to B behind transport codes (scoped flood), 2-byte path hashes, 2 hops, attempt 5 */
    mc_wr32le(d, 1800000500u);
    d[4] = 5 & 3;
    memcpy(d + 5, "scoped\0\x05", 8);
    int n = 0;
    raw[n++] = PT_TXT << 2 | RT_TFLOOD;
    raw[n++] = 0x34;
    raw[n++] = 0x12;
    raw[n++] = 0;
    raw[n++] = 0;
    raw[n++] = 0x42;
    raw[n++] = 1;
    raw[n++] = 2;
    raw[n++] = 3;
    raw[n++] = 4;
    raw[n++] = stub_dev[B].self.ed_pub[0];
    raw[n++] = stub_dev[A].self.ed_pub[0];
    n += mc_encrypt(sec, raw + n, d, 13);
    n_air = 0;
    use(B);
    int cb = stub_dev[B].n_msgs;
    mesh_mc.rx(raw, n, -100, -3);
    CHECK(stub_dev[B].n_msgs == cb + 1 && !strcmp(last_msg(B)->text, "scoped"));
    mesh_node_t *nd = node_of(B, A);
    CHECK(nd && nd->hops == 2 && nd->rssi == -100 && nd->snr == -3);
    link_up[B][A] = false; /* keep the reply for inspection only */
    run(400);
    air_t *t = air_last(B, 0x21); /* PATH return: path as received, ACK with the extended attempt byte */
    CHECK(t != NULL);
    if (t) {
        uint8_t back[200];
        int l = mc_decrypt(sec, back, t->pkt + 4, t->len - 4);
        uint8_t hh[32], hb[64];
        memcpy(hb, d, 11);
        memcpy(hb + 11, stub_dev[A].self.ed_pub, 32);
        bd_sha256(hb, 43, hh);
        CHECK(l == 16 && back[0] == 0x42 && !memcmp(back + 1, "\x01\x02\x03\x04", 4) && back[5] == PT_ACK &&
              !memcmp(back + 6, hh, 4) && back[10] == 5);
    }
    /* direct packet still carrying a path is for a repeater, not for us */
    raw[0] = PT_TXT << 2 | RT_DIRECT;
    raw[1] = 1;
    raw[2] = 0x77;
    raw[3] = stub_dev[B].self.ed_pub[0];
    raw[4] = stub_dev[A].self.ed_pub[0];
    mc_wr32le(d, 1800000600u);
    d[4] = 0;
    memcpy(d + 5, "passing by", 11);
    n = 5 + mc_encrypt(sec, raw + 5, d, 16);
    use(B);
    mesh_mc.rx(raw, n, -80, 7);
    CHECK(stub_dev[B].n_msgs == cb + 1);
    /* payload version 2 is not ours */
    raw[0] = 0x40 | PT_TXT << 2 | RT_FLOOD;
    raw[1] = 0;
    memmove(raw + 2, raw + 3, (size_t)(n - 3));
    mesh_mc.rx(raw, n - 1, -80, 7);
    CHECK(stub_dev[B].n_msgs == cb + 1);
    raw[0] = PT_TXT << 2 | RT_FLOOD; /* same bytes as version 1: accepted */
    mesh_mc.rx(raw, n - 1, -80, 7);
    CHECK(stub_dev[B].n_msgs == cb + 2 && !strcmp(last_msg(B)->text, "passing by"));

    /* signed text (room server post): author prefix shown, ACK hashed with OUR key, 4 bytes */
    mc_wr32le(d, 1800000700u);
    d[4] = TXT_SIGNED << 2;
    memcpy(d + 5, stub_dev[C].self.ed_pub, 4);
    memcpy(d + 9, "room post", 10);
    pl[0] = stub_dev[B].self.ed_pub[0];
    pl[1] = stub_dev[A].self.ed_pub[0];
    n = 2 + mc_encrypt(sec, pl + 2, d, 19);
    raw[0] = PT_TXT << 2 | RT_DIRECT;
    raw[1] = 0;
    memcpy(raw + 2, pl, (size_t)n);
    n_air = 0;
    use(B);
    mesh_mc.rx(raw, n + 2, -80, 7);
    CHECK(stub_dev[B].n_msgs == cb + 3 && !strcmp(last_msg(B)->text, "room post") &&
          !strcmp(last_msg(B)->sender, "Carol"));
    run(400);
    t = air_last(B, 0x0D); /* no route to A stored on B -> flood ACK */
    {
        uint8_t hh[32], hb[64];
        memcpy(hb, d, 18);
        memcpy(hb + 18, stub_dev[B].self.ed_pub, 32);
        bd_sha256(hb, 50, hh);
        CHECK(t && t->len == 2 + 4 && !memcmp(t->pkt + 2, hh, 4));
    }
    /* CLI data is not chat */
    mc_wr32le(d, 1800000800u);
    d[4] = TXT_CLI_DATA << 2;
    memcpy(d + 5, "ok", 3);
    n = 2 + mc_encrypt(sec, pl + 2, d, 8);
    memcpy(raw + 2, pl, (size_t)n);
    use(B);
    mesh_mc.rx(raw, n + 2, -80, 7);
    CHECK(stub_dev[B].n_msgs == cb + 3);

    /* multipart ACK and "early" ACK (still has hops to go) both confirm a pending message */
    link_up[A][B] = false;
    for (int v = 0; v < 2; v++) {
        use(A);
        uint32_t id = mesh_mc.send(node_id(B), 0, v ? "early" : "multi");
        n = 0;
        if (v == 0) {
            raw[n++] = PT_MULTIPART << 2 | RT_DIRECT;
            raw[n++] = 0;
            raw[n++] = 1 << 4 | PT_ACK;
        } else {
            raw[n++] = PT_ACK << 2 | RT_DIRECT;
            raw[n++] = 2;
            raw[n++] = 0x55;
            raw[n++] = 0x66;
        }
        mc_wr32le(raw + n, id);
        n += 4;
        raw[n++] = 0;
        raw[n++] = 0x99;
        mesh_mc.rx(raw, n, -80, 7);
        CHECK(acks_for(A, id, true) == 1);
    }
    /* a node whose key gives an all-zero shared secret (low-order point) is not a peer */
    use(A);
    uint8_t low[32] = { 1 }; /* Edwards identity: y = 1 */
    CHECK(mc_peer_get(low) == NULL);
    mesh_node_t *evil = mesh_node_get(0x01000000);
    memcpy(evil->key, low, 32);
    evil->has_key = 1;
    CHECK(mesh_mc.send(0x01000000, 0, "x") == 0);
}

/* ---------------------------------------------------------------- fuzz */
static void test_fuzz(long total)
{
    uint8_t raw[300], d[200], secAB[32], secPub[32], h;
    long delivered0, n_valid = 0;
    setup_abc(false);
    use(A);
    mesh_mc.send(node_id(B), 0, "seed");
    run(3000);
    use(B);
    memcpy(secAB, mc_peer_get(stub_dev[A].self.ed_pub)->secret, 32);
    mc_chan_secret(0, secPub, &h);
    mcfg.mc_nchan = 4;
    memset(mcfg.mc_chan[1].key, 1, 16);
    strcpy(mcfg.mc_chan[1].name, "one");
    stub_tx_discard = true;
    stub_tx_total = 0;
    delivered0 = stub_dev[B].n_msgs;
    long delivered = 0;
    memset(d, 0, sizeof d);
    use(B);
    uint8_t a0 = stub_dev[A].self.ed_pub[0], b0 = stub_dev[B].self.ed_pub[0];

    for (long it = 0; it < total; it++) {
        uint64_t r = stub_rand();
        int len = 0, mode = (int)(r % 10);
        if (mode == 0) { /* noise */
            len = 1 + (int)((r >> 8) % 255);
            mesh_random(raw, (size_t)len);
        } else if (mode == 1) { /* plausible header, random rest */
            len = 2 + (int)((r >> 8) % 200);
            mesh_random(raw, (size_t)len);
            raw[0] &= 0x3F;
            if ((raw[0] & 3) == RT_FLOOD || (raw[0] & 3) == RT_DIRECT)
                raw[1] = (uint8_t)((r >> 20) % 4 ? 0 : raw[1]);
            if (((r >> 30) & 1) && raw[1] == 0) {
                raw[2] = b0;
                raw[3] = a0;
            }
        } else if (mode <= 5 && n_corpus) { /* mutated real packets */
            air_t *c = &corpus[(r >> 8) % (uint64_t)n_corpus];
            len = c->len;
            memcpy(raw, c->pkt, (size_t)len);
            int k = 1 + (int)((r >> 20) % 4);
            while (k--) {
                uint64_t q = stub_rand();
                switch (q % 5) {
                case 0:
                    raw[(q >> 8) % (uint64_t)len] ^= (uint8_t)(1u << ((q >> 40) & 7));
                    break;
                case 1:
                    raw[(q >> 8) % (uint64_t)len] = (uint8_t)(q >> 40);
                    break;
                case 2:
                    len = 1 + (int)((q >> 8) % (uint64_t)len);
                    break;
                case 3: {
                    int add = (int)((q >> 8) % 40);
                    if (len + add > 255)
                        add = 255 - len;
                    mesh_random(raw + len, (size_t)add);
                    len += add;
                    break;
                }
                default:
                    raw[1] = (uint8_t)(q >> 8);
                    break;
                }
            }
        } else { /* authentic MAC, hostile plaintext */
            int pn = 1 + (int)((r >> 8) % 165);
            mesh_random(d, (size_t)pn);
            int kind = (int)((r >> 20) % 4); /* 0 group, 1 text, 2 path, 3 structured path */
            if (kind == 1 && ((r >> 24) & 1))
                d[4] &= 0x0B; /* plain or signed text more often */
            if (kind == 0 && ((r >> 24) & 3))
                d[4] &= 3;
            if (kind == 3) {
                d[0] = (uint8_t)(((r >> 26) % 3) << 6 | (r >> 28) % 12);
                int pbn = mc_path_bytes(d[0]);
                if (1 + pbn + 5 <= 165) {
                    pn = 1 + pbn + 1 + 4 + (int)((r >> 34) % 3);
                    d[1 + pbn] = PT_ACK;
                }
            }
            len = 0;
            uint8_t route = (uint8_t)((r >> 36) & 3);
            raw[len++] = (uint8_t)((kind == 0 ? PT_GRP_TXT : kind == 1 ? PT_TXT : PT_PATH) << 2 | route);
            if (route == RT_TFLOOD || route == RT_TDIRECT) {
                mesh_random(raw + len, 4);
                len += 4;
            }
            uint8_t plen = (uint8_t)((r >> 40) % 3 ? 0 : (((r >> 42) % 3) << 6 | (r >> 44) % 8));
            raw[len++] = plen;
            mesh_random(raw + len, (size_t)mc_path_bytes(plen));
            len += mc_path_bytes(plen);
            if (kind == 0) {
                raw[len++] = h;
                len += mc_encrypt(secPub, raw + len, d, pn);
            } else {
                raw[len++] = b0;
                raw[len++] = a0;
                len += mc_encrypt(secAB, raw + len, d, pn);
            }
            n_valid++;
        }
        mesh_mc.rx(raw, len, (int)(r >> 50) % 200 - 150, (int)(r >> 58) - 20);
        if (stub_dev[B].n_msgs > delivered0) {
            delivered += stub_dev[B].n_msgs - delivered0;
            stub_dev[B].n_msgs = (int)delivered0;
        }
        stub_dev[B].n_acks = 0;
        for (int i = 0; i < stub_dev[B].n_nodes; i++) { /* names stay terminated strings */
            mesh_node_t *nd = &stub_dev[B].nodes[i];
            if (memchr(nd->name, 0, sizeof nd->name) == NULL || nd->tag[4]) {
                printf("node string not terminated\n");
                abort();
            }
        }
        if (it % 997 == 0) {
            stub_ms += 5000;
            mesh_mc.tick(stub_ms);
            if (it % (997 * 7) == 0)
                mesh_mc.send(node_id(A), 0, "fuzz ping");
            if (it % (997 * 11) == 0)
                mesh_mc.send(MESH_BROADCAST, (int)(r % 5), "fuzz chan");
            if (it % (997 * 13) == 0)
                mesh_mc.announce();
        }
        /* zero-length and NULL are harmless too */
        if (it % 50000 == 0) {
            mesh_mc.rx(raw, 0, 0, 0);
            mesh_mc.rx(raw, 1, 0, 0);
            mesh_mc.rx(NULL, 10, 0, 0);
            mesh_mc.rx(raw, 100000, 0, 0);
        }
    }
    stub_tx_discard = false;
    printf("  fuzz: %ld packets (%ld with a valid MAC), %ld texts delivered, %u transmissions triggered, %d "
           "nodes\n",
           total, n_valid, delivered, (unsigned)stub_tx_total, stub_dev[B].n_nodes);
    for (int i = 0; i < stub_dev[B].n_nodes;
         i++) /* only genuine identities got in: Alice, Carol, Dave (replayed advert) */
        CHECK(!strcmp(stub_dev[B].nodes[i].name, "Alice") || !strcmp(stub_dev[B].nodes[i].name, "Carol") ||
              !strcmp(stub_dev[B].nodes[i].name, "Dave"));
    CHECK(delivered > 0 && stub_tx_total > 0);
    CHECK(node_of(B, A) && !strcmp(node_of(B, A)->name, "Alice"));
}

/* ------------------------------------------------------------ phone fuzz */

/* Random command frames (some well-formed, most not) against a device with
 * a full session going, radio traffic in between, a link that stalls and
 * drops. Every command must be answered; the sanitizers check the rest. */
static void test_comp_fuzz(long total)
{
    setup_abc(false);
    phone_start(A, 3);
    use(A);
    stub_bt_total = 0;
    stub_tx_discard = true;
    stub_bt_discard = true;
    long answered = 0, sent = 0, stalled = 0;
    uint8_t f[STUB_BT_FRAME];
    for (long it = 0; it < total; it++) {
        uint64_t r = stub_rand();
        int len = 1 + (int)((r >> 8) % 60);
        mesh_random(f, sizeof f);
        f[0] = (uint8_t)(r % 5 == 0 ? r >> 16 : 1 + (r >> 16) % 34);  /* mostly existing commands */
        switch ((r >> 24) % 8) {
        case 0:                              /* any length up to more than a frame holds */
            len = 1 + (int)((r >> 32) % STUB_BT_FRAME);
            break;
        case 1:                              /* a text to Bob or Carol, or on a channel */
            f[0] = (r >> 32) & 1 ? MC_CMD_SEND_TXT_MSG : MC_CMD_SEND_CHANNEL_TXT_MSG;
            f[1] = (uint8_t)((r >> 33) % 5 ? 0 : f[1]);
            f[2] = (uint8_t)((r >> 36) % 6);
            memcpy(f + 7, stub_dev[(r >> 40) & 1 ? B : C].self.ed_pub, 6);
            len = 7 + (int)((r >> 42) % 170);
            break;
        case 2:                              /* a contact frame of the right size */
            f[0] = MC_CMD_ADD_UPDATE_CONTACT;
            f[35] = (uint8_t)((r >> 32) % 3 ? 0xFF : f[35]);
            len = MC_COMP_CONTACT_MIN + (int)((r >> 36) % 14);
            break;
        case 3:                              /* a command with a key we know */
            f[0] = (uint8_t)((r >> 32) % 3 == 0 ? MC_CMD_REMOVE_CONTACT
                             : (r >> 32) % 3 == 1 ? MC_CMD_RESET_PATH : MC_CMD_GET_CONTACT_BY_KEY);
            memcpy(f + 1, stub_dev[(r >> 40) & 1 ? B : C].self.ed_pub, 32);
            len = 33;
            break;
        case 4:                              /* channel slots */
            f[0] = (r >> 32) & 1 ? MC_CMD_SET_CHANNEL : MC_CMD_GET_CHANNEL;
            f[1] = (uint8_t)((r >> 33) % 6);
            len = (r >> 36) % 4 ? 50 : len;
            break;
        default:
            break;
        }
        bool stall = (r >> 50) % 16 == 0;
        stub_bt_room = stall ? (int)((r >> 54) % 3) : -1;
        long before = stub_bt_total;
        stub_bt_write(f, len);
        stub_ms += 100;
        mesh_mc.tick(stub_ms);
        sent++;
        if (stall)
            stalled++;
        else if (stub_bt_total > before)
            answered++;
        else if (!stub_bt_nin) {             /* read, link free, and nothing came back */
            printf("command %02X (%d bytes) not answered\n", f[0], len);
            abort();
        }
        if (stall) {                         /* let it catch up */
            stub_bt_room = -1;
            for (int i = 0; i < 40 && (stub_bt_nin || mc_comp.out_n || mc_comp.iter_on); i++) {
                stub_ms += 100;
                mesh_mc.tick(stub_ms);
            }
            if (stub_bt_nin || mc_comp.out_n) {
                printf("link did not recover\n");
                abort();
            }
        }
        if (it % 7 == 0 && n_corpus) {       /* radio traffic while the session runs */
            air_t *c = &corpus[(r >> 20) % (unsigned)n_corpus];
            mesh_mc.rx(c->pkt, c->len, -90, 5);
        }
        if (it % 211 == 0) {                 /* the phone goes away and comes back */
            stub_bt_dev = -1;
            mesh_mc.tick(stub_ms);
            stub_bt_dev = A;
            stub_bt_nin = 0;
            if (it % 422 == 0) {
                uint8_t start[8] = { MC_CMD_APP_START };
                stub_bt_write(start, 8);
            }
        }
        if (it % 5000 == 0) {                /* Bob and Carol come back however the fuzzer left them */
            stub_dev[A].n_nodes = 0;
            memset(mc_state.peers, 0, sizeof mc_state.peers);
            for (int k = B; k <= C; k++) {
                mesh_node_t *nd = mesh_node_get(node_id(k));
                memcpy(nd->key, stub_dev[k].self.ed_pub, 32);
                nd->has_key = 1;
                strcpy(nd->name, k == B ? "Bob" : "Carol");
            }
        }
        /* what the commands may write stays well-formed */
        bool bad = mcfg.mc_nchan < 1 || mcfg.mc_nchan > MESH_CHANS ||
                   !memchr(cfg.devname, 0, sizeof cfg.devname) ||
                   mc_comp.msg_n > MC_COMP_MSGQ || mc_comp.out_n > MC_COMP_OUTQ;
        for (int i = 0; i < MESH_CHANS; i++)
            bad = bad || !memchr(mcfg.mc_chan[i].name, 0, sizeof mcfg.mc_chan[i].name);
        for (int i = 0; i < stub_dev[A].n_nodes; i++) {
            mesh_node_t *nd = &stub_dev[A].nodes[i];
            bad = bad || !memchr(nd->name, 0, sizeof nd->name) || nd->tag[4] || nd->fav > 1 ||
                  nd->kind > NODE_SENSOR;
        }
        for (int i = 0; i < MC_PEERS; i++)
            bad = bad || (mc_state.peers[i].used && mc_state.peers[i].path_len != MC_PATH_UNKNOWN &&
                          !mc_path_len_ok(mc_state.peers[i].path_len));
        if (bad) {
            printf("state corrupted by command %02X (%d bytes)\n", f[0], len);
            abort();
        }
        stub_dev[A].n_msgs = stub_dev[A].n_acks = 0;
    }
    stub_tx_discard = false;
    stub_bt_discard = false;
    stub_bt_room = -1;
    printf("  phone fuzz: %ld commands (%ld on a stalling link), %ld frames back, %u transmissions, "
           "%d nodes\n",
           sent, stalled, stub_bt_total, (unsigned)stub_tx_total, stub_dev[A].n_nodes);
    CHECK(answered + stalled == sent && stub_bt_total > sent);
}
