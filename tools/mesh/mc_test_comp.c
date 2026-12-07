/* BlackDeck - MeshCore host tests, part of tools/mesh/mc_test.c (included there,
 * not compiled on its own): the phone app link. A fake phone (the hal_bt_link_*
 * pipe of mc_stub.c) is attached to one simulated device and plays the app's
 * side of the companion protocol: handshake, contact sync, sending and
 * fetching messages, settings; then a fuzzer throws random command frames at it.
 */

/* ----------------------------------------------------------- fake phone */

/* Connect the phone to a device (-1 = disconnect) and let the device notice. */
static void phone_attach(int dev)
{
    stub_bt_dev = dev;
    stub_bt_room = -1;
    stub_bt_nin = stub_bt_nout = 0;
    run(100);
}

/* The phone writes one command frame; the frames received before are forgotten
 * and the world runs for 200 ms. */
static void phone_cmd(const uint8_t *f, int len)
{
    stub_bt_nout = 0;
    stub_bt_write(f, len);
    run(200);
}

/* A command made of its code only. */
static void phone_cmd1(uint8_t code)
{
    phone_cmd(&code, 1);
}

/* The n-th (0-based) frame with this code the phone received since the last command, NULL if none. */
static stub_frame_t *phone_nth(int code, int n)
{
    for (int i = 0; i < stub_bt_nout; i++)
        if (stub_bt_out[i].buf[0] == code && n-- == 0)
            return &stub_bt_out[i];
    return NULL;
}

/* The first frame with this code. */
static stub_frame_t *phone_got(int code)
{
    return phone_nth(code, 0);
}

/* How many frames with this code. */
static int phone_count(int code)
{
    int n = 0;
    while (phone_nth(code, n))
        n++;
    return n;
}

/* True if the only frame received is the error `code`. */
static bool phone_err(int code)
{
    return stub_bt_nout == 1 && stub_bt_out[0].len == 2 && stub_bt_out[0].buf[0] == MC_RESP_ERR &&
           stub_bt_out[0].buf[1] == code;
}

/* True if the only frame received is OK. */
static bool phone_ok(void)
{
    return stub_bt_nout == 1 && stub_bt_out[0].len == 1 && stub_bt_out[0].buf[0] == MC_RESP_OK;
}

/* Connect to a device and do what the app does first: APP_START, DEVICE_QUERY with its version. */
static void phone_start(int dev, uint8_t ver)
{
    static const uint8_t start[] = { MC_CMD_APP_START, 0, 0, 0, 0, 0, 0, 0, 't', 'e', 's', 't' };
    uint8_t query[2] = { MC_CMD_DEVICE_QUERY, ver };
    phone_attach(dev);
    phone_cmd(start, sizeof start);
    phone_cmd(query, sizeof query);
}

/* SEND_TXT_MSG to the device `to` (by key prefix) with the app's attempt number and timestamp. */
static void phone_send_txt(int to, uint8_t type, uint8_t attempt, uint32_t ts, const char *text)
{
    uint8_t f[MC_COMP_FRAME] = { MC_CMD_SEND_TXT_MSG, type, attempt };
    mc_wr32le(f + 3, ts);
    memcpy(f + 7, stub_dev[to].self.ed_pub, 6);
    memcpy(f + 13, text, strlen(text));
    phone_cmd(f, 13 + (int)strlen(text));
}

/* A command made of its code and the public key of a device. */
static void phone_cmd_key(uint8_t code, const uint8_t *key)
{
    uint8_t f[33] = { code };
    memcpy(f + 1, key, 32);
    phone_cmd(f, sizeof f);
}

/* -------------------------------------------------------------- session */

/* handshake, device info, clock, battery, unknown and malformed commands */
static void test_comp_session(void)
{
    static const uint8_t start[] = { MC_CMD_APP_START, 0, 0, 0, 0, 0, 0, 0, 'a', 'p', 'p' };
    setup_abc(false);

    /* nothing is read or sent while no phone is connected */
    stub_bt_write(start, sizeof start);
    run(300);
    CHECK(stub_bt_nin == 1 && stub_bt_nout == 0);
    stub_bt_nin = 0;

    /* APP_START -> SELF_INFO: identity and radio (EU_868 default: 869.618 MHz, 62.5 kHz, SF 8, CR 8) */
    phone_attach(A);
    phone_cmd(start, sizeof start);
    stub_frame_t *r = phone_got(MC_RESP_SELF_INFO);
    CHECK(stub_bt_nout == 1 && r && r->len == 58 + 5);
    if (r) {
        const uint8_t *b = r->buf;
        CHECK(b[1] == 1 && b[2] == 14 && b[3] == 22 && !memcmp(b + 4, stub_dev[A].self.ed_pub, 32));
        CHECK(mc_rd32le(b + 36) == 0 && mc_rd32le(b + 40) == 0 && b[44] == 0 && b[45] == 0);
        CHECK(mc_rd32le(b + 48) == 869618 && mc_rd32le(b + 52) == 62500 && b[56] == 8 && b[57] == 8);
        CHECK(!memcmp(b + 58, "Alice", 5));
    }

    /* DEVICE_QUERY -> DEVICE_INFO */
    uint8_t query[2] = { MC_CMD_DEVICE_QUERY, 3 };
    phone_cmd(query, 2);
    r = phone_got(MC_RESP_DEVICE_INFO);
    CHECK(stub_bt_nout == 1 && r && r->len == 82);
    if (r)
        CHECK(r->buf[1] == MC_COMP_VER && r->buf[2] == MESH_NODES_MAX / 2 && r->buf[3] == MESH_CHANS &&
              mc_rd32le(r->buf + 4) == 0 && !strcmp((char *)r->buf + 20, "BlackDeck (LilyGO T-Deck Plus)") &&
              r->buf[80] == 0 && r->buf[81] == 0);
    CHECK(comp_of(A)->app_ver == 3 && comp_of(A)->started);

    /* position shared: SELF_INFO carries it in degrees * 1e6 */
    stub_dev[A].has_pos = true;
    stub_dev[A].lat = 455000000;
    stub_dev[A].lon = -91234567;
    use(A);
    mcfg.share_pos = 1;
    phone_cmd(start, sizeof start);
    r = phone_got(MC_RESP_SELF_INFO);
    CHECK(r && (int32_t)mc_rd32le(r->buf + 36) == 45500000 && (int32_t)mc_rd32le(r->buf + 40) == -9123456 &&
          r->buf[45] == 1);

    /* clock: A has one, the phone cannot move it */
    phone_cmd1(MC_CMD_GET_DEVICE_TIME);
    r = phone_got(MC_RESP_CURR_TIME);
    use(A);
    CHECK(stub_bt_nout == 1 && r && r->len == 5 && mc_rd32le(r->buf + 1) <= mesh_now() &&
          mc_rd32le(r->buf + 1) + 2 > mesh_now());
    uint8_t settime[5] = { MC_CMD_SET_DEVICE_TIME };
    mc_wr32le(settime + 1, 1900000000u);
    phone_cmd(settime, 5);
    CHECK(phone_ok());
    phone_cmd1(MC_CMD_GET_DEVICE_TIME);
    r = phone_got(MC_RESP_CURR_TIME);
    use(A);
    CHECK(r && mc_rd32le(r->buf + 1) <= mesh_now() && mc_rd32le(r->buf + 1) + 2 > mesh_now());
    mc_wr32le(settime + 1, 5);
    phone_cmd(settime, 5);
    CHECK(phone_err(MC_ERR_ILLEGAL_ARG));

    /* battery and storage */
    phone_cmd1(MC_CMD_GET_BATT_AND_STORAGE);
    r = phone_got(MC_RESP_BATT_AND_STORAGE);
    CHECK(stub_bt_nout == 1 && r && r->len == 11 && r->buf[1] == (3950 & 255) && r->buf[2] == 3950 >> 8 &&
          mc_rd32le(r->buf + 3) == 3072 && mc_rd32le(r->buf + 7) == 4096);

    /* unknown, unsupported and malformed commands each get one error frame */
    phone_cmd1(0x63);
    CHECK(phone_err(MC_ERR_UNSUPPORTED_CMD));
    phone_cmd1(0xFF);
    CHECK(phone_err(MC_ERR_UNSUPPORTED_CMD));
    uint8_t latlon[9] = { MC_CMD_SET_ADVERT_LATLON };
    phone_cmd(latlon, 9);
    CHECK(phone_err(MC_ERR_UNSUPPORTED_CMD));
    uint8_t reboot[] = { MC_CMD_REBOOT, 'r', 'e', 'b', 'o', 'o', 't' };
    phone_cmd(reboot, sizeof reboot);
    CHECK(phone_err(MC_ERR_UNSUPPORTED_CMD));
    uint8_t shorttxt[3] = { MC_CMD_SEND_TXT_MSG, 0, 0 };
    phone_cmd(shorttxt, 3);
    CHECK(phone_err(MC_ERR_ILLEGAL_ARG));
    phone_cmd(start, 4);
    CHECK(phone_err(MC_ERR_ILLEGAL_ARG));
    phone_cmd1(MC_CMD_EXPORT_PRIVATE_KEY);
    CHECK(stub_bt_nout == 1 && stub_bt_out[0].len == 1 && stub_bt_out[0].buf[0] == MC_RESP_DISABLED);
    phone_cmd_key(MC_CMD_HAS_CONNECTION, stub_dev[B].self.ed_pub);
    CHECK(phone_err(MC_ERR_NOT_FOUND));

    /* several commands written at once are answered in order */
    stub_bt_nout = 0;
    uint8_t c1 = MC_CMD_GET_DEVICE_TIME, c2 = 0x70, c3 = MC_CMD_GET_BATT_AND_STORAGE;
    stub_bt_write(&c1, 1);
    stub_bt_write(&c2, 1);
    stub_bt_write(&c3, 1);
    run(200);
    CHECK(stub_bt_nout == 3 && stub_bt_out[0].buf[0] == MC_RESP_CURR_TIME &&
          stub_bt_out[1].buf[0] == MC_RESP_ERR &&
          stub_bt_out[2].buf[0] == MC_RESP_BATT_AND_STORAGE);

    /* a device without a clock (B knows the time only from adverts) adopts the phone's, forwards only */
    phone_start(B, 3);
    phone_cmd1(MC_CMD_GET_DEVICE_TIME);
    r = phone_got(MC_RESP_CURR_TIME);
    use(A);
    uint32_t real = mesh_now();
    use(B);
    CHECK(r && mesh_now() == 0 && mc_rd32le(r->buf + 1) + 60 > real && mc_rd32le(r->buf + 1) <= real);
    mc_wr32le(settime + 1, real + 500000);
    phone_cmd(settime, 5);
    CHECK(phone_ok());
    phone_cmd1(MC_CMD_GET_DEVICE_TIME);
    r = phone_got(MC_RESP_CURR_TIME);
    CHECK(r && mc_rd32le(r->buf + 1) >= real + 500000 && mc_rd32le(r->buf + 1) < real + 500010);
    mc_wr32le(settime + 1, real + 400000);
    phone_cmd(settime, 5);
    phone_cmd1(MC_CMD_GET_DEVICE_TIME);
    r = phone_got(MC_RESP_CURR_TIME);
    CHECK(r && mc_rd32le(r->buf + 1) >= real + 500000);
}

/* ------------------------------------------------------------- contacts */

/* contact list sync, back-pressure, add / update / remove, advert pushes */
static void test_comp_contacts(void)
{
    setup_abc(false);
    phone_start(A, 3);

    /* GET_CONTACTS: start, B and C, end */
    phone_cmd1(MC_CMD_GET_CONTACTS);
    stub_frame_t *s = phone_got(MC_RESP_CONTACTS_START), *e = phone_got(MC_RESP_END_OF_CONTACTS);
    CHECK(stub_bt_nout == 4 && s == &stub_bt_out[0] && s->len == 5 && mc_rd32le(s->buf + 1) == 2);
    CHECK(phone_count(MC_RESP_CONTACT) == 2 && e == &stub_bt_out[3] && e->len == 5);
    uint32_t newest = 0;
    int first = node_of(A, B) == &stub_dev[A].nodes[0] ? B : C, second = first == B ? C : B; /* table order */
    for (int i = 0; i < 2; i++) {
        stub_frame_t *c = phone_nth(MC_RESP_CONTACT, i);
        int who = i == 0 ? first : second;
        mesh_node_t *nd = node_of(A, who);
        CHECK(c && nd && c->len == MC_COMP_CONTACT_LEN);
        if (!c || !nd)
            continue;
        const uint8_t *b = c->buf;
        CHECK(!memcmp(b + 1, stub_dev[who].self.ed_pub, 32) && b[33] == MC_ADV_TYPE_CHAT && b[34] == 0 &&
              b[35] == 0xFF && mc_all_zero(b + 36, 64));
        CHECK(!strcmp((char *)b + 100, who == B ? "Bob" : "Carol") && mc_rd32le(b + 132) == nd->proto[0] &&
              nd->proto[0] > 1772323200u && mc_rd32le(b + 136) == 0 && mc_rd32le(b + 140) == 0);
        use(A);
        uint32_t lastmod = mc_rd32le(b + 144);
        CHECK(lastmod <= mesh_now() && lastmod + 30 > mesh_now());
        newest = MAX(newest, lastmod);
    }
    CHECK(e && mc_rd32le(e->buf + 1) == newest && newest != 0);

    /* with `since` = the newest modification nothing is sent again */
    uint8_t since[5] = { MC_CMD_GET_CONTACTS };
    mc_wr32le(since + 1, newest);
    phone_cmd(since, 5);
    e = phone_got(MC_RESP_END_OF_CONTACTS);
    CHECK(stub_bt_nout == 2 && phone_count(MC_RESP_CONTACT) == 0 && e && mc_rd32le(e->buf + 1) == 0);

    /* a link that takes one frame at a time: nothing is lost, the order is kept, and a second
     * GET_CONTACTS while the first is running is refused */
    stub_bt_nout = 0;
    stub_bt_room = 1;
    uint8_t get = MC_CMD_GET_CONTACTS;
    stub_bt_write(&get, 1);
    run(100);
    CHECK(stub_bt_nout == 1 && stub_bt_out[0].buf[0] == MC_RESP_CONTACTS_START && comp_of(A)->iter_on);
    run(300);
    CHECK(stub_bt_nout == 1);
    stub_bt_room = 1;
    run(100);
    CHECK(stub_bt_nout == 2 && stub_bt_out[1].buf[0] == MC_RESP_CONTACT &&
          !memcmp(stub_bt_out[1].buf + 1, stub_dev[first].self.ed_pub, 32));
    stub_bt_write(&get, 1);
    stub_bt_room = -1;
    run(200);
    CHECK(stub_bt_nout == 5 && stub_bt_out[3].buf[0] == MC_RESP_ERR &&
          stub_bt_out[3].buf[1] == MC_ERR_BAD_STATE && stub_bt_out[2].buf[0] == MC_RESP_CONTACT &&
          !memcmp(stub_bt_out[2].buf + 1, stub_dev[second].self.ed_pub, 32) &&
          stub_bt_out[4].buf[0] == MC_RESP_END_OF_CONTACTS && !comp_of(A)->iter_on);

    /* ADD_UPDATE_CONTACT: Dave, not heard on the radio yet, as a favourite room server with a
     * position and a route */
    uint8_t seed[32], dpub[32], dprv[64], add[MC_COMP_CONTACT_LEN];
    memset(seed, 0x44, 32);
    bd_ed25519_keypair(seed, dpub, dprv);
    memset(add, 0, sizeof add);
    add[0] = MC_CMD_ADD_UPDATE_CONTACT;
    memcpy(add + 1, dpub, 32);
    add[33] = MC_ADV_TYPE_ROOM;
    add[34] = MC_COMP_FLAG_FAV;
    add[35] = 2;
    add[36] = 0xAB;
    add[37] = 0xCD;
    strcpy((char *)add + 100, "Dave's room");
    mc_wr32le(add + 132, 1790000000u);
    mc_wr32le(add + 136, (uint32_t)45123456);
    mc_wr32le(add + 140, (uint32_t)-9654321);
    phone_cmd(add, sizeof add);
    CHECK(phone_ok());
    use(A);
    mesh_node_t *nd = mesh_node_find(mc_rd32be(dpub));
    mc_peer_t *p = mc_peer_find(dpub);
    CHECK(nd && nd->has_key && !memcmp(nd->key, dpub, 32) && !strcmp(nd->name, "Dave's room") &&
          nd->kind == NODE_ROOM && nd->fav == 1 && nd->has_pos && nd->lat_e7 == 451234560 &&
          nd->lon_e7 == -96543210 && nd->proto[0] == 1790000000u && strlen(nd->tag) == 4);
    CHECK(p && p->path_len == 2 && p->path[0] == 0xAB && p->path[1] == 0xCD);
    phone_cmd_key(MC_CMD_GET_CONTACT_BY_KEY, dpub);
    stub_frame_t *c = phone_got(MC_RESP_CONTACT);
    CHECK(stub_bt_nout == 1 && c && c->len == MC_COMP_CONTACT_LEN && c->buf[33] == MC_ADV_TYPE_ROOM &&
          c->buf[34] == 1 && c->buf[35] == 2 && c->buf[36] == 0xAB && c->buf[37] == 0xCD && c->buf[38] == 0 &&
          !strcmp((char *)c->buf + 100, "Dave's room") && mc_rd32le(c->buf + 136) == 45123456 &&
          (int32_t)mc_rd32le(c->buf + 140) == -9654321);

    /* update: shortest form (no position), unfavourite, route "unknown" keeps ours; RESET_PATH forgets it */
    add[34] = 0;
    add[35] = 0xFF;
    strcpy((char *)add + 100, "Dave");
    phone_cmd(add, MC_COMP_CONTACT_MIN);
    use(A);
    CHECK(phone_ok() && !strcmp(nd->name, "Dave") && nd->fav == 0 && nd->has_pos && p->path_len == 2);
    phone_cmd_key(MC_CMD_RESET_PATH, dpub);
    use(A);
    CHECK(phone_ok() && p->path_len == MC_PATH_UNKNOWN);
    phone_cmd(add, MC_COMP_CONTACT_MIN - 1);
    CHECK(phone_err(MC_ERR_ILLEGAL_ARG));

    /* keys that cannot be stored: our own, and one whose node id belongs to another key */
    memcpy(add + 1, stub_dev[A].self.ed_pub, 32);
    phone_cmd(add, sizeof add);
    CHECK(phone_err(MC_ERR_ILLEGAL_ARG));
    memcpy(add + 1, stub_dev[B].self.ed_pub, 32);
    add[1 + 31] ^= 1;
    phone_cmd(add, sizeof add);
    CHECK(phone_err(MC_ERR_TABLE_FULL) && !strcmp(node_of(A, B)->name, "Bob"));

    /* REMOVE_CONTACT: the node, its secret and its route are gone (no push: the app knows);
     * twice is an error */
    phone_cmd_key(MC_CMD_REMOVE_CONTACT, dpub);
    use(A);
    CHECK(phone_ok() && !mesh_node_find(mc_rd32be(dpub)) && !mc_peer_peek(dpub) && stub_dev[A].n_nodes == 2);
    phone_cmd_key(MC_CMD_REMOVE_CONTACT, dpub);
    CHECK(phone_err(MC_ERR_NOT_FOUND));
    phone_cmd_key(MC_CMD_GET_CONTACT_BY_KEY, dpub);
    CHECK(phone_err(MC_ERR_NOT_FOUND));
    phone_cmd_key(MC_CMD_RESET_PATH, dpub);
    CHECK(phone_err(MC_ERR_NOT_FOUND));
    phone_cmd1(MC_CMD_GET_CONTACTS);
    s = phone_got(MC_RESP_CONTACTS_START);
    CHECK(s && mc_rd32le(s->buf + 1) == 2 && phone_count(MC_RESP_CONTACT) == 2);

    /* Dave comes on the air: his advert makes him a new contact again (push with the whole contact) */
    dev_init(D, "Dave", 0x44, 1800000000u);
    for (int i = 0; i < 3; i++)
        link_up[D][i] = link_up[i][D] = true;
    stub_bt_nout = 0;
    run(15000);
    c = phone_got(MC_PUSH_NEW_ADVERT);
    CHECK(phone_count(MC_PUSH_NEW_ADVERT) == 1 && c && c->len == MC_COMP_CONTACT_LEN &&
          !memcmp(c->buf + 1, dpub, 32) && !strcmp((char *)c->buf + 100, "Dave") &&
          c->buf[33] == MC_ADV_TYPE_CHAT && mc_rd32le(c->buf + 132) > 1800000000u);
    phone_cmd_key(MC_CMD_GET_CONTACT_BY_KEY, dpub);
    CHECK(phone_got(MC_RESP_CONTACT) != NULL);

    /* his next advert is only announced by key */
    stub_bt_nout = 0;
    use(D);
    mesh_mc.announce();
    run(500);
    c = phone_got(MC_PUSH_ADVERT);
    CHECK(stub_bt_nout == 1 && c && c->len == 33 && !memcmp(c->buf + 1, dpub, 32));

    /* a node deleted on the device while a list is being sent: the list steps back with the
     * table (Carol is not skipped), and the app is told about the deletion */
    use(A);
    int first_now = stub_dev[A].nodes[0].id == node_id(B) ? B : C;
    uint8_t firstkey[32], get1 = MC_CMD_GET_CONTACTS;
    memcpy(firstkey, stub_dev[first_now].self.ed_pub, 32);
    stub_bt_nout = 0;
    stub_bt_room = 2;                        /* CONTACTS_START and the first contact; the second waits */
    stub_bt_write(&get1, 1);
    run(100);
    CHECK(stub_bt_nout == 2 && comp_of(A)->iter_on && comp_of(A)->iter_pos == 2);
    use(A);
    CHECK(mesh_node_delete(node_id(first_now)) && stub_dev[A].n_nodes == 2 && comp_of(A)->iter_pos == 1);
    stub_bt_room = -1;
    run(200);
    CHECK(phone_count(MC_RESP_CONTACT) == 3 && phone_count(MC_RESP_END_OF_CONTACTS) == 1);
    c = phone_got(MC_PUSH_CONTACT_DELETED);
    CHECK(c && c->len == 33 && !memcmp(c->buf + 1, firstkey, 32));
    c = phone_nth(MC_RESP_CONTACT, 2);
    CHECK(c && !memcmp(c->buf + 1, dpub, 32));

    /* nothing is pushed before the app has started its session */
    phone_attach(-1);
    phone_attach(A);
    use(D);
    mesh_mc.announce();
    run(500);
    CHECK(stub_bt_nout == 0 && !comp_of(A)->started);
}
