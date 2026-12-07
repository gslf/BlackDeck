/* BlackDeck - Meshtastic module: when packets go on air, and what we remember about them.
 *
 * - Timing (RadioInterface.cpp): delays are multiples of a contention slot, drawn from a window of
 *   2^CW slots. Own packets: random(0, 2^CW) * slot. Rebroadcasts (role CLIENT): 2 * CWmax * slot +
 *   random(0, 2^CW(snr)) * slot, so that far-away nodes (low SNR) relay first. Retransmission after
 *   2 * airtime + (2^CW + 2 * CWmax + 2^((CWmin + CWmax) / 2)) * slot + 4500 ms.
 * - Duty cycle: nothing is sent once the airtime of the last hour is above the region's allowance.
 * - History (PacketHistory): the last MT_N_HIST (from, id) pairs, to recognise duplicates.
 * - Transmit queue: mesh.h has no way to cancel a queued packet, so packets wait here, where a
 *   duplicate heard meanwhile can still cancel or upgrade them, until 100 ms before they are due.
 * - Reliable delivery (ReliableRouter): want_ack packets are sent up to 3 times until an ACK arrives. */
#include "mesh/meshtastic/mt_i.h"

#define TXQ_HANDOVER_MS 100                  /* packets go to the core this long before they are due */
#define TXQ_STALE_MS    30000                /* a packet the core keeps refusing is dropped this long after */
#define MESH_STAT_AIRTIME 3                  /* mesh_stat(): our airtime in the last hour, ms */
#define HOUR_MS_PER_PCT 36000                /* 1 % of an hour, in ms */

/* ------------------------------------------------------------------ timing, airtime */

/* The contention window exponent for our own packets: map(channelUtil, 0, 100, CWmin, CWmax). */
static int cw_util(void)
{
    return MT_CW_MIN + CLAMP(mesh_chan_util(), 0, 100) * (MT_CW_MAX - MT_CW_MIN) / 100;
}

/* Random delay (ms) before a packet of our own goes on air. */
uint32_t mt_tx_delay(void)
{
    return mt_rnd_below(1u << cw_util()) * mt_s.slot_ms;
}

/* Random delay (ms) before rebroadcasting a packet heard with the given SNR (dB):
 * CW = map(snr, -20, 10, CWmin, CWmax), on top of a fixed 2 * CWmax slots. */
uint32_t mt_relay_delay(int snr)
{
    int cw = (CLAMP(snr, -20, 10) + 20) * (MT_CW_MAX - MT_CW_MIN) / 30 + MT_CW_MIN;
    return 2 * MT_CW_MAX * mt_s.slot_ms + mt_rnd_below(1u << cw) * mt_s.slot_ms;
}

/* How long (ms) to wait for the ACK of a packet of `len` bytes before sending it again. */
static uint32_t retx_delay(int len)
{
    return 2 * mesh_airtime_ms(len) +
           ((1u << cw_util()) + 2 * MT_CW_MAX + (1u << ((MT_CW_MAX + MT_CW_MIN) / 2))) * mt_s.slot_ms +
           MT_PROCESSING_MS;
}

/* The duty cycle limit of the configured region in percent (100 = none); 0 without a region. */
static int duty_pct(void)
{
    return mcfg.region < mesh_n_regions ? mesh_regions[mcfg.region].duty_pct : 0;
}

/* True when our airtime of the last hour is above share_pct % of the region's allowance. */
bool mt_duty_over(int share_pct)
{
    int d = duty_pct();
    if (d >= 100)
        return false;
    /* airtime / 3600000 > d/100 * share/100, without the divisions */
    return (uint64_t)mesh_stat(MESH_STAT_AIRTIME) * 100 >
           (uint64_t)HOUR_MS_PER_PCT * (uint32_t)d * (uint32_t)share_pct;
}

/* ------------------------------------------------------------------ packet history */

/* The history entry of packet (from, id), NULL if we have not seen it (or it has no id). */
mt_hist_t *mt_hist_find(uint32_t from, uint32_t id)
{
    if (!from || !id)
        return NULL;
    for (int i = 0; i < MT_N_HIST; i++) {
        if (mt_s.hist[i].id == id && mt_s.hist[i].from == from)
            return &mt_s.hist[i];
    }
    return NULL;
}

/* Remember a packet, overwriting the oldest entry. `hl` is the hop_limit of this (first) copy. */
mt_hist_t *mt_hist_add(uint32_t from, uint32_t id, uint8_t next_hop, uint8_t hl)
{
    mt_hist_t *e = &mt_s.hist[mt_s.hist_w];
    mt_s.hist_w = (mt_s.hist_w + 1) % MT_N_HIST;
    memset(e, 0, sizeof *e);
    e->from = from;
    e->id = id;
    e->next_hop = next_hop;
    e->hl_high = hl;
    return e;
}

/* ------------------------------------------------------------------ transmit queue */

/* The queued packet (from, id), NULL if it is not (or no longer) waiting. */
mt_txq_t *mt_txq_find(uint32_t from, uint32_t id)
{
    for (int i = 0; i < MT_N_TXQ; i++) {
        if (mt_s.txq[i].used && mt_s.txq[i].id == id && mt_s.txq[i].from == from)
            return &mt_s.txq[i];
    }
    return NULL;
}

/* Drop the queued packet (from, id). True if it was still waiting. */
bool mt_txq_cancel(uint32_t from, uint32_t id)
{
    mt_txq_t *q = mt_txq_find(from, id);
    if (q)
        q->used = 0;
    return q != NULL;
}

/* Queue a complete packet to go on air `delay` ms from now. `relay`: it is a rebroadcast.
 * False if the length is wrong, the duty cycle is used up or the queue is full. */
bool mt_txq_add(const uint8_t *pkt, int len, uint32_t delay, bool relay)
{
    if (len < MT_HDR || len > MESH_PKT_MAX)
        return false;
    if (mt_duty_over(MT_DUTY_FULL))
        return false;                        /* Router::send(): duty cycle limit exceeded */
    for (int i = 0; i < MT_N_TXQ; i++) {
        mt_txq_t *q = &mt_s.txq[i];
        if (q->used)
            continue;
        q->used = 1;
        q->relay = relay;
        q->len = (uint8_t)len;
        q->from = mt_get32(pkt + MT_OFF_FROM);
        q->id = mt_get32(pkt + MT_OFF_ID);
        q->due = hal_ms() + delay;
        memcpy(q->pkt, pkt, (size_t)len);
        return true;
    }
    return false;
}

/* Hand packets to the core shortly before they are due: until then they can still be cancelled. */
void mt_txq_flush(uint32_t now)
{
    for (int i = 0; i < MT_N_TXQ; i++) {
        mt_txq_t *q = &mt_s.txq[i];
        if (!q->used)
            continue;
        int32_t left = (int32_t)(q->due - now);
        if (left > TXQ_HANDOVER_MS)
            continue;                        /* one tick: keeps the slot timing exact */
        /* the core applies the rest of the delay; if it has no room we try again on the next call */
        if (mesh_tx(q->pkt, q->len, left > 0 ? left : 0) || left < -TXQ_STALE_MS)
            q->used = 0;
    }
}

/* ------------------------------------------------------------------ reliable delivery */

/* The pending want_ack packet of ours with this id, NULL if there is none. */
mt_rel_t *mt_rel_find(uint32_t id)
{
    for (int i = 0; i < MT_N_REL; i++) {
        if (mt_s.rel[i].state && mt_s.rel[i].id == id)
            return &mt_s.rel[i];
    }
    return NULL;
}

/* Finish a pending packet: free the entry and report the outcome (ok = acknowledged) if asked to. */
void mt_rel_done(mt_rel_t *r, bool ok)
{
    uint32_t id = r->id;
    bool notify = r->notify;
    r->state = MT_REL_FREE;
    if (notify)
        mesh_acked(id, ok);
}

/* Start waiting for the ACK of a packet just queued. `notify`: report the outcome with mesh_acked().
 * When all entries are taken, one that reports to nobody is dropped first, then one that was already
 * relayed (reported as failed). False if no entry could be freed. */
bool mt_rel_add(const uint8_t *pkt, int len, bool notify)
{
    mt_rel_t *r = NULL;
    for (int i = 0; i < MT_N_REL && !r; i++) {
        if (!mt_s.rel[i].state)
            r = &mt_s.rel[i];
    }
    for (int i = 0; i < MT_N_REL && !r; i++) {
        if (!mt_s.rel[i].notify)
            r = &mt_s.rel[i];                /* drop an ACK retry first */
    }
    for (int i = 0; i < MT_N_REL && !r; i++) {
        if (mt_s.rel[i].state == MT_REL_WAIT) {
            mt_rel_done(&mt_s.rel[i], false);
            r = &mt_s.rel[i];
        }
    }
    if (!r)
        return false;
    r->state = MT_REL_RETX;
    r->tries = MT_RETX_TOTAL - 1;
    r->notify = notify;
    r->len = (uint8_t)len;
    r->to = mt_get32(pkt + MT_OFF_TO);
    r->id = mt_get32(pkt + MT_OFF_ID);
    r->due = hal_ms() + retx_delay(len);
    memcpy(r->pkt, pkt, (size_t)len);
    return true;
}

/* Periodic work: retransmit pending packets whose ACK did not come in time, give up on those that
 * have no tries left or whose destination never confirmed an implicit ACK. */
void mt_rel_tick(uint32_t now)
{
    for (int i = 0; i < MT_N_REL; i++) {
        mt_rel_t *r = &mt_s.rel[i];
        if (!r->state || !mt_due(now, r->due))
            continue;
        if (r->state == MT_REL_WAIT || r->tries == 0) {
            /* ReliableRouter: NAK to the client (a packet in WAIT had its implicit ACK) */
            if (r->state == MT_REL_RETX)
                mt_phone_local_ack(r->id, MT_ERR_MAX_RETRANSMIT);
            mt_rel_done(r, false);
            continue;
        }
        r->tries--;
        r->due = now + retx_delay(r->len);
        if (!mt_txq_find(mt_s.me, r->id))    /* unless the previous copy is still waiting to go out */
            mt_txq_add(r->pkt, r->len, mt_tx_delay(), false);
    }
}
