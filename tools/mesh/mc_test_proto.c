/* BlackDeck - MeshCore host tests, part of tools/mesh/mc_test.c (included there,
 * not compiled on its own): what goes on the wire. Known answers for
 * the packet format and the crypto envelope, radio presets, and the exchange of
 * adverts (signatures, timestamps, replays).
 */

/* ------------------------------------------------------ known answers */
static void test_known(void)
{
    uint8_t buf[256], out[256], sec[32], h;
    hal_lora_cfg_t rc;
    sim_reset();
    dev_init(A, "Alice", 0x11, 1800000000u);

    /* header byte = ver<<6 | type<<2 | route (docs/packet_format.md) */
    CHECK((PT_ADVERT << 2 | RT_FLOOD) == 0x11);
    CHECK((PT_GRP_TXT << 2 | RT_FLOOD) == 0x15);
    CHECK((PT_TXT << 2 | RT_DIRECT) == 0x0A);
    CHECK((PT_PATH << 2 | RT_FLOOD) == 0x21);
    CHECK((PT_ACK << 2 | RT_DIRECT) == 0x0E);
    /* path_len examples of docs/packet_format.md */
    CHECK(mc_path_bytes(0x00) == 0 && mc_path_bytes(0x05) == 5 && mc_path_bytes(0x45) == 10 &&
          mc_path_bytes(0x8A) == 30);
    CHECK(mc_path_len_ok(0x40 | 32) && !mc_path_len_ok(0x40 | 33) && !mc_path_len_ok(0xC1) &&
          !mc_path_len_ok(0x80 | 22));

    /* Public channel: key from base64 izOH6cXN6mrJ5e26oRXNcg==, hash byte 0x11 */
    use(A);
    CHECK(mc_chan_secret(0, sec, &h) && h == 0x11);
    CHECK(!memcmp(sec, mc_public_key, 16) && mc_all_zero(sec + 16, 16));
    CHECK(!strcmp(mesh_mc.chan_name(0), "Public") && mesh_mc.chan_count() == 1);
    CHECK(!mc_chan_secret(1, sec, &h)); /* empty slot never matches */

    /* encrypt-then-MAC */
    uint8_t key[32];
    for (int i = 0; i < 32; i++)
        key[i] = (uint8_t)(i * 7 + 1);
    for (int n = 1; n <= 165; n += 13) {
        for (int i = 0; i < n; i++)
            buf[i] = (uint8_t)(i ^ n);
        int e = mc_encrypt(key, out, buf, n);
        uint8_t back[200];
        CHECK(e == 2 + (n + 15) / 16 * 16);
        int d = mc_decrypt(key, back, out, e);
        CHECK(d == e - 2 && !memcmp(back, buf, (size_t)n) && mc_all_zero(back + n, (size_t)(d - n)));
        out[5] ^= 1;
        CHECK(mc_decrypt(key, back, out, e) == 0); /* tampered ciphertext */
        out[5] ^= 1;
        out[0] ^= 0x80;
        CHECK(mc_decrypt(key, back, out, e) == 0); /* tampered MAC */
        out[0] ^= 0x80;
        key[20] ^= 1;
        CHECK(mc_decrypt(key, back, out, e) == 0); /* MAC key is all 32 bytes */
        key[20] ^= 1;
        CHECK(mc_decrypt(key, back, out, e - 1) == 0 && mc_decrypt(key, back, out, 2) == 0);
    }

    /* a real advert captured on air (sample from the meshcore-decoder README) */
    static const char adv_hex[] = "11007E7662676F7F0850A8A355BAAFBFC1EB7B4174C340442D7D7161C9474A2C94006CE7CF"
                                  "682E58408DD8FCC51906ECA98EBF94A037"
                                  "886BDADE7ECD09FD92B839491DF3809C9454F5286D1D3370AC31A34593D569E9A042A3B41F"
                                  "D331DFFB7E18599CE1E60992A076D50238"
                                  "C5B8F85757375354522F50756765744D65736820436F75676172";
    int n = unhex(adv_hex, buf);
    CHECK(n == 134);
    memcpy(out, buf + 2, 36);
    memcpy(out + 36, buf + 2 + 100, (size_t)(n - 102));
    CHECK(bd_ed25519_verify(buf + 2 + 36, out, (size_t)(36 + n - 102),
                            buf + 2)); /* sig over pub || ts || appdata */
    use(A);
    mesh_mc.rx(buf, n, -90, 5);
    mesh_node_t *nd = mesh_node_find(0x7E766267);
    CHECK(nd && nd->has_key && !memcmp(nd->key, buf + 2, 32));
    CHECK(nd && !strcmp(nd->name, "WW7STR/PugetMesh Cougar") && nd->kind == NODE_REPEATER);
    CHECK(nd && nd->has_pos && nd->lat_e7 == 475439680 && nd->lon_e7 == -1221086160);
    CHECK(nd && nd->proto[0] == 0x68CFE76C && !strcmp(nd->tag, "7E76"));
    if (nd)
        printf("  real advert: \"%s\" kind=%d lat=%.5f lon=%.5f ts=%u\n", nd->name, nd->kind,
               nd->lat_e7 / 1e7, nd->lon_e7 / 1e7, (unsigned)nd->proto[0]);
    /* same advert with one name byte changed: forged */
    buf[n - 1] ^= 1;
    memset(mc_state.seen, 0, sizeof mc_state.seen);
    if (nd)
        nd->proto[0] = 0;
    mesh_mc.rx(buf, n, -90, 5);
    CHECK(nd && !strcmp(nd->name, "WW7STR/PugetMesh Cougar") && nd->proto[0] == 0);

    /* a real Public channel message (same source) */
    n = unhex("150011C3C1354D619BAE9590E4D177DB7EEAF982F5BDCF78005D75157D9535FA90178F785D", buf);
    stub_dev[A].n_msgs = 0;
    mesh_mc.rx(buf, n, -90, 5);
    mesh_msg_t *m = last_msg(A);
    CHECK(m && m->to == MESH_BROADCAST && m->chan == 0 && !(m->flags & MSG_DM) && m->sender[0] && m->text[0]);
    if (m)
        printf("  real channel message: sender=\"%s\" text=\"%s\" ts=%u\n", m->sender, m->text,
               (unsigned)m->id);
    mesh_mc.rx(buf, n, -90, 5); /* duplicate */
    CHECK(stub_dev[A].n_msgs == 1);
    buf[10] ^= 4; /* tampered */
    mesh_mc.rx(buf, n, -90, 5);
    CHECK(stub_dev[A].n_msgs == 1);

    /* ECDH against the "known good test client keypair" of src/Identity.cpp */
    static const char tprv[] = "7065e18fd9fabb70c1ed90dca19907de698c88b709ea146eafd93d9b830c7b60c4681193c79bb"
                               "c39945ba8064104bb618f8fd7a84a0af6f57033d6e8ddcd6471";
    static const char tpub[] = "1ec77175b0918ed206f9ae04ec136d6d5d4315bb26305427f645b492e9350c10";
    uint8_t tp[64], tu[32], s1[32], s2[32];
    unhex(tprv, tp);
    unhex(tpub, tu);
    bd_ed25519_key_exchange(s1, tu, mesh_self.ed_prv);
    bd_ed25519_key_exchange(s2, mesh_self.ed_pub, tp);
    CHECK(!memcmp(s1, s2, 32) && !mc_all_zero(s1, 32));

    /* radio settings */
    use(A);
    mcfg.power_dbm = 22;
    CHECK(mesh_mc.radio(&rc) && rc.freq_hz == 869618000 && rc.bw_hz == 62500 && rc.sf == 8 && rc.cr == 8);
    CHECK(rc.sync == 0x12 && rc.preamble == 32 && rc.power_dbm == 14);
    mcfg.region = 0;
    CHECK(!mesh_mc.radio(&rc));
    mcfg.region = 3;
    CHECK(mesh_mc.radio(&rc) && rc.freq_hz == 910525000 && rc.sf == 7 && rc.cr == 5 && rc.power_dbm == 22);
    mcfg.power_dbm = 30;
    CHECK(mesh_mc.radio(&rc) && rc.power_dbm == 22);
    mcfg.power_dbm = -20;
    CHECK(mesh_mc.radio(&rc) && rc.power_dbm == -9);
    mcfg.region = 2;
    CHECK(mesh_mc.radio(&rc) && rc.freq_hz == 433650000);
    mcfg.region = 4;
    CHECK(mesh_mc.radio(&rc) && rc.freq_hz == 915800000 && rc.bw_hz == 250000 && rc.sf == 10 &&
          rc.preamble == 16);
    mcfg.region = 5;
    CHECK(mesh_mc.radio(&rc) && rc.freq_hz == 869618000);
    mcfg.region = 1;
    mc_preset_apply(4);
    CHECK(!mesh_mc.radio(&rc)); /* US frequency in the EU band */
    mc_preset_apply(1);
    CHECK(mesh_mc.radio(&rc) && rc.freq_hz == 869525000 && rc.sf == 11 && rc.preamble == 16);
    mcfg.mc_freq_hz = 869990000;
    CHECK(!mesh_mc.radio(&rc)); /* channel edge outside the band */
    mcfg.mc_freq_hz = 869525000;
    mcfg.mc_sf = 13;
    CHECK(!mesh_mc.radio(&rc));
    mcfg.mc_freq_hz = 0;
    CHECK(mc_preset_count() > 10 && !strcmp(mc_preset_name(0), "EU/UK (Narrow)") && !mc_preset_name(-1)[0] &&
          !mc_preset_name(999)[0]);
}

/* ------------------------------------------------------------- adverts */
static void test_adverts(void)
{
    sim_reset();
    dev_init(A, "Alice", 0x11, 1800000000u);
    dev_init(B, "Bob", 0x22, 0); /* no clock */
    dev_init(C, "Carol", 0x33, 0);
    stub_dev[A].has_pos = true;
    stub_dev[A].lat = 455000000;
    stub_dev[A].lon = -93000000;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            link_up[i][j] = i != j;

    use(B);
    mesh_mc.announce(); /* before hearing anybody: counter starts at the floor */
    run(100);
    air_t *b0 = air_last(B, 0x11);
    CHECK(b0 && b0->pkt[1] == 0x00 && mc_rd32le(b0->pkt + 2 + 32) >= MC_TS_FLOOR &&
          mc_rd32le(b0->pkt + 2 + 32) <= MC_TS_FLOOR + stub_ms / 1000 + 1);
    uint32_t b_ts0 = b0 ? mc_rd32le(b0->pkt + 2 + 32) : 0;

    run(15000); /* everybody sends the start-up advert */
    CHECK(air_count(A, 0x11) == 1 && air_count(C, 0x11) == 1);
    mesh_node_t *n = node_of(B, A);
    CHECK(n && n->has_key && !strcmp(n->name, "Alice") && n->kind == NODE_CHAT && n->hops == 0);
    CHECK(n && n->has_pos && n->lat_e7 == 455000000 && n->lon_e7 == -93000000 && n->rssi == -80 &&
          n->snr == 7);
    CHECK(n && mesh_mc.can_dm(n) && !mesh_mc.can_dm(NULL));
    n = node_of(A, B);
    CHECK(n && !strcmp(n->name, "Bob") && !n->has_pos);
    n = node_of(C, A);
    CHECK(n && !strcmp(n->name, "Alice"));
    n = node_of(A, C);
    CHECK(n && !strcmp(n->name, "Carol"));
    static air_t a0copy;
    air_t *a0 = air_last(A, 0x11);
    if (a0) {
        a0copy = *a0;
        a0 = &a0copy;
    }
    uint32_t a_ts = a0 ? mc_rd32le(a0->pkt + 2 + 32) : 0;
    CHECK(a_ts >= 1800000000u && a_ts < 1800000100u);
    CHECK(a0 && a0->len == 2 + 100 + 1 + 8 + 5 && a0->pkt[2 + 100] == (0x80 | 0x10 | 1));

    /* B has no clock: its next advert is stamped after the newest time heard, and after its previous one */
    use(B);
    mesh_mc.announce();
    run(100);
    air_t *b1 = air_last(B, 0x11);
    uint32_t b_ts1 = b1 ? mc_rd32le(b1->pkt + 2 + 32) : 0;
    CHECK(b_ts1 > b_ts0 && b_ts1 >= a_ts);
    n = node_of(A, B);
    CHECK(n && n->proto[0] == b_ts1);
    n_air = 0;
    use(B);
    mesh_mc.announce();
    mesh_mc.announce();
    run(100);
    CHECK(n_air == 2 && mc_rd32le(air[0].pkt + 2 + 32) > b_ts1 &&
          mc_rd32le(air[1].pkt + 2 + 32) >
              mc_rd32le(air[0].pkt + 2 + 32)); /* strictly increasing even within one second */
    uint32_t b_ts3 = n_air == 2 ? mc_rd32le(air[1].pkt + 2 + 32) : 0;
    use(B);
    mesh_mc.start();
    mesh_mc.announce();
    run(100); /* restart keeps the counter */
    air_t *b2 = air_last(B, 0x11);
    CHECK(b2 && mc_rd32le(b2->pkt + 2 + 32) > b_ts3);
    n = node_of(A, B);
    CHECK(n && b2 && n->proto[0] == mc_rd32le(b2->pkt + 2 + 32)); /* ... so the peer accepts it */

    /* replay of an old advert is ignored, a forged one too */
    n = node_of(B, A);
    use(B);
    if (n && a0) {
        memset(mc_state.seen, 0, sizeof mc_state.seen);
        strcpy(n->name, "changed");
        mesh_mc.rx(a0->pkt, a0->len, -70, 9);
        CHECK(!strcmp(n->name, "changed")); /* timestamp not newer */
        air_t f = *a0;
        memset(mc_state.seen, 0, sizeof mc_state.seen);
        n->proto[0] = 0;
        f.pkt[2 + 36 + 10] ^= 0x40; /* signature */
        mesh_mc.rx(f.pkt, f.len, -70, 9);
        CHECK(!strcmp(n->name, "changed"));
        f = *a0;
        f.pkt[2 + 33] ^= 1; /* timestamp */
        mesh_mc.rx(f.pkt, f.len, -70, 9);
        CHECK(!strcmp(n->name, "changed"));
        mesh_mc.rx(a0->pkt, a0->len - 1, -70, 9); /* name shortened */
        CHECK(!strcmp(n->name, "changed"));
        mesh_mc.rx(a0->pkt, a0->len, -70, 9); /* the genuine one is accepted again */
        CHECK(!strcmp(n->name, "Alice"));
    }
    /* our own advert coming back is not a contact */
    use(A);
    if (a0) {
        memset(mc_state.seen, 0, sizeof mc_state.seen);
        mesh_mc.rx(a0->pkt, a0->len, -70, 9);
    }
    CHECK(!mesh_node_find(node_id(A)));

    /* periodic advert: nothing for hours, then one */
    n_air = 0;
    sim_step = 1000;
    run(3600u * 1000u);
    CHECK(air_count(A, 0x11) == 0);
    run(11u * 3600u * 1000u + 60000u);
    CHECK(air_count(A, 0x11) == 1 && air_count(C, 0x11) == 1);
    sim_step = 20;
}
