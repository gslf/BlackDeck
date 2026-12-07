/* BlackDeck - host tests for the Meshtastic module: hostile ToRadio frames from the phone app. A
 * fragment of mt_test.c (included by it after mt_test_phone.c, whose frame builders it uses); called
 * by t_fuzz(), which interleaves these frames with its radio and MQTT inputs. */

/* ------------------------------------------------------------------ fuzzing the link (called by t_fuzz()) */
enum { PH_CORPUS = 16 };
static sim_frame_t ph_corpus[PH_CORPUS];
static int ph_ncorpus;

/* Connect a phone to node i, run the handshake and collect well-formed ToRadio frames to mutate. */
static void fuzz_phone_start(int i, uint32_t self, uint32_t other)
{
    uint8_t m[64], cs[48];
    int n = 0, k;
    sim_phone = i; sim_phone_room = 1 << 30; sim_ntr = 0;
    phone_want_config(1);
    phone_send((const uint8_t *)"\x3a\x00", 2);
    phone_packet(MESH_BROADCAST, 0x7201, 0, 1, "fuzz text", 9, true, false, 3);
    phone_packet(other, 0x7202, 1, 1, "fuzz dm", 7, true, false, 0);
    phone_packet(other, 0x7203, 0, 70, "", 0, false, true, 3);
    phone_admin_v(self, 0x7204, 3, 1, true);
    phone_admin_v(self, 0x7205, 1, 1, true);
    phone_admin_v(self, 0x7206, 5, 5, true);
    phone_admin_v(self, 0x7207, 64, 1, false);
    phone_admin_v(self, 0x7208, 65, 1, false);
    phone_admin_v(self, 0x7209, 39, other, false);
    k = put_bytes(cs, 2, "0123456789abcdef", 16); k += put_bytes(cs + k, 3, "fz", 2);
    m[n++] = 0x08; m[n++] = 1; n += put_bytes(m + n, 2, cs, k); m[n++] = 0x18; m[n++] = 2;
    phone_admin_b(self, 0x720a, 33, m, n);
    phone_admin_b(self, 0x720b, 34, "\x32\x0a\x08\x01\x10\x04\x38\x01\x40\x05\x50\x0a", 12);
    n = put_bytes(m, 2, "Fuzzed", 6); n += put_bytes(m + n, 3, "FZ", 2);
    phone_admin_b(self, 0x720c, 32, m, n);
    ph_ncorpus = sim_ntr < PH_CORPUS ? sim_ntr : PH_CORPUS;
    memcpy(ph_corpus, sim_tr, (size_t)ph_ncorpus * sizeof ph_corpus[0]);
    sim_ntr = 1;                                                     /* only the handshake is really sent */
}

/* Queue one hostile ToRadio frame: noise, a damaged real frame, or a well-formed packet / admin
 * message with random contents. Nothing is queued while the node has not read the earlier ones. */
static bool fuzz_phone(uint32_t self, uint32_t other)
{
    static uint8_t f[SIM_FRAME];
    uint8_t pl[200];
    int len, kind = (int)(sim_rand() % 4);
    if (sim_ntr >= SIM_NTR - 2) return false;
    if (kind == 0) {
        len = (int)(sim_rand() % (SIM_FRAME + 1));
        if (sim_rand() & 3) len &= 63;
        for (int i = 0; i < len; i++) f[i] = (uint8_t)sim_rand();
        sim_phone_tx(f, len);
    } else if (kind == 1) {
        const sim_frame_t *c = &ph_corpus[sim_rand() % (uint32_t)ph_ncorpus];
        len = c->len; memcpy(f, c->d, (size_t)len);
        for (int m = (int)(sim_rand() % 4); m > 0; m--) f[sim_rand() % (uint32_t)len] ^= (uint8_t)(1u << (sim_rand() & 7));
        if (!(sim_rand() & 3)) len = (int)(sim_rand() % (uint32_t)(len + 1));
        sim_phone_tx(f, len);
    } else if (kind == 2) {                                          /* any port, any payload, to anyone */
        static const uint8_t ports[] = { 1, 1, 3, 4, 5, 6, 67, 70 };
        uint32_t r = sim_rand();
        uint32_t to = (r & 3) == 0 ? MESH_BROADCAST : (r & 3) == 1 ? other : (r & 3) == 2 ? self : sim_rand();
        len = (int)(sim_rand() % 200);
        for (int i = 0; i < len; i++) pl[i] = (uint8_t)sim_rand();
        sim_dump_off++;
        phone_packet(to, (r >> 4 & 3) ? sim_rand() : 0, (int)(r >> 8 & 7), ports[r >> 12 & 7], pl, len, r >> 16 & 1, r >> 17 & 1,
                     (int)(r >> 20 & 7));
        sim_dump_off--;
    } else {                                                         /* an admin message: any variant, any value */
        static const uint8_t fields[] = { 1, 3, 5, 7, 12, 32, 33, 34, 35, 39, 40, 64, 65, 97, 101, 200 };
        uint32_t field = fields[sim_rand() & 15];
        len = 0;
        for (int v = 1 + (int)(sim_rand() % 3); v > 0; v--) {
            int n = (int)(sim_rand() % 40);
            uint8_t body[40];
            for (int i = 0; i < n; i++) body[i] = (sim_rand() & 1) ? (uint8_t)sim_rand() : (uint8_t)(sim_rand() % 12);
            if (sim_rand() & 1) len += put_bytes(pl + len, field, body, n);
            else { len += put_v(pl + len, (uint64_t)field << 3); len += put_v(pl + len, (sim_rand() & 1) ? sim_rand() % 12 : sim_rand()); }
            field = fields[sim_rand() & 15];
        }
        sim_dump_off++;
        phone_packet(self, sim_rand(), 0, 6, pl, len, true, sim_rand() & 1, 0);
        sim_dump_off--;
    }
    return true;
}
