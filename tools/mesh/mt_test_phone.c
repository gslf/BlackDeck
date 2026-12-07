/* BlackDeck - host tests for the Meshtastic module: the phone app link (mt_phone*.c). A fragment of
 * mt_test.c (included by it, not built alone): it uses its CHECK macro and packet helpers and the
 * scriptable frame pipe of mt_stub.c (sim_phone, sim_phone_tx(), sim_fr[], sim_phone_room).
 *
 * The ToRadio frames are built by hand here and the FromRadio frames read with a minimal protobuf
 * reader, both independent of the module's mt_pb.c. With MT_DUMP=1 every frame in either direction
 * is printed as "PROTOC ToRadio <hex>" / "PROTOC FromRadio <hex>" (admin payloads as "PROTOC
 * AdminMessage <hex>", in admin.proto) for protoc --decode, as described at the top of mt_test.c. */

/* ---- a minimal protobuf reader ---- */
typedef struct { const uint8_t *p; int n; } tpb_t;

static bool tpb_varint(const uint8_t **p, const uint8_t *end, uint64_t *v)
{
    *v = 0;
    for (int s = 0; *p < end && s < 70; s += 7) {
        uint8_t b = *(*p)++;
        *v |= (uint64_t)(b & 0x7F) << s;
        if (!(b & 0x80)) return true;
    }
    return false;
}

/* Find field `field` of message m (the last occurrence). val: its varint / fixed value; sub: its bytes. */
static bool tpb_get(tpb_t m, uint32_t field, uint64_t *val, tpb_t *sub)
{
    const uint8_t *p = m.p, *end = m.p + m.n;
    bool found = false;
    while (p && p < end) {
        uint64_t key, v = 0;
        tpb_t s = { NULL, 0 };
        if (!tpb_varint(&p, end, &key)) return false;
        switch (key & 7) {
        case 0: if (!tpb_varint(&p, end, &v)) return false; break;
        case 1: if (end - p < 8) return false; memcpy(&v, p, 8); p += 8; break;
        case 2: if (!tpb_varint(&p, end, &v) || v > (uint64_t)(end - p)) return false; s.p = p; s.n = (int)v; p += v; break;
        case 5: if (end - p < 4) return false; v = rd32(p); p += 4; break;
        default: return false;
        }
        if (key >> 3 == field) { found = true; if (val) *val = v; if (sub) *sub = s; }
    }
    return found;
}
static uint64_t tpb_u(tpb_t m, uint32_t field) { uint64_t v = 0; return tpb_get(m, field, &v, NULL) ? v : 0; }
static bool tpb_has(tpb_t m, uint32_t field) { return tpb_get(m, field, NULL, NULL); }
static tpb_t tpb_sub(tpb_t m, uint32_t field) { tpb_t s = { NULL, 0 }; tpb_get(m, field, NULL, &s); return s; }
static bool tpb_str(tpb_t m, uint32_t field, const char *want)
{
    tpb_t s = tpb_sub(m, field);
    return s.p && s.n == (int)strlen(want) && !memcmp(s.p, want, (size_t)s.n);
}
static int tpb_first(tpb_t m) { return m.n > 0 ? m.p[0] >> 3 : 0; }     /* field number of the first field (< 16) */

/* ---- FromRadio frames received by the phone ---- */
static tpb_t fr(int i) { tpb_t m = { sim_fr[i].d, i < sim_nfr ? sim_fr[i].len : 0 }; return m; }
static int fr_kind(int i) { return i < sim_nfr ? tpb_first(fr(i)) : -1; }
/* The first frame from index `from` on that is a packet (FromRadio 2) with the given sender and port and,
 * if req is not 0, that request_id; -1 if none. */
static int fr_packet(int from, uint32_t sender, uint32_t port, uint32_t req)
{
    for (int i = from; i < sim_nfr; i++) {
        tpb_t mp = tpb_sub(fr(i), 2), d = tpb_sub(mp, 4);
        if (mp.p && tpb_u(mp, 1) == sender && tpb_u(d, 1) == port && (!req || tpb_u(d, 6) == req)) return i;
    }
    return -1;
}
/* The first queueStatus frame (FromRadio 11) from index `from` on about packet id; -1 if none. */
static int fr_status(int from, uint32_t id)
{
    for (int i = from; i < sim_nfr; i++) {
        tpb_t qs = tpb_sub(fr(i), 11);
        if (qs.p && tpb_u(qs, 4) == id) return i;
    }
    return -1;
}
static void fr_dump(int from)
{
    for (int i = from; i < sim_nfr; i++) dump("FromRadio", sim_fr[i].d, sim_fr[i].len);
}

/* ---- ToRadio frames, built by hand ---- */
static int put_v(uint8_t *o, uint64_t v)
{
    int n = 0;
    while (v >= 0x80) { o[n++] = (uint8_t)(v | 0x80); v >>= 7; }
    o[n++] = (uint8_t)v;
    return n;
}
static int put_bytes(uint8_t *o, uint32_t field, const void *d, int n)
{
    int k = put_v(o, (uint64_t)field << 3 | 2);
    k += put_v(o + k, (uint64_t)n);
    memcpy(o + k, d, (size_t)n);
    return k + n;
}
static int sim_dump_off;                     /* > 0: frames are not printed (the fuzzer's are not meant to decode) */
static void phone_send(const uint8_t *f, int n)
{
    if (!sim_dump_off) dump("ToRadio", f, n);
    sim_phone_tx(f, n);
}
static void phone_want_config(uint32_t nonce)
{
    uint8_t f[8];
    f[0] = 0x18;                                                     /* ToRadio.want_config_id = 3, varint */
    phone_send(f, 1 + put_v(f + 1, nonce));
}
/* ToRadio { packet { to, channel, decoded { portnum, payload, want_response }, id, hop_limit, want_ack } } */
static void phone_packet(uint32_t to, uint32_t id, int chan, int port, const void *pl, int pln, bool want_ack, bool want_resp, int hops)
{
    uint8_t d[300], mp[400], f[500];
    int dn = 0, mn = 0;
    d[dn++] = 0x08; dn += put_v(d + dn, (uint64_t)port);
    dn += put_bytes(d + dn, 2, pl, pln);
    if (want_resp) { d[dn++] = 0x18; d[dn++] = 1; }
    mp[mn++] = 0x15; le32(mp + mn, to); mn += 4;
    if (chan) { mp[mn++] = 0x18; mp[mn++] = (uint8_t)chan; }
    mn += put_bytes(mp + mn, 4, d, dn);
    if (id) { mp[mn++] = 0x35; le32(mp + mn, id); mn += 4; }
    if (hops) { mp[mn++] = 0x48; mp[mn++] = (uint8_t)hops; }
    if (want_ack) { mp[mn++] = 0x50; mp[mn++] = 1; }
    phone_send(f, put_bytes(f, 1, mp, mn));
}
/* An AdminMessage with one varint variant, sent to our own node. */
static void phone_admin_v(uint32_t self, uint32_t id, uint32_t field, uint64_t v, bool want_resp)
{
    uint8_t a[16];
    int n = put_v(a, (uint64_t)field << 3);
    n += put_v(a + n, v);
    dump("AdminMessage", a, n);
    phone_packet(self, id, 0, 6, a, n, true, want_resp, 0);
}
/* An AdminMessage with one length-delimited variant, sent to our own node. */
static void phone_admin_b(uint32_t self, uint32_t id, uint32_t field, const void *msg, int len)
{
    uint8_t a[200];
    int n = put_bytes(a, field, msg, len);
    dump("AdminMessage", a, n);
    phone_packet(self, id, 0, 6, a, n, true, false, 0);
}
/* The AdminMessage in the answer to request req (a packet from our node to itself on port 6); the
 * frame index in *at. */
static tpb_t admin_answer(int from, uint32_t self, uint32_t req, int *at)
{
    tpb_t none = { NULL, 0 };
    *at = fr_packet(from, self, 6, req);
    if (*at < 0) return none;
    tpb_t mp = tpb_sub(fr(*at), 2), a = tpb_sub(tpb_sub(mp, 4), 2);
    dump("AdminMessage", a.p, a.n);
    return tpb_u(mp, 2) == self && tpb_sub(a, 101).n == 8 ? a : none;     /* to ourselves, with a session passkey */
}

/* ------------------------------------------------------------------ handshake */
static void t_phone_handshake(uint32_t A, uint32_t B, const uint8_t side[16])
{
    tpb_t m, s;
    /* the link takes 3 frames, then refuses: the handshake resumes where it stopped, nothing lost or repeated */
    sim_phone = 0; sim_phone_room = 3;
    phone_want_config(0x1234);
    sim_run(1000);
    CHECK(sim_nfr == 3 && fr_kind(0) == 3 && fr_kind(1) == 17 && fr_kind(2) == 4);
    sim_phone_room = 1; sim_run(300);
    CHECK(sim_nfr == 4 && fr_kind(3) == 13);
    sim_phone_room = 1 << 30; sim_run(1000);
    fr_dump(0);
    /* my_info, deviceuiConfig, own node_info, metadata, 8 channels, 10 config, 13 moduleConfig, B, complete */
    CHECK(sim_nfr == 4 + 8 + 10 + 13 + 1 + 1);
    m = tpb_sub(fr(0), 3);
    CHECK(tpb_u(m, 1) == A && tpb_u(m, 11) == 30200 && tpb_u(m, 15) == 2 && tpb_str(m, 13, "blackdeck"));
    CHECK(fr(1).n == 3 && !memcmp(fr(1).p, "\x8a\x01\x00", 3));       /* an empty DeviceUIConfig */
    m = tpb_sub(fr(2), 4); s = tpb_sub(m, 2);
    CHECK(tpb_u(m, 1) == A && tpb_str(s, 1, "!12131415") && tpb_str(s, 2, "Node A") && tpb_str(s, 3, "NA") && tpb_u(s, 5) == 50);
    CHECK(tpb_sub(s, 8).n == 32 && !memcmp(tpb_sub(s, 8).p, I(0)->self.x_pub, 32) && tpb_u(m, 10) == 1 && !tpb_has(m, 9));
    m = tpb_sub(fr(3), 13);
    CHECK(tpb_str(m, 1, "2.7.27.blackdeck") && tpb_u(m, 9) == 50 && tpb_u(m, 11) == 1 && tpb_u(m, 5) == 1 && tpb_u(m, 2) == 24);
    /* channels: 0 primary (default key as the 1-byte shorthand), 1 secondary "side", 2..7 disabled */
    for (int i = 0; i < 8; i++) {
        m = tpb_sub(fr(4 + i), 10); s = tpb_sub(m, 2);
        CHECK(fr_kind(4 + i) == 10 && (int)tpb_u(m, 1) == i && s.p && (int)tpb_u(m, 3) == (i == 0 ? 1 : i == 1 ? 2 : 0));
        if (i == 0) CHECK(tpb_sub(s, 2).n == 1 && tpb_sub(s, 2).p[0] == 1 && !tpb_has(s, 3) && tpb_u(tpb_sub(s, 7), 1) == 13);
        if (i == 1) CHECK(tpb_sub(s, 2).n == 16 && !memcmp(tpb_sub(s, 2).p, side, 16) && tpb_str(s, 3, "side") && tpb_u(tpb_sub(s, 7), 1) == 32);
        if (i > 1) CHECK(s.n == 0);
    }
    /* every Config section in order, every ModuleConfig section in order, even when empty */
    for (int i = 0; i < 10; i++) { m = tpb_sub(fr(12 + i), 5); CHECK(fr_kind(12 + i) == 5 && m.n >= 2 && tpb_first(m) == i + 1); }
    for (int i = 0; i < 13; i++) { m = tpb_sub(fr(22 + i), 9); CHECK(fr_kind(22 + i) == 9 && m.n >= 2 && tpb_first(m) == i + 1); }
    s = tpb_sub(tpb_sub(fr(12 + 5), 5), 6);                           /* LoRa: preset LongFast (0), EU_868 = 3 */
    CHECK(tpb_u(s, 1) == 1 && !tpb_has(s, 2) && tpb_u(s, 7) == 3 && tpb_u(s, 8) == 3 && tpb_u(s, 9) == 1 && tpb_u(s, 10) == 20);
    s = tpb_sub(tpb_sub(fr(12 + 0), 5), 1);
    CHECK(!tpb_has(s, 1) && tpb_u(s, 7) == 10800);                    /* device: role CLIENT (0, not encoded) */
    s = tpb_sub(tpb_sub(fr(12 + 7), 5), 8);
    CHECK(tpb_sub(s, 1).n == 32 && !memcmp(tpb_sub(s, 1).p, I(0)->self.x_pub, 32) && !tpb_has(s, 2));   /* no private key */
    s = tpb_sub(tpb_sub(fr(22), 9), 1);
    CHECK(!tpb_has(s, 1) && tpb_str(s, 2, "mqtt.meshtastic.org") && tpb_str(s, 8, "msh") && !tpb_has(s, 4));
    /* the other node, then the end marker with our nonce */
    m = tpb_sub(fr(35), 4); s = tpb_sub(m, 2);
    CHECK(fr_kind(35) == 4 && tpb_u(m, 1) == B && tpb_str(s, 1, "!22232425") && tpb_str(s, 2, "Node B") && tpb_str(s, 3, "NB"));
    CHECK(tpb_sub(s, 8).n == 32 && !memcmp(tpb_sub(s, 8).p, I(1)->self.x_pub, 32) && tpb_has(m, 9) && tpb_u(m, 9) == 0);
    CHECK(tpb_has(m, 4) && tpb_u(m, 4) == 0x40a00000 && tpb_u(m, 5) > 1700000000u);   /* snr 5.0, last heard */
    CHECK(fr_kind(36) == 7 && tpb_u(fr(36), 7) == 0x1234);

    /* config only (nonce 69420): no other nodes; nodes only (69421): our node, the others, the end */
    int f0 = sim_nfr;
    phone_want_config(69420); sim_run(500);
    CHECK(sim_nfr == f0 + 36 && fr_kind(f0) == 3 && fr_kind(f0 + 34) == 9 && fr_kind(f0 + 35) == 7 && tpb_u(fr(f0 + 35), 7) == 69420);
    f0 = sim_nfr;
    phone_want_config(69421); sim_run(500);
    CHECK(sim_nfr == f0 + 3 && fr_kind(f0) == 4 && fr_kind(f0 + 1) == 4 && tpb_u(tpb_sub(fr(f0 + 1), 4), 1) == B && tpb_u(fr(f0 + 2), 7) == 69421);

    /* heartbeat -> queueStatus; nothing else moves; garbage and unknown variants are ignored */
    f0 = sim_nfr;
    phone_send((const uint8_t *)"\x3a\x00", 2); sim_run(300);
    m = tpb_sub(fr(f0), 11);
    CHECK(sim_nfr == f0 + 1 && fr_kind(f0) == 11 && tpb_u(m, 3) == 8 && tpb_u(m, 2) == 8 && !tpb_has(m, 1));
    sim_phone_tx((const uint8_t *)"\xff\xff\xff", 3); sim_phone_tx((const uint8_t *)"\x18", 1);   /* not protobuf */
    phone_send((const uint8_t *)"\x2a\x02\x08\x01", 4); sim_phone_tx((const uint8_t *)"\x0a\x03\x15\x01", 4);
    sim_run(500);
    CHECK(sim_nfr == f0 + 1);
}

/* ------------------------------------------------------------------ packets both ways */
static void t_phone_packets(uint32_t A, uint32_t B)
{
    uint8_t p[256];
    tpb_t mp, d;
    int f0 = sim_nfr, i, ev0 = sim_nev;
    sim_ev_t *e;

    /* a text from the app to everyone: on air as ours with the app's id, in our own chat as outgoing, accepted
     * with a queueStatus; B's relay is the implicit ACK, reported to the app as a ROUTING packet from ourselves */
    phone_packet(MESH_BROADCAST, 0x7001, 0, 1, "from phone", 10, true, false, 3);
    sim_run(15000);
    e = find_id(0, A, 0x7001);
    CHECK(e && rd32(e->pkt) == MESH_BROADCAST && e->pkt[13] == 0x08 && e->pkt[12] == (3 | 3 << 5) && ev_plain(e, p) == 16 && !memcmp(p, "\x08\x01\x12\x0a" "from phone\x48\x00", 16));
    CHECK(I(1)->nmsg == 1 && !strcmp(I(1)->msgs[0].text, "from phone") && I(1)->msgs[0].from == A);
    CHECK(I(0)->nmsg == 1 && I(0)->msgs[0].id == 0x7001 && I(0)->msgs[0].to == MESH_BROADCAST &&
          (I(0)->msgs[0].flags & MSG_OUT) && !(I(0)->msgs[0].flags & MSG_DM) && !strcmp(I(0)->msgs[0].text, "from phone"));
    i = fr_status(f0, 0x7001);
    CHECK(i == f0 && !tpb_has(tpb_sub(fr(i), 11), 1) && tpb_u(tpb_sub(fr(i), 11), 3) == 8);
    i = fr_packet(f0, A, 5, 0x7001);
    mp = tpb_sub(fr(i < 0 ? 0 : i), 2); d = tpb_sub(mp, 4);
    CHECK(i > f0 && tpb_u(mp, 2) == A && tpb_sub(d, 2).n == 2 && !memcmp(tpb_sub(d, 2).p, "\x18\x00", 2) && sim_acked(0, 0x7001) == 1);
    /* the app repeats the packet (same id): not sent twice */
    int ntx = sim_count_tx(0, A, 0x7001);
    phone_packet(MESH_BROADCAST, 0x7001, 0, 1, "from phone", 10, true, false, 3);
    sim_run(3000);
    CHECK(sim_count_tx(0, A, 0x7001) == ntx && I(0)->nmsg == 1);

    /* a DM from the app: PKI (B's key is known); B's ACK comes back to the app as a packet from B with the
     * signal figures; no hop limit given with want_ack means ours */
    f0 = sim_nfr;
    phone_packet(B, 0x7002, 0, 1, "dm from phone", 13, true, false, 0);
    sim_run(15000);
    e = find_id(0, A, 0x7002);
    CHECK(e && rd32(e->pkt) == B && e->pkt[13] == 0 && e->pkt[12] == (3 | 8 | 3 << 5) && e->len == 16 + 19 + 12);
    CHECK(I(1)->nmsg == 2 && !strcmp(I(1)->msgs[1].text, "dm from phone") && (I(1)->msgs[1].flags & MSG_DM));
    CHECK(I(0)->nmsg == 2 && I(0)->msgs[1].id == 0x7002 && (I(0)->msgs[1].flags & MSG_OUT) && (I(0)->msgs[1].flags & MSG_DM) && I(0)->msgs[1].to == B);
    i = fr_packet(f0, B, 5, 0x7002);
    mp = tpb_sub(fr(i < 0 ? 0 : i), 2); d = tpb_sub(mp, 4);
    CHECK(i > f0 && fr_status(f0, 0x7002) == f0 && tpb_u(mp, 2) == A && !memcmp(tpb_sub(d, 2).p, "\x18\x00", 2) && sim_acked(0, 0x7002) == 1);
    CHECK(tpb_u(mp, 8) == 0x40a00000 && (int32_t)tpb_u(mp, 12) == -90 && tpb_u(mp, 15) == 2 && tpb_u(mp, 9) == 2 && tpb_u(mp, 21) == 1);
    CHECK(tpb_u(mp, 7) > 1700000000u && tpb_u(mp, 19) == (B & 0xFF));

    /* a packet we cannot send (no such channel): refused in the queueStatus and with a NAK from ourselves */
    f0 = sim_nfr; ev0 = sim_nev;
    phone_packet(MESH_BROADCAST, 0x7003, 5, 1, "nowhere", 7, true, false, 3);
    sim_run(2000);
    i = fr_packet(f0, A, 5, 0x7003);
    d = tpb_sub(tpb_sub(fr(i < 0 ? 0 : i), 2), 4);
    CHECK(sim_nev == ev0 && fr_status(f0, 0x7003) == f0 && tpb_u(tpb_sub(fr(f0), 11), 1) == 6 && i > f0 && !memcmp(tpb_sub(d, 2).p, "\x18\x06", 2) && I(0)->nmsg == 2);

    /* other ports go out too, with the extra Data fields the app set (reply_id, emoji); want_response travels */
    f0 = sim_nfr;
    {
        static const uint8_t tr[] = { 0x0a, 0x1d, 0x15, 0xff, 0xff, 0xff, 0xff, 0x18, 0x01, 0x22, 0x0f, 0x08, 0x01, 0x12, 0x01, 0x21,
                                      0x3d, 0x01, 0x70, 0x00, 0x00, 0x45, 0x01, 0x00, 0x00, 0x00, 0x35, 0x04, 0x70, 0x00, 0x00 };
        phone_send(tr, sizeof tr);                                   /* a tapback on channel 1: reply_id 0x7001, emoji 1 */
    }
    sim_run(5000);
    e = find_id(0, A, 0x7004);
    sim_select(0);
    CHECK(e && e->pkt[13] == (uint8_t)mt_test_chan_hash(1) && e->pkt[12] == 0);    /* no want_ack, no hop limit: zero hops */
    if (e) {
        uint8_t k[32];
        int n = e->len - 16, kl = mt_test_chan_key(1, k);
        memcpy(p, e->pkt + 16, (size_t)n); ctr(k, kl, A, 0x7004, p, n);
        CHECK(n == 17 && !memcmp(p, "\x08\x01\x12\x01\x21\x3d\x01\x70\x00\x00\x45\x01\x00\x00\x00\x48\x00", 17));
        dump("Data", p, n);
    }
    CHECK(I(1)->nmsg == 3 && I(1)->msgs[2].chan == 1);

    /* mesh -> app: a broadcast from B on the secondary channel, and a PKI DM */
    f0 = sim_nfr;
    uint32_t id = send_from(1, MESH_BROADCAST, 1, "to all");
    sim_run(8000);
    i = fr_packet(f0, B, 1, 0);
    mp = tpb_sub(fr(i < 0 ? 0 : i), 2); d = tpb_sub(mp, 4);
    CHECK(i >= f0 && tpb_u(mp, 2) == MESH_BROADCAST && tpb_u(mp, 6) == id && tpb_u(mp, 3) == 1 && tpb_str(d, 2, "to all") && tpb_has(d, 9));
    CHECK(tpb_u(mp, 15) == 3 && tpb_u(mp, 9) == 3 && !tpb_has(mp, 17) && !tpb_has(mp, 14) && (int32_t)tpb_u(mp, 12) == -90);
    f0 = sim_nfr;
    id = send_from(1, A, 0, "pki to the deck");
    sim_run(12000);
    i = fr_packet(f0, B, 1, 0);
    mp = tpb_sub(fr(i < 0 ? 0 : i), 2); d = tpb_sub(mp, 4);
    CHECK(i >= f0 && tpb_u(mp, 2) == A && tpb_u(mp, 6) == id && tpb_str(d, 2, "pki to the deck") && tpb_u(mp, 17) == 1 && tpb_u(mp, 10) == 1);
    CHECK(tpb_sub(mp, 16).n == 32 && !memcmp(tpb_sub(mp, 16).p, I(1)->self.x_pub, 32) && sim_acked(1, id) == 1);

    /* a text typed on the device: the app gets a copy, from us, with the packet id */
    f0 = sim_nfr;
    id = send_from(0, MESH_BROADCAST, 0, "typed on the deck");
    sim_run(8000);
    i = fr_packet(f0, A, 1, 0);
    mp = tpb_sub(fr(i < 0 ? 0 : i), 2);
    CHECK(id && i == f0 && tpb_u(mp, 2) == MESH_BROADCAST && tpb_u(mp, 6) == id && tpb_str(tpb_sub(mp, 4), 2, "typed on the deck") && !tpb_has(mp, 12));
    CHECK(fr_packet(f0, A, 5, id) > f0);                              /* and the implicit ACK of B's relay */
    fr_dump(0);
}

/* ------------------------------------------------------------------ admin */
static void t_phone_admin(uint32_t A, uint32_t B)
{
    tpb_t a, s, d;
    int f0 = sim_nfr, at, i;
    uint8_t m[128], cs[64];
    int n, k;

    /* requests: owner, channel 1 (asked as 2), LoRa config (type 5), MQTT module config (type 0), metadata */
    phone_admin_v(A, 0x7101, 3, 1, true);
    phone_admin_v(A, 0x7102, 1, 2, true);
    phone_admin_v(A, 0x7103, 5, 5, true);
    phone_admin_v(A, 0x7104, 7, 0, true);
    phone_admin_v(A, 0x7105, 12, 1, true);
    sim_run(1000);
    a = admin_answer(f0, A, 0x7101, &at); s = tpb_sub(a, 4);
    CHECK(a.p && fr_status(f0, 0x7101) == f0 && at == f0 + 1 && tpb_str(s, 2, "Node A") && tpb_str(s, 3, "NA") && tpb_str(s, 1, "!12131415"));
    a = admin_answer(f0, A, 0x7102, &at); s = tpb_sub(a, 2);
    CHECK(a.p && tpb_u(s, 1) == 1 && tpb_u(s, 3) == 2 && tpb_str(tpb_sub(s, 2), 3, "side"));
    a = admin_answer(f0, A, 0x7103, &at); s = tpb_sub(tpb_sub(a, 6), 6);
    CHECK(a.p && tpb_u(s, 7) == 3 && tpb_u(s, 8) == 3 && tpb_u(s, 1) == 1);
    a = admin_answer(f0, A, 0x7104, &at); s = tpb_sub(tpb_sub(a, 8), 1);
    CHECK(a.p && tpb_str(s, 2, "mqtt.meshtastic.org"));
    a = admin_answer(f0, A, 0x7105, &at); s = tpb_sub(a, 13);
    CHECK(a.p && tpb_str(s, 1, "2.7.27.blackdeck") && fr_packet(f0, A, 5, 0) < 0);   /* answered: no separate ACK */
    CHECK(sim_nev == sim_nev && find_id(0, A, 0x7101) == NULL);       /* nothing of this goes on air */

    /* a request nobody answers -> NO_RESPONSE; a command we do not have -> plain ACK; out of range -> NO_RESPONSE */
    f0 = sim_nfr;
    phone_admin_v(A, 0x7106, 14, 1, true);                           /* get_ringtone_request */
    phone_admin_v(A, 0x7107, 97, 5, false);                          /* reboot_seconds */
    phone_admin_v(A, 0x7108, 1, 9, true);                            /* channel 8 of 0..7 */
    sim_run(1000);
    i = fr_packet(f0, A, 5, 0x7106); d = tpb_sub(tpb_sub(fr(i < 0 ? 0 : i), 2), 4);
    CHECK(i > f0 && !memcmp(tpb_sub(d, 2).p, "\x18\x08", 2));
    i = fr_packet(f0, A, 5, 0x7107); d = tpb_sub(tpb_sub(fr(i < 0 ? 0 : i), 2), 4);
    CHECK(i > f0 && !memcmp(tpb_sub(d, 2).p, "\x18\x00", 2) && I(0)->nrestart == 0);
    i = fr_packet(f0, A, 5, 0x7108); d = tpb_sub(tpb_sub(fr(i < 0 ? 0 : i), 2), 4);
    CHECK(i > f0 && !memcmp(tpb_sub(d, 2).p, "\x18\x08", 2));

    /* owner: long name -> device name, short name; saved and announced, no restart */
    f0 = sim_nfr;
    int ev0 = sim_nev;
    n = put_bytes(m, 2, "Renamed deck with a long name", 29); n += put_bytes(m + n, 3, "RN", 2);
    phone_admin_b(A, 0x7110, 32, m, n);
    sim_run(3000);
    sim_select(0);
    CHECK(!strcmp(cfg.devname, "Renamed deck wi") && !strcmp(mcfg.short_name, "RN") && sim_cfg_saves == 1 && I(0)->ncfgsave == 1 && I(0)->nrestart == 0);
    CHECK(sim_nev > ev0 && rd32(sim_ev[ev0].pkt) == MESH_BROADCAST && fr_packet(f0, A, 5, 0x7110) > f0);

    /* a transaction: third channel + LoRa (MediumFast = 4, EU_868 = 3, 5 hops, 10 dBm); applied at the commit
     * by saving and restarting, once; the session goes on */
    f0 = sim_nfr;
    k = put_bytes(cs, 2, "0123456789abcdef0123456789abcdef", 32); k += put_bytes(cs + k, 3, "third", 5);
    n = 0; m[n++] = 0x08; m[n++] = 2; n += put_bytes(m + n, 2, cs, k); m[n++] = 0x18; m[n++] = 2;
    phone_admin_v(A, 0x7111, 64, 1, false);
    phone_admin_b(A, 0x7112, 33, m, n);
    sim_run(3000);
    CHECK(I(0)->nrestart == 0);                                      /* not before the commit */
    {
        static const uint8_t lora[] = { 0x32, 0x0a, 0x08, 0x01, 0x10, 0x04, 0x38, 0x03, 0x40, 0x05, 0x50, 0x0a };
        phone_admin_b(A, 0x7113, 34, lora, sizeof lora);
    }
    phone_admin_v(A, 0x7114, 65, 1, false);
    sim_run(2000);
    sim_select(0);
    CHECK(I(0)->nrestart == 1 && I(0)->ncfgsave == 2 && mcfg.mt_nchan == 3 && !strcmp(mcfg.mt_chan[2].name, "third") && mcfg.mt_chan[2].psk_len == 32 && mcfg.mt_chan[2].psk[31] == 'f');
    CHECK(!strcmp(mt_preset_name(mcfg.mt_preset), "MediumFast") && mcfg.region == 1 && mcfg.hop_limit == 5 && mcfg.power_dbm == 10);
    CHECK(fr_packet(f0, A, 5, 0x7112) > 0 && fr_packet(f0, A, 5, 0x7113) > 0 && fr_packet(f0, A, 5, 0x7114) > 0);
    f0 = sim_nfr;
    phone_admin_v(A, 0x7115, 5, 5, true);                            /* the app reads back what it set */
    phone_send((const uint8_t *)"\x3a\x00", 2);
    sim_run(1000);
    a = admin_answer(f0, A, 0x7115, &at); s = tpb_sub(tpb_sub(a, 6), 6);
    CHECK(a.p && tpb_u(s, 2) == 4 && tpb_u(s, 8) == 5 && tpb_u(s, 10) == 10 && fr_kind(f0) == 11);

    /* what our settings cannot hold is refused with a notification, and nothing changes: a 5th channel, a hole,
     * a 7-byte key, an unknown region, a preset that does not fit the band, removing the primary */
    f0 = sim_nfr;
    n = 0; m[n++] = 0x08; m[n++] = 6; n += put_bytes(m + n, 2, cs, k); m[n++] = 0x18; m[n++] = 2;
    phone_admin_b(A, 0x7120, 33, m, n);
    k = put_bytes(cs, 2, "1234567", 7); k += put_bytes(cs + k, 3, "bad", 3);
    n = 0; m[n++] = 0x08; m[n++] = 3; n += put_bytes(m + n, 2, cs, k); m[n++] = 0x18; m[n++] = 2;
    phone_admin_b(A, 0x7121, 33, m, n);
    phone_admin_b(A, 0x7122, 34, "\x32\x08\x08\x01\x10\x04\x38\x04\x40\x05", 10);       /* region CN */
    phone_admin_b(A, 0x7123, 34, "\x32\x08\x08\x01\x10\x09\x38\x03\x40\x05", 10);       /* LongTurbo (500 kHz) in EU_868 */
    phone_admin_b(A, 0x7124, 33, "\x12\x00", 2);                                         /* channel 0, role DISABLED */
    sim_run(4000);
    int notes = 0;
    for (i = f0; i < sim_nfr; i++) if (fr_kind(i) == 16 && tpb_u(tpb_sub(fr(i), 16), 3) == 30 && tpb_sub(tpb_sub(fr(i), 16), 4).n > 10) notes++;
    sim_select(0);
    CHECK(notes == 5 && I(0)->nrestart == 1 && mcfg.mt_nchan == 3 && mcfg.region == 1 && !strcmp(mt_preset_name(mcfg.mt_preset), "MediumFast"));

    /* removing channel 1 (role DISABLED) outside a transaction: the third moves up; applied after a moment */
    phone_admin_b(A, 0x7125, 33, "\x08\x01\x12\x00", 4);
    sim_run(500);
    CHECK(I(0)->nrestart == 1);
    sim_run(3000);
    sim_select(0);
    CHECK(I(0)->nrestart == 2 && mcfg.mt_nchan == 2 && !strcmp(mcfg.mt_chan[1].name, "third") && mcfg.mt_chan[2].psk_len == 0);
    /* setting the same LoRa values again is not a change */
    phone_admin_b(A, 0x7126, 34, "\x32\x0a\x08\x01\x10\x04\x38\x03\x40\x05\x50\x0a", 12);
    sim_run(4000);
    CHECK(I(0)->nrestart == 2);

    /* favourites */
    phone_admin_v(A, 0x7127, 39, B, false);
    sim_run(500);
    CHECK(sim_find(0, B)->fav == 1 && I(0)->nfav == 1);
    phone_admin_v(A, 0x7128, 39, B, false); phone_admin_v(A, 0x7129, 40, B, false); phone_admin_v(A, 0x712a, 40, 0x12345678, false);
    sim_run(500);
    CHECK(sim_find(0, B)->fav == 0 && I(0)->nfav == 2);
    fr_dump(0);
}

/* ------------------------------------------------------------------ the whole link */
static void t_phone(void)
{
    uint8_t side[16];
    uint32_t A, B, id;
    int f0, i;
    for (int k = 0; k < 16; k++) side[k] = (uint8_t)(0x31 + k);
    sim_reset(2); sim_link(0, 1, true);
    A = sim_id(0); B = sim_id(1);
    set_chan(0, 1, "side", side, 16); set_chan(1, 1, "side", side, 16);
    sim_start_all();
    sim_run(45000);                                                  /* node info both ways */
    CHECK(sim_find(0, B) && sim_find(0, B)->has_key && sim_nfr == 0);

    /* no phone, or a phone that has not asked for the configuration: nothing is sent to it */
    send_from(1, MESH_BROADCAST, 0, "nobody listens");
    sim_run(8000);
    sim_phone = 0; sim_run(2000);
    CHECK(sim_nfr == 0 && I(0)->nmsg == 1);
    I(0)->nmsg = 0; I(1)->nmsg = 0;

    t_phone_handshake(A, B, side);
    sim_nfr = 0;
    t_phone_packets(A, B);
    sim_nfr = 0;
    t_phone_admin(A, B);

    /* back to the preset of node B (LongFast = 0, not encoded), so that the two hear each other again */
    phone_admin_b(A, 0x7130, 34, "\x32\x06\x08\x01\x38\x03\x40\x03", 8);
    sim_run(4000);
    sim_select(0);
    CHECK(I(0)->nrestart == 3 && !strcmp(mt_preset_name(mcfg.mt_preset), "LongFast") && mcfg.hop_limit == 3);

    /* the phone does not read: packets wait, the oldest are dropped, what arrives later is whole and in order */
    sim_nfr = 0; sim_phone_room = 0;
    for (int k = 0; k < 40; k++) {
        char text[120];
        snprintf(text, sizeof text, "%02d %s", k, "filler filler filler filler filler filler filler filler filler filler filler filler");
        send_from(1, MESH_BROADCAST, 0, text);
        sim_run(4000);
    }
    CHECK(sim_nfr == 0);
    sim_phone_room = 1 << 30; sim_run(3000);
    int last = -1, n_text = 0;
    bool ordered = true;
    for (i = 0; i < sim_nfr; i++) {
        tpb_t mp = tpb_sub(fr(i), 2), pl = tpb_sub(tpb_sub(mp, 4), 2);
        if (!mp.p || tpb_u(tpb_sub(mp, 4), 1) != 1) continue;
        int k = (pl.p[0] - '0') * 10 + (pl.p[1] - '0');
        if (k <= last || pl.n != 86) ordered = false;
        last = k; n_text++;
    }
    CHECK(ordered && last == 39 && n_text >= 15 && n_text < 40);

    /* the phone goes away: the session ends; a new phone starts from scratch */
    sim_phone = -1; sim_run(500);
    sim_nfr = 0;
    id = send_from(1, MESH_BROADCAST, 0, "gone");
    sim_run(8000);
    sim_phone = 0; sim_run(2000);
    CHECK(id && sim_nfr == 0);
    f0 = sim_nfr;
    phone_want_config(7); sim_run(1000);
    CHECK(fr_kind(f0) == 3 && fr_kind(sim_nfr - 1) == 7 && tpb_u(fr(sim_nfr - 1), 7) == 7);
    /* ToRadio.disconnect closes it too */
    phone_send((const uint8_t *)"\x20\x01", 2); sim_run(500);
    f0 = sim_nfr;
    send_from(1, MESH_BROADCAST, 0, "after disconnect");
    sim_run(8000);
    CHECK(sim_nfr == f0);
}
