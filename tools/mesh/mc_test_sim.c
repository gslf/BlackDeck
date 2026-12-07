/* BlackDeck - MeshCore host tests, part of tools/mesh/mc_test.c (included there,
 * not compiled on its own): the simulated world. Up to four devices, each
 * with its own copy of the module state, joined by radio links that can be cut,
 * an optional stock-like repeater in reach of everybody, a packet dropper and a
 * virtual clock; plus the helpers the tests use to look at the result.
 */

/* ------------------------------------------------------------ simulation */
enum { A, B, C, D };
static mc_state_t saved[STUB_DEVS];
static mc_comp_t saved_comp[STUB_DEVS]; /* the phone link state of each device */
static bool link_up[STUB_DEVS][STUB_DEVS];
static bool rep_on; /* a stock-like repeater in reach of everybody */
static const uint8_t rep_hash[3] = { 0xAB, 0xCD, 0xEF };
static uint32_t rep_seen[64];
static int rep_nseen;
static int drop_from = -2; /* -2 nothing, -1 everything, else: packets sent by that device */
static int drop_type = -1; /* -1 any payload type */
static int drop_count;     /* how many more to drop (0 = no limit) */
static bool drop_limited;

typedef struct {
    int dev, len;
    uint8_t pkt[MESH_PKT_MAX];
} air_t;
static air_t air[256];
static int n_air;
static air_t corpus[96];
static int n_corpus;

/* Switch to device i: save the module state of the current device, load that of i. */
static void use(int i)
{
    if (i == stub_cur())
        return;
    saved[stub_cur()] = mc_state;
    saved_comp[stub_cur()] = mc_comp;
    stub_use(i);
    mc_state = saved[i];
    mc_comp = saved_comp[i];
}

/* The phone link state of a device. Leaves it selected. */
static mc_comp_t *comp_of(int dev)
{
    use(dev);
    return &mc_comp;
}

/* Create device i: identity from a seed of 32 equal bytes, unix clock (0 = none), module started. */
static void dev_init(int i, const char *name, uint8_t seedbyte, uint32_t clock)
{
    static char names[STUB_DEVS][16];
    use(i);
    memset(&stub_dev[i], 0, sizeof stub_dev[i]);
    memset(&mc_state, 0, sizeof mc_state);
    memset(&mcfg, 0, sizeof mcfg);
    memset(&mesh_self, 0, sizeof mesh_self);
    mcfg.mode = MESH_MC;
    mcfg.region = 1;
    mcfg.power_dbm = 22;
    mcfg.mc_nchan = 1;
    memset(mcfg.seed, seedbyte, 32);
    bd_ed25519_keypair(mcfg.seed, mesh_self.ed_pub, mesh_self.ed_prv);
    snprintf(names[i], sizeof names[i], "%s", name);
    mesh_self.name = names[i];
    stub_dev[i].now = clock;
    mesh_mc.start();
    use(i); /* store */
}

/* Wipe the whole simulated world. */
static void sim_reset(void)
{
    stub_use(0);
    memset(stub_dev, 0, sizeof stub_dev);
    memset(saved, 0, sizeof saved);
    memset(&mc_state, 0, sizeof mc_state);
    memset(&mcfg, 0, sizeof mcfg);
    memset(&mesh_self, 0, sizeof mesh_self);
    memset(link_up, 0, sizeof link_up);
    rep_on = false;
    rep_nseen = 0;
    drop_from = -2;
    drop_type = -1;
    drop_limited = false;
    stub_ntx = 0;
    n_air = 0;
    memset(&mc_comp, 0, sizeof mc_comp);     /* no phone anywhere */
    memset(saved_comp, 0, sizeof saved_comp);
    memset(&cfg, 0, sizeof cfg);
    stub_bt_dev = -1;
    stub_bt_room = -1;
    stub_bt_nin = stub_bt_nout = 0;
    stub_cfg_saves = 0;
}

/* Put a packet on the transmit queue on behalf of dev (-1 = the repeater), on air at time due. */
static void txq_push(int dev, const uint8_t *pkt, int len, uint32_t due)
{
    if (stub_ntx == STUB_TXQ) {
        printf("txq full\n");
        abort();
    }
    stub_tx_t *t = &stub_txq[stub_ntx++];
    t->dev = dev;
    t->len = len;
    t->due_ms = due;
    memcpy(t->pkt, pkt, (size_t)len);
}

/* what a stock repeater does with a packet: flood -> append own hash, direct -> next hop only */
static void repeater(const uint8_t *pkt, int len)
{
    uint8_t out[MESH_PKT_MAX];
    uint8_t route = pkt[0] & 3, pl = pkt[1];
    int hsz = (pl >> 6) + 1, cnt = pl & 63, pb = hsz * cnt;
    if (len < 2 + pb + 1)
        return;
    uint32_t h = mc_fnv(pkt + 2 + pb, (size_t)(len - 2 - pb)) ^ (uint32_t)(pkt[0] >> 2);
    for (int i = 0; i < rep_nseen; i++)
        if (rep_seen[i] == h)
            return;
    if (route == RT_FLOOD) {
        if (len + hsz > MESH_PKT_MAX)
            return;
        out[0] = pkt[0];
        out[1] = (uint8_t)((pl & 0xC0) | (cnt + 1));
        memcpy(out + 2, pkt + 2, (size_t)pb);
        memcpy(out + 2 + pb, rep_hash, (size_t)hsz);
        memcpy(out + 2 + pb + hsz, pkt + 2 + pb, (size_t)(len - 2 - pb));
        len += hsz;
    } else if (route == RT_DIRECT && cnt > 0 && !memcmp(pkt + 2, rep_hash, (size_t)hsz)) {
        out[0] = pkt[0];
        out[1] = (uint8_t)((pl & 0xC0) | (cnt - 1));
        memcpy(out + 2, pkt + 2 + hsz, (size_t)(len - 2 - hsz));
        len -= hsz;
    } else
        return;
    rep_seen[rep_nseen++ % 64] = h;
    if (rep_nseen >= 64)
        rep_nseen = 64;
    txq_push(-1, out, len, stub_ms + 60);
}

/* Put every queued packet that is due on air, oldest first: log it, apply the dropper, hand it
 * to every device with a link to the sender and to the repeater. */
static void sim_air(void)
{
    for (;;) {
        int best = -1;
        for (int i = 0; i < stub_ntx; i++)
            if ((int32_t)(stub_ms - stub_txq[i].due_ms) >= 0 &&
                (best < 0 || stub_txq[i].due_ms < stub_txq[best].due_ms))
                best = i;
        if (best < 0)
            return;
        stub_tx_t t = stub_txq[best];
        memmove(&stub_txq[best], &stub_txq[best + 1], sizeof t * (size_t)(stub_ntx - best - 1));
        stub_ntx--;
        if (n_air < 256) {
            air[n_air].dev = t.dev;
            air[n_air].len = t.len;
            memcpy(air[n_air].pkt, t.pkt, (size_t)t.len);
            n_air++;
        }
        if (t.dev >= 0 && n_corpus < 96) {
            corpus[n_corpus].len = t.len;
            memcpy(corpus[n_corpus].pkt, t.pkt, (size_t)t.len);
            n_corpus++;
        }
        bool drop =
            (drop_from == -1 || drop_from == t.dev) && (drop_type < 0 || drop_type == ((t.pkt[0] >> 2) & 15));
        if (drop && drop_limited) {
            if (drop_count > 0)
                drop_count--;
            else
                drop = false;
        }
        if (drop)
            continue;
        for (int j = 0; j < STUB_DEVS; j++) {
            if (j == t.dev || !stub_dev[j].self.name)
                continue;
            if (t.dev >= 0 && !link_up[t.dev][j])
                continue;
            use(j);
            mesh_mc.rx(t.pkt, t.len, -80, 7);
        }
        if (rep_on && t.dev >= 0)
            repeater(t.pkt, t.len);
    }
}

static uint32_t sim_step = 20;
/* Let ms milliseconds of virtual time pass: tick every device, deliver what is due. */
static void run(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += sim_step) {
        stub_ms += sim_step;
        for (int i = 0; i < STUB_DEVS; i++) {
            if (!stub_dev[i].self.name)
                continue;
            use(i);
            mesh_mc.tick(stub_ms);
        }
        sim_air();
    }
}

/* Node id of a device, as the other devices know it. */
static uint32_t node_id(int dev)
{
    return mc_rd32be(stub_dev[dev].self.ed_pub);
}

/* The node list entry device `on` has for device `who` (NULL if none). Leaves `on` selected. */
static mesh_node_t *node_of(int on, int who)
{
    use(on);
    return mesh_node_find(node_id(who));
}

/* The last message delivered on a device, NULL if none. */
static mesh_msg_t *last_msg(int dev)
{
    return stub_dev[dev].n_msgs ? &stub_dev[dev].msgs[stub_dev[dev].n_msgs - 1] : NULL;
}

/* How many times the message id was reported as acked (ok) / failed (!ok) on a device. */
static int acks_for(int dev, uint32_t id, bool ok)
{
    int n = 0;
    for (int i = 0; i < stub_dev[dev].n_acks; i++)
        if (stub_dev[dev].acks[i].id == id && stub_dev[dev].acks[i].ok == ok)
            n++;
    return n;
}
/* packets put on air by `dev` with this header byte since the last sim_reset()/n_air = 0 */
static int air_count(int dev, int hdr)
{
    int n = 0;
    for (int i = 0; i < n_air; i++)
        if (air[i].dev == dev && (hdr < 0 || air[i].pkt[0] == hdr))
            n++;
    return n;
}

/* The last packet put on air by `dev` with this header byte, NULL if none. */
static air_t *air_last(int dev, int hdr)
{
    for (int i = n_air - 1; i >= 0; i--)
        if (air[i].dev == dev && air[i].pkt[0] == hdr)
            return &air[i];
    return NULL;
}

/* Decode a hex string into out; returns the number of bytes. */
static int unhex(const char *s, uint8_t *out)
{
    int n = 0;
    for (; s[0] && s[1]; s += 2) {
        unsigned v;
        sscanf(s, "%2x", &v);
        out[n++] = (uint8_t)v;
    }
    return n;
}
