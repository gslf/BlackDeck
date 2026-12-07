/* BlackDeck - mesh core: lifecycle and main loop.
 *
 * The protocol-independent half of the mesh: it owns the radio, the node list,
 * the message store and the transmit queue, and drives one protocol module
 * (Meshtastic or MeshCore) through the mesh_proto_t interface of mesh.h.
 * This file starts and stops the network (mesh_init / mesh_restart), runs it
 * (mesh_poll) and holds the small services offered to the protocol modules
 * (clock, position, random numbers, battery, traceroute result). The rest of
 * the core is in the mesh_*.c files listed in mesh_i.h. */
#include <time.h>
#include "mesh/mesh_i.h"
#include "core/sys_i.h"

/* Received packets handled per mesh_poll() call, so a burst cannot stall the input loop. */
#define RX_PER_POLL 4

/* Period of the protocol tick and of the transmit pump. */
#define TICK_MS 100

/* mesh_now() only trusts a clock that was set: later than 2023-11-14 22:13:20 UTC. */
#define CLOCK_VALID_UNIX 1700000000

/* MeshCore timestamps must never go backwards, not even across a reboot with
 * the clock lost. The file mc.ts holds a value above every timestamp sent so
 * far: it is written TS_RESERVE_S ahead of the current one, and again when
 * fewer than TS_MARGIN_S are left, which makes one small write per hour. */
#define TS_FILE      MESH_DIR "/mc.ts"
#define TS_RESERVE_S 3600
#define TS_MARGIN_S  600

/* Traceroute: longest route reported, and the tone that announces the answer. */
enum { TRACE_HOPS_MAX = 8, TRACE_BEEP_HZ = 1320, TRACE_BEEP_MS = 40 };

uint32_t mc_ts_get(void);                    /* MeshCore module: its monotonic timestamp */
void mc_ts_set(uint32_t ts);

static const mesh_proto_t *proto;            /* the running protocol module, NULL when off */
static const char *status = "off";           /* one-line state for the user interface */
static uint32_t last_tick;                   /* hal_ms() of the last periodic tick */
static uint32_t ts_reserved;                 /* content of mc.ts */

mesh_trace_t mesh_trace;

/* ------------------------------------------------------------- services */

/* Unix time, or 0 when the clock has not been set. */
uint32_t mesh_now(void)
{
    time_t t = time(NULL);
    return t > CLOCK_VALID_UNIX ? (uint32_t)t : 0;
}

/* Our position, for the protocol module to broadcast. Returns false (and
 * writes nothing) when sharing is disabled or there is no GPS fix. Each output
 * pointer may be NULL. */
bool mesh_my_pos(int32_t *lat_e7, int32_t *lon_e7, int *alt_m)
{
    if (!mcfg.share_pos || !gps.fix)
        return false;
    if (lat_e7)
        *lat_e7 = (int32_t)(gps.lat * 1e7);
    if (lon_e7)
        *lon_e7 = (int32_t)(gps.lon * 1e7);
    if (alt_m)
        *alt_m = (int)gps.alt;
    return true;
}

/* Fill `buf` with `n` random bytes: hardware entropy mixed with the software generator. */
void mesh_random(uint8_t *buf, size_t n)
{
    hal_entropy(buf, n);
    for (size_t i = 0; i < n; i++)
        buf[i] ^= (uint8_t)bd_rand();
}

/* Our battery charge in percent, -1 when unknown. */
int mesh_batt_pct(void)
{
    return sys_batt_pct();
}

/* Our battery voltage in millivolts. */
int mesh_batt_mv(void)
{
    return hal_batt_mv();
}

/* ----------------------------------------------------------- traceroute */

/* Ask the protocol module to trace the route to node `to`. Returns false when
 * the network cannot do it or the request could not be sent. The answer
 * arrives later in mesh_trace. */
bool mesh_trace_start(uint32_t to)
{
    if (!proto || !proto->trace || !proto->trace(to))
        return false;
    memset(&mesh_trace, 0, sizeof mesh_trace);
    mesh_trace.to = to;
    mesh_trace.when_ms = hal_ms();
    return true;
}

/* The protocol module got the answer to the traceroute towards `to`: publish it
 * in mesh_trace and notify the user. `fwd` / `back` are the `nf` / `nb` nodes
 * crossed on the way out and on the way back; `snr_fwd` / `snr_back` hold the
 * SNR of each link in quarter dB and have one element more than the node lists.
 * Any of the arrays may be NULL. An answer for another destination is ignored. */
void mesh_trace_done(uint32_t to, const uint32_t *fwd, const int8_t *snr_fwd, int nf,
                     const uint32_t *back, const int8_t *snr_back, int nb)
{
    mesh_trace_t *t = &mesh_trace;

    if (to != t->to)
        return;
    nf = CLAMP(nf, 0, TRACE_HOPS_MAX);
    nb = CLAMP(nb, 0, TRACE_HOPS_MAX);
    t->nf = (uint8_t)nf;
    t->nb = (uint8_t)nb;
    t->done = 1;
    for (int i = 0; i < TRACE_HOPS_MAX + 1; i++)
        t->snr_fwd[i] = t->snr_back[i] = INT8_MIN;   /* unknown */
    if (fwd)
        memcpy(t->fwd, fwd, (size_t)nf * 4);
    if (back)
        memcpy(t->back, back, (size_t)nb * 4);
    if (snr_fwd)
        memcpy(t->snr_fwd, snr_fwd, (size_t)nf + 1);     /* one more than the hops: the last link */
    if (snr_back)
        memcpy(t->snr_back, snr_back, (size_t)nb + 1);
    sys_beep(TRACE_BEEP_HZ, TRACE_BEEP_MS);
    ui_toast("route found: %d hop%s", nf + 1, nf ? "s" : "");
}

/* ------------------------------------------------------------ lifecycle */

/* The running protocol module, NULL when the mesh is off or could not start. */
const mesh_proto_t *mesh_proto(void)
{
    return proto;
}

/* One-line state for the user interface: "off", "listening", "no radio", ... */
const char *mesh_status(void)
{
    return status;
}

/* Set the state reported by mesh_status(). */
void mesh_set_status(const char *text)
{
    status = text;
}

/* Stop whatever is running and start again from the current settings (mcfg):
 * save the node table, put the radio to sleep, drop all volatile state, then,
 * if a network and a region are selected, configure the radio, load that
 * network's nodes and messages and start its protocol module. On failure the
 * mesh stays off and mesh_status() says why. */
void mesh_restart(void)
{
    if (proto)
        mesh_nodes_save();
    hal_lora_sleep();
    proto = NULL;
    mesh_txq_clear();
    mesh_msgs_clear();
    mesh_nodes_clear();
    mesh_cfg_fix();

    bt_apply();                               /* the phone-app link follows the selected network */
    if (mcfg.mode == MESH_OFF) {
        status = "off";
        return;
    }
    const mesh_proto_t *p = mcfg.mode == MESH_MC ? &mesh_mc : &mesh_mt;
    if (!mcfg.region) {                      /* region 0 is "UNSET": never transmit */
        status = "choose a region";
        return;
    }
    memset(&mesh_radio, 0, sizeof mesh_radio);
    if (!p->radio(&mesh_radio)) {
        status = "settings outside the band";
        return;
    }
    if (!hal_lora_start(&mesh_radio)) {
        status = "no radio";
        return;
    }
    proto = p;

    /* resume above every timestamp we may have sent before the reboot */
    if (mcfg.mode == MESH_MC) {
        size_t len = 0;
        char *data = fs_read_all(TS_FILE, &len, 8);
        if (data && len == 4) {
            memcpy(&ts_reserved, data, 4);
            mc_ts_set(ts_reserved);
        }
        free(data);
    }

    mesh_nodes_load();
    mesh_log_load();
    status = "listening";
    proto->start();
}

/* Called once at boot: load the settings, derive our identity and start the
 * selected network, if any. */
void mesh_init(void)
{
    mesh_cfg_load();
    mesh_identity_init();
    mesh_msgs_init();
    mesh_restart();
}

/* The mesh main loop, called often from the input loop. Pumps the MQTT
 * gateway, hands the received packets to the protocol module and, ten times a
 * second, runs the protocol tick, the transmit queue and the housekeeping. */
void mesh_poll(void)
{
    static uint8_t pkt[MESH_PKT_MAX + 1];
    uint32_t now = hal_ms();

    mesh_mqtt_pump(now);
    if (!proto)
        return;

    for (int i = 0; i < RX_PER_POLL; i++) {
        int rssi = 0, snr = 0;
        int n = hal_lora_recv(pkt, MESH_PKT_MAX, &rssi, &snr);
        if (n <= 0)
            break;
        mesh_rx_account(n);
        proto->rx(pkt, n, rssi, snr);
    }

    if (now - last_tick >= TICK_MS) {
        last_tick = now;
        proto->tick(now);
        mesh_tx_pump(now);
        mesh_nodes_autosave(now);
        if (mcfg.mode == MESH_MC && mc_ts_get() && mc_ts_get() + TS_MARGIN_S > ts_reserved) {
            ts_reserved = mc_ts_get() + TS_RESERVE_S;   /* written an hour ahead: one small write per hour */
            fs_write_all(TS_FILE, &ts_reserved, 4);
        }
    }
}

/* QEMU test firmware: build the crypto known-answer test (crypto_kat) into the
 * image. Its PC main() is renamed out of the way. */
#ifdef BD_QEMU
#define main kat_main_unused
#include "../../tools/mesh/kat.c"
#endif
