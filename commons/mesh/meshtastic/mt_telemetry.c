/* BlackDeck - Meshtastic module: the TELEMETRY port (telemetry.proto).
 *
 * DeviceTelemetry.cpp: Telemetry { time, device_metrics } is broadcast on the primary channel every
 * 60 min (first one 60 s after start) while channel utilisation < 25 % and airtime < half the duty
 * cycle; requests are answered unless they are multi-hop broadcasts; battery 101 = powered.
 * From other nodes we keep the device metrics and the environment metrics (we have no environment
 * sensors of our own). */
#include "mesh/meshtastic/mt_i.h"

/* Field numbers of the Telemetry message: the time, then one of several variants. */
enum {
    TELEM_TIME = 1,
    TELEM_DEVICE_METRICS = 2,                /* first variant */
    TELEM_ENVIRONMENT_METRICS = 3,
    TELEM_VARIANT_LAST = 11                  /* last variant we know of */
};

/* Field numbers of DeviceMetrics. */
enum { DM_BATTERY_LEVEL = 1, DM_VOLTAGE = 2, DM_CHANNEL_UTIL = 3, DM_AIR_UTIL_TX = 4, DM_UPTIME_SECONDS = 5 };

/* Field numbers of EnvironmentMetrics. */
enum { EM_TEMPERATURE = 1, EM_RELATIVE_HUMIDITY = 2, EM_BAROMETRIC_PRESSURE = 3 };

#define BATT_POWERED 101                     /* battery_level of a node on external power */

/* Interpret the low 32 bits of `bits` as a float. False for NaN and values outside lo..hi. */
static bool f32_in(uint64_t bits, float lo, float hi, float *out)
{
    uint32_t u = (uint32_t)bits;
    float f;
    memcpy(&f, &u, 4);
    if (!(f >= lo && f <= hi))
        return false;
    *out = f;
    return true;
}

/* One field of a DeviceMetrics message from node n. */
static void on_device_metric(mesh_node_t *n, const mt_pbf_t *g)
{
    float v;
    if (g->field == DM_BATTERY_LEVEL && g->wt == MT_WT_VARINT)
        n->batt_pct = (uint8_t)MIN(g->val, (uint64_t)BATT_POWERED);
    else if (g->field == DM_VOLTAGE && g->wt == MT_WT_FIXED32 && f32_in(g->val, 0, 65, &v))
        n->batt_mv = (uint16_t)(v * 1000 + 0.5f);        /* volts -> mV */
    else if (g->field == DM_CHANNEL_UTIL && g->wt == MT_WT_FIXED32 && f32_in(g->val, 0, 100, &v))
        n->chan_util = (uint8_t)(v + 0.5f);
    else if (g->field == DM_AIR_UTIL_TX && g->wt == MT_WT_FIXED32 && f32_in(g->val, 0, 100, &v))
        n->air_util = (uint8_t)(v + 0.5f);
    else if (g->field == DM_UPTIME_SECONDS && g->wt == MT_WT_VARINT)
        n->uptime_s = (uint32_t)g->val;
}

/* One field of an EnvironmentMetrics message from node n. */
static void on_environment_metric(mesh_node_t *n, const mt_pbf_t *g)
{
    float v;
    if (g->field == EM_TEMPERATURE && g->wt == MT_WT_FIXED32 && f32_in(g->val, -300, 3000, &v))
        n->temp_c10 = (int16_t)(v * 10 + (v < 0 ? -0.5f : 0.5f));    /* degrees C -> tenths, rounded */
    else if (g->field == EM_RELATIVE_HUMIDITY && g->wt == MT_WT_FIXED32 && f32_in(g->val, 0, 100, &v))
        n->humidity = (uint8_t)(v + 0.5f);
    else if (g->field == EM_BAROMETRIC_PRESSURE && g->wt == MT_WT_FIXED32 && f32_in(g->val, 0, 65000, &v))
        n->press_hpa = (uint16_t)(v + 0.5f);
}

/* A Telemetry message arrived: store what it holds in node n (n == NULL: only look at it).
 * Returns the variant field number (0 if none / malformed). */
int mt_on_telemetry(mesh_node_t *n, const uint8_t *pl, int plen)
{
    mt_pbr_t r = { pl, pl + plen }, m;
    mt_pbf_t f, g;
    int rc, variant = 0;
    while ((rc = mt_pb_next(&r, &f)) > 0) {
        if (f.wt != MT_WT_BYTES || f.field < TELEM_DEVICE_METRICS || f.field > TELEM_VARIANT_LAST)
            continue;
        variant = (int)f.field;
        if (!n || f.field > TELEM_ENVIRONMENT_METRICS)
            continue;
        m.p = f.data;
        m.end = f.data + f.len;
        while ((rc = mt_pb_next(&m, &g)) > 0) {
            if (f.field == TELEM_DEVICE_METRICS)
                on_device_metric(n, &g);
            else
                on_environment_metric(n, &g);
        }
        if (rc < 0)
            return 0;
        n->telem_ms = hal_ms() ? hal_ms() : 1;   /* 0 means "never" */
    }
    return rc < 0 ? 0 : variant;
}

/* DeviceTelemetryModule::getDeviceTelemetry() / sendTelemetry(): send our device metrics to `to`
 * on channel `chan`. req != NULL: it is a reply to that request, which reached us over req_hops hops. */
bool mt_send_telemetry(uint32_t to, int chan, const mt_hdr_t *req, int req_hops)
{
    uint8_t metrics[32], telem[48];
    mt_pbw_t w = { metrics, 0, sizeof metrics, false }, tw = { telem, 0, sizeof telem, false };
    int pct = mesh_batt_pct(), mv = mesh_batt_mv();
    if (pct >= 0)
        mt_pbw_u(&w, DM_BATTERY_LEVEL, (uint32_t)MIN(pct, BATT_POWERED));
    if (mv > 0)
        mt_pbw_float(&w, DM_VOLTAGE, (float)mv / 1000.0f);
    mt_pbw_float(&w, DM_CHANNEL_UTIL, (float)CLAMP(mesh_chan_util(), 0, 100));
    mt_pbw_float(&w, DM_AIR_UTIL_TX, (float)CLAMP(mesh_air_util(), 0, 100));
    mt_pbw_u(&w, DM_UPTIME_SECONDS, hal_ms() / 1000);
    if (mesh_now())
        mt_pbw_f32(&tw, TELEM_TIME, mesh_now());
    mt_pbw_bytes(&tw, TELEM_DEVICE_METRICS, metrics, (size_t)w.n);
    if (w.ovf || tw.ovf)
        return false;
    mt_out_t o = { .to = to, .port = MT_PORT_TELEMETRY, .payload = telem, .plen = tw.n, .chan = (uint8_t)chan,
                   .hop_limit = mt_cfg_hops() };
    if (req) {
        o.request_id = req->id;
        o.hop_limit = mt_resp_hops(req, req_hops);
        o.want_ack = o.reliable = req->want_ack;
    }
    return mt_tx_data(&o) != 0;
}

/* Periodic work, DeviceTelemetryModule::runOnce(): the telemetry broadcast, when it is due, the
 * user wants it, the channel is quiet and the duty cycle allows it. */
void mt_telemetry_tick(uint32_t now)
{
    if (!mt_due(now, mt_s.tel_next))
        return;
    if (!mcfg.telemetry)
        mt_s.tel_next = now + MT_TELEM_OFF_MS;
    else if (mesh_chan_util() < MT_UTIL_POLITE && !mt_duty_over(MT_DUTY_HALF) &&
             mt_send_telemetry(MESH_BROADCAST, 0, NULL, 0))
        mt_s.tel_next = now + MT_TELEM_EVERY_MS;
    else
        mt_s.tel_next = now + MT_TELEM_RETRY_MS;
}
