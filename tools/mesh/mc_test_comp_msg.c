/* BlackDeck - MeshCore host tests, part of tools/mesh/mc_test.c (included there,
 * not compiled on its own): the phone app link, second part. Texts sent by the
 * fake phone of mc_test_comp.c and fetched by it, and the settings it can change.
 */

/* ------------------------------------------------------------- messages */

/* texts sent by the app reach the radio, received ones reach the app and the device */
static void test_comp_messages(void)
{
    setup_abc(false);
    phone_start(A, 3);
    use(A);
    mc_peer_t *pa = mc_peer_get(stub_dev[C].self.ed_pub);
    uint8_t sec[32], d[200];
    memcpy(sec, pa->secret, 32);

    /* received while connected: shown on the device, queued, announced, fetched */
    use(B);
    CHECK(mesh_mc.send(node_id(A), 0, "from Bob") != 0);
    stub_bt_nout = 0;
    run(300);
    mesh_msg_t *m = last_msg(A);
    CHECK(m && !strcmp(m->text, "from Bob") && m->from == node_id(B));
    CHECK(phone_count(MC_PUSH_MSG_WAITING) == 1 && stub_bt_out[0].len == 1 && comp_of(A)->msg_n == 1);
    run(1500);
    use(C);
    CHECK(mesh_mc.send(MESH_BROADCAST, 0, "hello all") != 0);
    run(500);
    CHECK(last_msg(A) && !strcmp(last_msg(A)->text, "hello all") && comp_of(A)->msg_n == 2);
    phone_cmd1(MC_CMD_SYNC_NEXT_MESSAGE);
    stub_frame_t *r = phone_got(MC_RESP_CONTACT_MSG_RECV_V3);
    CHECK(stub_bt_nout == 1 && r && r->len == 16 + 8);
    if (r)
        CHECK(r->buf[1] == 7 * 4 && r->buf[2] == 0 && r->buf[3] == 0 &&
              !memcmp(r->buf + 4, stub_dev[B].self.ed_pub, 6) && r->buf[10] == 0 && r->buf[11] == TXT_PLAIN &&
              mc_rd32le(r->buf + 12) == m->id && !memcmp(r->buf + 16, "from Bob", 8));
    phone_cmd1(MC_CMD_SYNC_NEXT_MESSAGE);
    r = phone_got(MC_RESP_CHANNEL_MSG_RECV_V3);
    CHECK(stub_bt_nout == 1 && r && r->len == 11 + 16);
    if (r)
        CHECK(r->buf[1] == 28 && r->buf[4] == 0 && r->buf[5] == 0 && r->buf[6] == TXT_PLAIN &&
              mc_rd32le(r->buf + 7) == last_msg(A)->id && !memcmp(r->buf + 11, "Carol: hello all", 16));
    phone_cmd1(MC_CMD_SYNC_NEXT_MESSAGE);
    CHECK(stub_bt_nout == 1 && stub_bt_out[0].len == 1 && stub_bt_out[0].buf[0] == MC_RESP_NO_MORE_MESSAGES);

    /* a direct text from the app to Carol: SENT, on the air encrypted for her, in the device's
     * chat, delivered, confirmed with the same value. No route to her yet, so it is flooded. */
    n_air = 0;
    int outs0 = stub_dev[A].n_outs;
    phone_send_txt(C, TXT_PLAIN, 0, 1800000123u, "hi from the phone");
    r = phone_got(MC_RESP_SENT);
    CHECK(r && r->len == 10 && r->buf[1] == 1 && stub_dev[A].n_outs == outs0 + 1);
    uint32_t id = r ? mc_rd32le(r->buf + 2) : 0, tmo = r ? mc_rd32le(r->buf + 6) : 0;
    mesh_msg_t *o = &stub_dev[A].outs[stub_dev[A].n_outs - 1];
    CHECK(id != 0 && o->id == id && o->to == node_id(C) && (o->flags & MSG_OUT) && (o->flags & MSG_DM) &&
          !strcmp(o->text, "hi from the phone"));
    CHECK(tmo > 1000 + 3 * 500 && tmo < 60000);
    air_t *t = air_last(A, PT_TXT << 2 | RT_FLOOD);
    CHECK(t && t->pkt[2] == stub_dev[C].self.ed_pub[0] && t->pkt[3] == stub_dev[A].self.ed_pub[0]);
    if (t) {
        int l = mc_decrypt(sec, d, t->pkt + 4, t->len - 4);
        uint8_t hb[64], hh[32];
        CHECK(l == 32 && d[4] == 0 && !memcmp(d + 5, "hi from the phone", 17) && mc_all_zero(d + 22, 10));
        memcpy(hb, d, 22);
        memcpy(hb + 22, stub_dev[A].self.ed_pub, 32);
        bd_sha256(hb, 54, hh);
        CHECK(mc_rd32le(hh) == id); /* the value given to the app is the ACK Carol will send */
    }
    run(1500);
    CHECK(last_msg(C) && !strcmp(last_msg(C)->text, "hi from the phone") && last_msg(C)->from == node_id(A));
    r = phone_got(MC_PUSH_SEND_CONFIRMED);
    CHECK(phone_count(MC_PUSH_SEND_CONFIRMED) == 1 && r && r->len == 9 && mc_rd32le(r->buf + 1) == id &&
          mc_rd32le(r->buf + 5) > 0 && mc_rd32le(r->buf + 5) < 2000 && acks_for(A, id, true) == 1);
    r = phone_got(MC_PUSH_PATH_UPDATED); /* Carol's path return taught us the route */
    CHECK(r && r->len == 33 && !memcmp(r->buf + 1, stub_dev[C].self.ed_pub, 32));

    /* one to Bob goes along the route learned when he wrote (flag 0); a text typed on the device
     * is not confirmed to the app */
    phone_send_txt(B, TXT_PLAIN, 0, 1800000130u, "second");
    r = phone_got(MC_RESP_SENT);
    CHECK(r && r->buf[1] == 0 && air_last(A, PT_TXT << 2 | RT_DIRECT));
    run(1500);
    CHECK(phone_count(MC_PUSH_SEND_CONFIRMED) == 1 && !strcmp(last_msg(B)->text, "second"));
    stub_bt_nout = 0;
    use(A);
    uint32_t own = mesh_mc.send(node_id(B), 0, "typed on the device");
    run(1500);
    CHECK(own && acks_for(A, own, true) == 1 && phone_count(MC_PUSH_SEND_CONFIRMED) == 0);
    phone_cmd_key(MC_CMD_GET_CONTACT_BY_KEY, stub_dev[B].self.ed_pub);
    r = phone_got(MC_RESP_CONTACT);
    CHECK(r && r->buf[35] == 0); /* the contact now has a route: zero hops */

    /* Bob out of reach: the app retries (attempt 1, same timestamp) while we still retry
     * ourselves: same answer, one message in the chat, and no confirmation in the end */
    drop_from = A;
    outs0 = stub_dev[A].n_outs;
    phone_send_txt(B, TXT_PLAIN, 0, 1800000140u, "anyone?");
    r = phone_got(MC_RESP_SENT);
    id = r ? mc_rd32le(r->buf + 2) : 0;
    tmo = r ? mc_rd32le(r->buf + 6) : 0;
    phone_send_txt(B, TXT_PLAIN, 1, 1800000140u, "anyone?");
    r = phone_got(MC_RESP_SENT);
    CHECK(id && r && mc_rd32le(r->buf + 2) == id && mc_rd32le(r->buf + 6) <= tmo &&
          stub_dev[A].n_outs == outs0 + 1);
    stub_bt_nout = 0;
    run(tmo);
    CHECK(acks_for(A, id, false) == 1 && phone_count(MC_PUSH_SEND_CONFIRMED) == 0);
    /* once it has failed, a retry is a new message */
    phone_send_txt(B, TXT_PLAIN, 2, 1800000140u, "anyone?");
    r = phone_got(MC_RESP_SENT);
    CHECK(r && mc_rd32le(r->buf + 2) != id && stub_dev[A].n_outs == outs0 + 2);
    run(20000);
    drop_from = -2;

    /* refused: unknown recipient, command text types, empty text */
    uint8_t f[20] = { MC_CMD_SEND_TXT_MSG, 0, 0, 1, 2, 3, 4, 9, 9, 9, 9, 9, 9, 'x' };
    phone_cmd(f, 14);
    CHECK(phone_err(MC_ERR_NOT_FOUND));
    phone_send_txt(B, TXT_CLI_DATA, 0, 1800000150u, "status");
    CHECK(phone_err(MC_ERR_UNSUPPORTED_CMD));
    memcpy(f + 7, stub_dev[B].self.ed_pub, 6);
    f[13] = 0;
    phone_cmd(f, 14);
    CHECK(phone_err(MC_ERR_ILLEGAL_ARG));

    /* a channel text from the app: OK, on the air under the Public key with our name, in the chat */
    n_air = 0;
    outs0 = stub_dev[A].n_outs;
    uint8_t ch[40] = { MC_CMD_SEND_CHANNEL_TXT_MSG, TXT_PLAIN, 0 };
    mc_wr32le(ch + 3, 1800000160u);
    memcpy(ch + 7, "to everyone", 11);
    phone_cmd(ch, 18);
    CHECK(phone_ok() && stub_dev[A].n_outs == outs0 + 1);
    o = &stub_dev[A].outs[stub_dev[A].n_outs - 1];
    CHECK(o->to == MESH_BROADCAST && o->chan == 0 && !strcmp(o->text, "to everyone"));
    t = air_last(A, PT_GRP_TXT << 2 | RT_FLOOD);
    use(A);
    uint8_t pub[32], hash;
    CHECK(t && mc_chan_secret(0, pub, &hash) && t->pkt[2] == hash);
    if (t) {
        int l = mc_decrypt(pub, d, t->pkt + 3, t->len - 3);
        CHECK(l == 32 && d[4] == 0 && !memcmp(d + 5, "Alice: to everyone", 18) && mc_all_zero(d + 23, 9));
    }
    run(500);
    CHECK(!strcmp(last_msg(B)->text, "to everyone") && !strcmp(last_msg(B)->sender, "Alice") &&
          !strcmp(last_msg(C)->text, "to everyone"));
    ch[2] = 1;
    phone_cmd(ch, 18);
    CHECK(phone_err(MC_ERR_NOT_FOUND));
    ch[2] = 0;
    ch[1] = TXT_SIGNED;
    phone_cmd(ch, 18);
    CHECK(phone_err(MC_ERR_UNSUPPORTED_CMD));
    phone_cmd(ch, 7);
    CHECK(phone_err(MC_ERR_UNSUPPORTED_CMD)); /* (type is checked first) */
    ch[1] = TXT_PLAIN;
    phone_cmd(ch, 7);
    CHECK(phone_err(MC_ERR_ILLEGAL_ARG));
    run(1000);
    while (comp_of(A)->msg_n)
        phone_cmd1(MC_CMD_SYNC_NEXT_MESSAGE);

    /* received while no phone is connected: kept, shown on the device, fetched after reconnecting;
     * an app that asks for protocol 2 gets the old layout; Bob now sends along the route (0xFF) */
    phone_attach(-1);
    use(B);
    CHECK(mesh_mc.send(node_id(A), 0, "while you were away") != 0);
    run(1500);
    CHECK(!strcmp(last_msg(A)->text, "while you were away") && comp_of(A)->msg_n == 1 && stub_bt_nout == 0);
    phone_start(A, 2);
    phone_cmd1(MC_CMD_SYNC_NEXT_MESSAGE);
    r = phone_got(MC_RESP_CONTACT_MSG_RECV);
    CHECK(stub_bt_nout == 1 && r && r->len == 13 + 19 && !memcmp(r->buf + 1, stub_dev[B].self.ed_pub, 6) &&
          r->buf[7] == 0xFF && r->buf[8] == TXT_PLAIN && mc_rd32le(r->buf + 9) == last_msg(A)->id &&
          !memcmp(r->buf + 13, "while you were away", 19));
    use(C);
    mesh_mc.send(MESH_BROADCAST, 0, "old style");
    run(500);
    phone_cmd1(MC_CMD_SYNC_NEXT_MESSAGE);
    r = phone_got(MC_RESP_CHANNEL_MSG_RECV);
    CHECK(r && r->len == 8 + 16 && r->buf[1] == 0 && r->buf[2] == 0 && r->buf[3] == TXT_PLAIN &&
          !memcmp(r->buf + 8, "Carol: old style", 16));

    /* a full queue: the oldest channel message makes room, a direct message is not lost */
    phone_attach(-1);
    for (int i = 0; i < MC_COMP_MSGQ + 1; i++) {
        char txt[16];
        snprintf(txt, sizeof txt, "n%d", i);
        use(C);
        mesh_mc.send(MESH_BROADCAST, 0, txt);
        run(300);
    }
    CHECK(comp_of(A)->msg_n == MC_COMP_MSGQ && !memcmp(comp_of(A)->msgs[0].buf + 11, "Carol: n1", 9));
    use(B);
    mesh_mc.send(node_id(A), 0, "direct");
    run(1500);
    CHECK(comp_of(A)->msg_n == MC_COMP_MSGQ && !memcmp(comp_of(A)->msgs[0].buf + 11, "Carol: n2", 9) &&
          comp_of(A)->msgs[MC_COMP_MSGQ - 1].buf[0] == MC_RESP_CONTACT_MSG_RECV_V3);

    /* a contact the app removed is an unknown node again: no texts from it or to it */
    phone_start(A, 3);
    while (comp_of(A)->msg_n)
        phone_cmd1(MC_CMD_SYNC_NEXT_MESSAGE);
    phone_cmd_key(MC_CMD_REMOVE_CONTACT, stub_dev[B].self.ed_pub);
    CHECK(phone_ok() && !node_of(A, B));
    use(B);
    mesh_mc.send(node_id(A), 0, "still there?");
    run(3000);
    CHECK(strcmp(last_msg(A)->text, "still there?") && comp_of(A)->msg_n == 0);
    phone_send_txt(B, TXT_PLAIN, 0, 1800000200u, "no");
    CHECK(phone_err(MC_ERR_NOT_FOUND));
}

/* ------------------------------------------------------------- settings */

/* channels, device name, adverts on request */
static void test_comp_settings(void)
{
    static const uint8_t public_key[16] = { 0x8b, 0x33, 0x87, 0xe9, 0xc5, 0xcd, 0xea, 0x6a,
                                            0xc9, 0xe5, 0xed, 0xba, 0xa1, 0x15, 0xcd, 0x72 };
    setup_abc(false);
    phone_start(A, 3);

    /* GET_CHANNEL: Public in slot 0, the others empty, out of range refused */
    uint8_t get[2] = { MC_CMD_GET_CHANNEL, 0 };
    phone_cmd(get, 2);
    stub_frame_t *r = phone_got(MC_RESP_CHANNEL_INFO);
    CHECK(stub_bt_nout == 1 && r && r->len == 50 && r->buf[1] == 0 && !strcmp((char *)r->buf + 2, "Public") &&
          !memcmp(r->buf + 34, public_key, 16));
    get[1] = 3;
    phone_cmd(get, 2);
    r = phone_got(MC_RESP_CHANNEL_INFO);
    CHECK(r && r->len == 50 && r->buf[1] == 3 && mc_all_zero(r->buf + 2, 48));
    get[1] = MESH_CHANS;
    phone_cmd(get, 2);
    CHECK(phone_err(MC_ERR_NOT_FOUND));

    /* SET_CHANNEL slot 2 (slot 1 stays empty): saved, usable at once, read back */
    uint8_t set[66] = { MC_CMD_SET_CHANNEL, 2 };
    strcpy((char *)set + 2, "a channel name longer than we keep");
    set[2 + 31] = 'X'; /* a name field that is not terminated */
    memset(set + 34, 0x5A, 16);
    int saves = stub_cfg_saves;
    use(A);
    strcpy(mcfg.mc_chan[1].name, "stale"); /* left over in a slot that is not in use */
    phone_cmd(set, 50);
    use(A);
    CHECK(phone_ok() && stub_cfg_saves == saves + 1 && mcfg.mc_nchan == 3 && !mcfg.mc_chan[1].name[0] &&
          !strcmp(mcfg.mc_chan[2].name, "a channel name longer t") && mcfg.mc_chan[2].key[15] == 0x5A);
    get[1] = 2;
    phone_cmd(get, 2);
    r = phone_got(MC_RESP_CHANNEL_INFO);
    CHECK(r && !strcmp((char *)r->buf + 2, "a channel name longer t") && r->buf[34] == 0x5A &&
          r->buf[49] == 0x5A);
    get[1] = 1;
    phone_cmd(get, 2);
    r = phone_got(MC_RESP_CHANNEL_INFO);
    CHECK(r && mc_all_zero(r->buf + 2, 48));
    use(B);
    mcfg.mc_nchan = 2;
    strcpy(mcfg.mc_chan[1].name, "same key");
    memset(mcfg.mc_chan[1].key, 0x5A, 16);
    uint8_t ch[20] = { MC_CMD_SEND_CHANNEL_TXT_MSG, TXT_PLAIN, 2, 1, 2, 3, 4, 'p', 's', 's', 't' };
    phone_cmd(ch, 11);
    run(500);
    CHECK(last_msg(B) && last_msg(B)->chan == 1 && !strcmp(last_msg(B)->text, "psst") &&
          (!last_msg(C) || strcmp(last_msg(C)->text, "psst")));

    /* deleting the highest slot shrinks the list; slot 0 deleted is Public again; bad frames */
    memset(set + 2, 0, 48);
    phone_cmd(set, 50);
    use(A);
    CHECK(phone_ok() && mcfg.mc_nchan == 1);
    set[1] = 0;
    strcpy((char *)set + 2, "mine");
    memset(set + 34, 0x77, 16);
    phone_cmd(set, 50);
    use(A);
    CHECK(phone_ok() && mcfg.mc_nchan == 1 && !strcmp(mc_chan_name(0), "mine") &&
          mcfg.mc_chan[0].key[0] == 0x77);
    memset(set + 2, 0, 48);
    phone_cmd(set, 50);
    get[1] = 0;
    phone_cmd(get, 2);
    r = phone_got(MC_RESP_CHANNEL_INFO);
    CHECK(r && !strcmp((char *)r->buf + 2, "Public") && !memcmp(r->buf + 34, public_key, 16));
    set[1] = MESH_CHANS;
    phone_cmd(set, 50);
    CHECK(phone_err(MC_ERR_NOT_FOUND));
    set[1] = 1;
    phone_cmd(set, 66); /* 256-bit key */
    CHECK(phone_err(MC_ERR_UNSUPPORTED_CMD));
    phone_cmd(set, 49);
    use(A);
    CHECK(phone_err(MC_ERR_ILLEGAL_ARG) && mcfg.mc_nchan == 1);

    /* SET_ADVERT_NAME: the device name setting, cut to its size without splitting a character */
    saves = stub_cfg_saves;
    uint8_t name[40] = { MC_CMD_SET_ADVERT_NAME };
    memcpy(name + 1, "Alice-12345678\xC3\xA9xyz", 19);
    phone_cmd(name, 20);
    CHECK(phone_ok() && !strcmp(cfg.devname, "Alice-12345678") && stub_cfg_saves == saves + 1);
    memcpy(name + 1, "Al\nice", 6);
    phone_cmd(name, 7);
    CHECK(phone_ok() && !strcmp(cfg.devname, "Al ice"));
    name[1] = 0;
    phone_cmd(name, 2);
    CHECK(phone_err(MC_ERR_ILLEGAL_ARG) && !strcmp(cfg.devname, "Al ice"));

    /* SEND_SELF_ADVERT: zero hop by default (direct, empty path), flooded with argument 1 */
    n_air = 0;
    phone_cmd1(MC_CMD_SEND_SELF_ADVERT);
    air_t *t = air_last(A, PT_ADVERT << 2 | RT_DIRECT);
    CHECK(phone_ok() && t && t->pkt[1] == 0 && air_count(A, PT_ADVERT << 2 | RT_FLOOD) == 0);
    uint32_t ts0 = node_of(B, A)->proto[0];
    uint8_t adv[2] = { MC_CMD_SEND_SELF_ADVERT, 1 };
    phone_cmd(adv, 2);
    CHECK(phone_ok() && air_count(A, PT_ADVERT << 2 | RT_FLOOD) == 1 && node_of(B, A)->proto[0] > ts0);
}
