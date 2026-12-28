/* BlackDeck - mesh core: transmit queue, airtime and channel statistics.
 *
 * Protocol modules never talk to the radio directly: they queue packets with
 * mesh_tx() and the core sends them from the periodic tick, one at a time,
 *  - only when the channel is free (listen-before-talk, random back-off), and
 *  - only while the region's duty cycle is respected: our airtime is recorded
 *    per minute over the last hour and a packet waits when sending it would
 *    exceed the allowed share of that hour.
 * The same bookkeeping feeds the figures shown to the user and broadcast as
 * telemetry: channel utilisation (last minute, rx + tx) and our own airtime
 * utilisation (last hour). */
#include "mesh/mesh_i.h"

/* Packets that can wait for transmission at the same time. */
#define TXQ_LEN 6

/* Listen-before-talk: when the channel is busy, try again after
 * BACKOFF_MIN_MS plus a random 0..BACKOFF_RAND_MS-1 ms. */
#define BACKOFF_MIN_MS  120
#define BACKOFF_RAND_MS 400

/* Retry delays: after hitting the duty-cycle limit, and after the radio
 * refused a packet. */
#define DUTY_RETRY_MS 5000
#define SEND_RETRY_MS 200

/* Airtime history: one slot per minute, covering the last hour. */
#define AIR_SLOTS      60
#define AIR_SLOT_MS    60000u
#define HOUR_1PCT_MS   36000u                /* 1 % of an hour */

/* Channel busy history: one slot per 10 s, covering the last minute. */
#define BUSY_SLOTS     6
#define BUSY_SLOT_MS   10000u
#define MINUTE_1PCT_MS 600u                  /* 1 % of a minute */

hal_lora_cfg_t mesh_radio;

/* The transmit queue: unordered slots, the one with the earliest `due` goes first. */
static struct {
    uint8_t  len;                            /* packet length */
    uint8_t  used;                           /* slot holds a packet */
    uint32_t due;                            /* hal_ms() from which it may be sent */
    uint8_t  data[MESH_PKT_MAX];
} txq[TXQ_LEN];

static uint32_t stats[3];                    /* indexed by MESH_STAT_RX / _TX / _RX_ERR */

static uint16_t air_min[AIR_SLOTS];          /* our airtime per minute, ms; ring indexed by minute number */
static uint32_t air_slot;                    /* minute number (hal_ms() / 60000) of the newest slot */

static uint16_t busy_10s[BUSY_SLOTS];        /* channel busy time (rx + tx) per 10 s, ms; ring */
static uint32_t busy_slot;                   /* 10 s period number of the newest slot */

/* Time on air, in ms, of a LoRa packet of `len` bytes with the current radio
 * settings (Semtech's formula: explicit header, CRC on). 0 while the radio is
 * not configured. */
uint32_t mesh_airtime_ms(int len)
{
    if (!mesh_radio.bw_hz || mesh_radio.sf < 5)
        return 0;

    uint64_t tsym_us = ((uint64_t)1000000 << mesh_radio.sf) / mesh_radio.bw_hz;   /* symbol time */
    int de = tsym_us >= 16000;               /* low data rate optimisation: symbols of 16 ms or longer */
    int cr = mesh_radio.cr - 4;              /* coding rate 4/5..4/8 -> 1..4 */

    /* payload symbols: 8, plus ceil((8*len - 4*SF + 28 + 16 [CRC]) / (4*(SF - 2*DE))) * (CR + 4) */
    int num = 8 * len - 4 * mesh_radio.sf + 28 + 16;
    int den = 4 * (mesh_radio.sf - 2 * de);
    int pay = 8 + (num > 0 ? ((num + den - 1) / den) * (cr + 4) : 0);

    /* preamble + 4.25 symbols of sync, counted in quarter symbols; microseconds -> ms */
    return (uint32_t)((tsym_us * (uint64_t)((mesh_radio.preamble + pay) * 4 + 17)) / 4000);
}

/* Advance the channel busy ring to the current 10 s period, clearing the
 * periods that went by, and add `ms` of busy time to it. */
static void busy_add(uint32_t ms)
{
    uint32_t slot = hal_ms() / BUSY_SLOT_MS;

    while (busy_slot != slot) {              /* at most BUSY_SLOTS steps: older periods are all zero anyway */
        busy_slot++;
        if (slot - busy_slot > BUSY_SLOTS)
            busy_slot = slot - BUSY_SLOTS;
        busy_10s[busy_slot % BUSY_SLOTS] = 0;
    }
    busy_10s[slot % BUSY_SLOTS] = (uint16_t)MIN(65535u, busy_10s[slot % BUSY_SLOTS] + ms);
}

/* Percent of the last minute in which the channel was busy (receiving or transmitting). */
int mesh_chan_util(void)
{
    uint32_t sum = 0;

    busy_add(0);                             /* expire old periods */
    for (int i = 0; i < BUSY_SLOTS; i++)
        sum += busy_10s[i];
    return (int)MIN(100u, sum / MINUTE_1PCT_MS);
}

/* Our airtime over the last hour, ms. Call air_roll() first. */
static uint32_t air_used(void)
{
    uint32_t sum = 0;

    for (int i = 0; i < AIR_SLOTS; i++)
        sum += air_min[i];
    return sum;
}

/* Advance the airtime ring to the current minute, clearing the minutes that went by. */
static void air_roll(void)
{
    uint32_t slot = hal_ms() / AIR_SLOT_MS;

    while (air_slot != slot) {               /* at most 60 steps: older minutes are all zero anyway */
        air_slot++;
        if (slot - air_slot > AIR_SLOTS)
            air_slot = slot - AIR_SLOTS;
        air_min[air_slot % AIR_SLOTS] = 0;
    }
}

/* Percent of the last hour we spent transmitting. */
int mesh_air_util(void)
{
    air_roll();
    return (int)MIN(100u, air_used() / HOUR_1PCT_MS);
}

/* Counters for the user interface; `what` is one of MESH_STAT_*:
 * 0 packets received, 1 packets transmitted, 2 receive errors, 3 airtime in the last hour (ms). */
uint32_t mesh_stat(int what)
{
    if (what == MESH_STAT_AIRTIME) {
        air_roll();
        return air_used();
    }
    return what >= 0 && what < 3 ? stats[what] : 0;
}

/* Account for a received packet of `len` bytes. */
void mesh_rx_account(int len)
{
    stats[MESH_STAT_RX]++;
    busy_add(mesh_airtime_ms(len));
}

/* Queue a packet for transmission no earlier than `delay_ms` from now.
 * Returns false when the mesh is off, the length is invalid or the queue is full. */
bool mesh_tx(const uint8_t *pkt, int len, int delay_ms)
{
    if (!mesh_proto() || len < 1 || len > MESH_PKT_MAX)
        return false;
    for (int i = 0; i < TXQ_LEN; i++) {
        if (!txq[i].used) {
            memcpy(txq[i].data, pkt, (size_t)len);
            txq[i].len = (uint8_t)len;
            txq[i].used = 1;
            txq[i].due = hal_ms() + (uint32_t)MAX(delay_ms, 0);
            return true;
        }
    }
    return false;                            /* queue full: the caller's retry logic deals with it */
}

/* Drop everything that is waiting to be transmitted. */
void mesh_txq_clear(void)
{
    memset(txq, 0, sizeof txq);
}

/* Transmit at most one packet: the one that has been due for the longest time.
 * It is postponed when the channel is busy, when it would break the region's
 * duty cycle, or when the radio refuses it. Times are compared as signed
 * differences so that the wrap of hal_ms() does no harm. */
void mesh_tx_pump(uint32_t now)
{
    int best = -1;

    for (int i = 0; i < TXQ_LEN; i++) {
        if (!txq[i].used || (int32_t)(now - txq[i].due) < 0)
            continue;                        /* empty, or not due yet */
        if (best < 0 || (int32_t)(txq[i].due - txq[best].due) < 0)
            best = i;
    }
    if (best < 0)
        return;

    if (hal_lora_busy()) {                   /* someone is talking: back off a random bit */
        txq[best].due = now + BACKOFF_MIN_MS + bd_rand() % BACKOFF_RAND_MS;
        return;
    }

    const mesh_region_t *region = &mesh_regions[mcfg.region];
    uint32_t air = mesh_airtime_ms(txq[best].len);
    air_roll();
    if (region->duty_pct < 100 && air_used() + air > HOUR_1PCT_MS * region->duty_pct) {
        mesh_set_status("duty cycle limit");
        txq[best].due = now + DUTY_RETRY_MS;
        return;
    }

    if (hal_lora_send(txq[best].data, txq[best].len)) {
        air_min[air_slot % AIR_SLOTS] = (uint16_t)MIN(65535u, air_min[air_slot % AIR_SLOTS] + air);
        busy_add(air);
        stats[MESH_STAT_TX]++;
        txq[best].used = 0;
        mesh_set_status("listening");
    } else {
        txq[best].due = now + SEND_RETRY_MS;
    }
}
