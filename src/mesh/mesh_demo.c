/* BlackDeck - mesh core: demo data for the simulator.
 *
 * The simulator has no radio. Its script command "mesh demo" calls mesh_demo(),
 * which fills the node table, the message store and the traceroute result with
 * a ready-made neighbourhood through the same calls a protocol module would
 * make, so the whole MESH interface can be exercised. With the environment
 * variable BD_MESH_BULK=N it also delivers N numbered channel messages, to
 * test a long history. Not built into the firmware. */
#include "mesh/mesh_i.h"
#include "core/sys_i.h"

#ifdef BD_SIM

/* The made-up nodes. Positions are offsets from our own, in units of 1e-4 degrees. */
static const struct {
    uint32_t id;
    const char *name, *tag;
    int dlat, dlon;                          /* 1e-4 degrees north / east of us */
    int rssi, snr, hops;
    int kind;                                /* NODE_* */
} demo_nodes[] = {
    { 0x7c5a1b02, "North Peak",   "NPK",   410, -220,  -71,   9, 0, NODE_REPEATER },
    { 0x33e0a9f1, "Luca T-Deck",  "LUCA",  -90,  160,  -88,   6, 0, NODE_CHAT },
    { 0xa4c81d77, "Mountain Hut", "HUT",   620,  540, -104,  -3, 1, NODE_REPEATER },
    { 0x09b2f3c4, "Marta",        "MRT",  -330, -410, -110,  -8, 2, NODE_CHAT },
    { 0xd1e45a60, "Pass Weather", "WX",    150, -700, -112, -11, 2, NODE_SENSOR },
    { 0x5f77c210, "Harbour",      "HARB", -820,  300, -117, -14, 3, NODE_ROOM },
};

/* Indices in demo_nodes[] of the nodes that get something special. */
enum { DEMO_PEAK = 0, DEMO_WEATHER = 4, DEMO_HARBOUR = 5 };

/* The made-up messages: sender (index in demo_nodes[]), destination and text. */
static const struct {
    int from;
    uint32_t to;                             /* MESH_BROADCAST, or a node id for a direct message */
    const char *text;
} demo_msgs[] = {
    { 0, MESH_BROADCAST, "North Peak repeater is up, 2140 m" },
    { 1, MESH_BROADCAST, "Good morning from the valley" },
    { 3, MESH_BROADCAST, "Anyone going up to the hut today?" },
    { 1, 1, "You there? Direct test from my T-Deck" },
};

/* Packet ids of the bulk messages start above this. */
#define DEMO_BULK_ID 100000u

/* Where the neighbourhood is centred when there is no GPS fix (degrees * 1e7). */
enum { DEMO_LAT_E7 = 458000000, DEMO_LON_E7 = 91000000 };

/* Create the demo nodes around our position, each heard a bit longer ago than the previous one. */
static void demo_add_nodes(void)
{
    int32_t lat = DEMO_LAT_E7, lon = DEMO_LON_E7;

    mesh_my_pos(&lat, &lon, NULL);
    if (!gps.fix) {
        lat = DEMO_LAT_E7;
        lon = DEMO_LON_E7;
    }
    for (int i = 0; i < ARRAY_N(demo_nodes); i++) {
        mesh_node_t *n = mesh_node_get(demo_nodes[i].id);
        bd_strlcpy(n->name, demo_nodes[i].name, sizeof n->name);
        bd_strlcpy(n->tag, demo_nodes[i].tag, sizeof n->tag);
        n->lat_e7 = lat + demo_nodes[i].dlat * 1000;
        n->lon_e7 = lon + demo_nodes[i].dlon * 1000;
        n->has_pos = 1;
        n->has_key = 1;
        n->kind = (uint8_t)demo_nodes[i].kind;
        mesh_node_heard(n, demo_nodes[i].rssi, demo_nodes[i].snr, demo_nodes[i].hops);
        n->heard_ms = hal_ms() - (uint32_t)i * 97000u;
    }
}

/* Give telemetry to the weather station (with environment data) and to the repeater (mains powered). */
static void demo_add_telemetry(void)
{
    mesh_node_t *wx = mesh_node_find(demo_nodes[DEMO_WEATHER].id);
    mesh_node_t *pk = mesh_node_find(demo_nodes[DEMO_PEAK].id);

    if (wx) {
        wx->telem_ms = hal_ms() - 240000u;
        wx->batt_pct = 78;
        wx->batt_mv = 3980;
        wx->chan_util = 9;
        wx->uptime_s = 412000;
        wx->temp_c10 = -23;
        wx->humidity = 71;
        wx->press_hpa = 842;
    }
    if (pk) {
        pk->telem_ms = hal_ms() - 60000u;
        pk->batt_pct = 101;                  /* 101 = powered */
        pk->batt_mv = 4120;
        pk->chan_util = 14;
        pk->air_util = 2;
        pk->uptime_s = 2600000;
    }
}

/* Publish a finished traceroute to the far node, two hops each way. */
static void demo_add_trace(void)
{
    static const uint32_t fwd[2] = { 0x7c5a1b02, 0xa4c81d77 };
    static const uint32_t back[2] = { 0xa4c81d77, 0x7c5a1b02 };
    static const int8_t snr_fwd[3] = { 36, -12, -30 };      /* quarter dB */
    static const int8_t snr_back[3] = { -26, -8, 30 };
    uint32_t to = demo_nodes[DEMO_HARBOUR].id;

    memset(&mesh_trace, 0, sizeof mesh_trace);
    mesh_trace.to = to;
    mesh_trace.when_ms = hal_ms();
    mesh_trace_done(to, fwd, snr_fwd, 2, back, snr_back, 2);
}

/* Deliver the demo messages as if they had just been received. */
static void demo_add_messages(void)
{
    for (int i = 0; i < ARRAY_N(demo_msgs); i++) {
        mesh_msg_t m;
        memset(&m, 0, sizeof m);
        m.from = demo_nodes[demo_msgs[i].from].id;
        m.to = demo_msgs[i].to;
        m.id = 1000u + (uint32_t)i;
        bd_strlcpy(m.text, demo_msgs[i].text, sizeof m.text);
        mesh_deliver(&m);
    }
}

/* Deliver `count` numbered messages on channel 0, from the demo nodes in turn
 * and of varying length, as if they had just been received. */
static void demo_add_bulk(int count)
{
    static const char filler[] = " the quick brown fox jumps over the lazy dog and keeps running up the hill";

    for (int i = 1; i <= count; i++) {
        mesh_msg_t m;
        memset(&m, 0, sizeof m);
        m.from = demo_nodes[i % ARRAY_N(demo_nodes)].id;
        m.to = MESH_BROADCAST;
        m.id = DEMO_BULK_ID + (uint32_t)i;
        /* every third message is a bare number, the others carry 1..74 characters of filler */
        snprintf(m.text, sizeof m.text, "bulk %d of %d%.*s", i, count,
                 i % 3 ? i * 7 % (int)sizeof filler : 0, filler);
        mesh_deliver(&m);
    }
}

/* Simulator: a ready-made neighbourhood to exercise the interface without a radio. */
void mesh_demo(void)
{
    const char *bulk = getenv("BD_MESH_BULK");

    demo_add_nodes();
    demo_add_telemetry();
    demo_add_trace();
    demo_add_messages();
    if (bulk)
        demo_add_bulk(atoi(bulk));
}

#endif /* BD_SIM */
