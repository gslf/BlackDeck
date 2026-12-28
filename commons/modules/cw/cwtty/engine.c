/* CWtty keyer, BlackDeck audio backend. No floating-point work in the
 * per-sample path. Phase runs continuously across marks and DMA blocks. */
#include "engine.h"
#include "util.h"
#include <math.h>
#include <string.h>

enum { TABLE_BITS = 10, TABLE_SIZE = 1 << TABLE_BITS };
static int16_t wave[TABLE_SIZE + 1];

void engine_init(engine_t *e, int mode, int wpm, int hz, int rise_ms, int volume)
{
    memset(e, 0, sizeof *e);
    keyer_init(&e->keyer, mode, (VOICE_RATE * 12 / 10) / clampi(wpm, 5, 80));
    e->increment = (((uint64_t)clampi(hz, 100, 3000) << 32) + VOICE_RATE / 2) / VOICE_RATE;
    e->rise = VOICE_RATE * clampi(rise_ms, 1, 10) / 1000;
    /* Quadratic volume with headroom. Compute the raised cosine just once. */
    volume = clampi(volume, 0, 100);
    float gain = 0.7f * 32767 * volume * volume / 10000;
    for (int i = 0; i <= e->rise; ++i)
        e->ramp[i] = lroundf(gain * .5f * (1 - cosf((float)CW_PI * i / e->rise)));
    if (!wave[TABLE_SIZE / 4])
        for (int i = 0; i < TABLE_SIZE; ++i)
            wave[i] = lroundf(32767 * sinf(2 * (float)CW_PI * i / TABLE_SIZE));
}

void engine_release(engine_t *e)
{
    e->dit = e->dah = e->straight = e->straight_hold = 0;
    e->dit_edge = e->dah_edge = e->straight_edge = 0;
    keyer_reset(&e->keyer);
}

void engine_render(engine_t *e, int16_t *out, int frames, int playback, engine_edge edge, void *ctx)
{
    int mode = e->keyer.mode;
    if (e->straight_edge || (mode == KEYER_BUG && e->dah_edge) ||
        (mode == KEYER_STRAIGHT && (e->dit_edge || e->dah_edge)))
        e->straight_hold = VOICE_RATE * 12 / 1000;

    int manual = e->straight || (mode == KEYER_BUG && e->dah) ||
                 (mode == KEYER_STRAIGHT && (e->dit || e->dah));
    int keying = e->dit || e->dah || e->dit_edge || e->dah_edge ||
                 e->keyer.prev_dit || e->keyer.prev_dah || keyer_busy(&e->keyer);
    if (!keying && !manual && !e->straight_hold && !e->op_state && !playback && !e->env) {
        memset(out, 0, frames * sizeof *out);
        e->phase += frames * e->increment;
        e->clock += frames;
        return;
    }
    for (int i = 0; i < frames; ++i) {
        int k = keying && keyer_tick(&e->keyer, e->dit, e->dah, !i && e->dit_edge, !i && e->dah_edge);
        int op = k || manual || e->straight_hold;
        if (e->straight_hold)
            e->straight_hold--;
        if (op != e->op_state) {
            edge(ctx, e->clock + i, op);
            e->op_state = op;
        }
        if (op || playback)
            e->env += e->env < e->rise;
        else
            e->env -= e->env > 0;
        int idx = e->phase >> (32 - TABLE_BITS);
        int frac = (e->phase >> (32 - TABLE_BITS - 12)) & 4095;
        int sample = wave[idx] + (((wave[idx + 1] - wave[idx]) * frac) >> 12);
        out[i] = (sample * e->ramp[e->env]) >> 15;
        e->phase += e->increment;
    }
    e->clock += frames;
    e->dit_edge = e->dah_edge = e->straight_edge = 0;
}
