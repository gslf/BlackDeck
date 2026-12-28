#include "cw_audio.h"
#include "cwtty/morse.h"
#include <string.h>

void cw_tx_init(cw_tx *tx, const settings_t *c, int volume)
{
    memset(tx, 0, sizeof *tx);
    engine_init(&tx->engine, c->keyer_mode, c->wpm, c->tone_hz, c->rise_ms, volume);
    dec_init(&tx->dec, c->wpm);
}

/* Store signed sample counts. The engine consumes them without UI timing
 * jitter. Manual keying and playback use separate sources in the engine. */
static void segment(void *ctx, int on, double ms)
{
    cw_tx *tx = ctx;
    int samples = (int)(ms * (VOICE_RATE / 1000.) + .5);
    if (tx->count == CW_MESSAGE * 20)
        tx->overflow = true;
    else if (samples > 0)
        tx->segments[tx->count++] = on ? samples : -samples;
}

bool cw_play(cw_tx *tx, const settings_t *c, const char *text)
{
    tx->index = tx->count = 0;
    tx->overflow = false;
    morse_timing(text, c->wpm, c->farnsworth, segment, tx);
    if (tx->overflow)
        tx->count = 0;
    return tx->count > 0;
}

static void edge(void *ctx, uint64_t sample, int on)
{
    cw_tx *tx = ctx;
    dec_key(&tx->dec, on, sample * (1000. / VOICE_RATE));
}

void cw_generate(cw_tx *tx, int16_t pcm[CW_BLOCK])
{
    int pos = 0;
    while (pos < CW_BLOCK) {
        int n = CW_BLOCK - pos, down = 0;
        if (tx->index < tx->count) {
            int32_t *s = &tx->segments[tx->index];
            down = *s > 0;
            int left = down ? *s : -*s;
            if (n > left)
                n = left;
            *s += down ? -n : n;
            if (!*s)
                tx->index++;
        }
        engine_render(&tx->engine, pcm + pos, n, down, edge, tx);
        pos += n;
    }
    if (tx->dec.plen || tx->dec.after_char)
        dec_update(&tx->dec, tx->engine.clock * (1000. / VOICE_RATE));
}

void cw_rx_init(cw_rx *rx, const settings_t *c)
{
    dsp_resampler_init(&rx->converter, VOICE_RATE);
    dsp_init(&rx->dsp, c->rx_freq, c->rx_bw, c->rx_sens);
    rx->dsp.afc = c->rx_afc;
    dec_init(&rx->dec, c->rx_wpm);
    dec_set_speed(&rx->dec, c->rx_wpm, c->rx_lock);
}

void cw_listen(cw_rx *rx, const int16_t pcm[VOICE_SAMPLES])
{
    _Static_assert(VOICE_RATE == 2 * DSP_RATE, "check resampler output size");
    float in[VOICE_SAMPLES], out[VOICE_SAMPLES / 2];
    for (int i = 0; i < VOICE_SAMPLES; ++i)
        in[i] = pcm[i] / 32768.f;
    int n = dsp_resample(&rx->converter, in, VOICE_SAMPLES, out);
    rx_dsp *d = &rx->dsp;
    d->dit_ms = (float)dec_unit_ms(&rx->dec);
    dsp_process(d, out, n);
    dsp_event ev[DSP_MAX_EVENTS];
    int count = dsp_take_events(d, ev, DSP_MAX_EVENTS);
    for (int i = 0; i < count; ++i)
        dec_key(&rx->dec, ev[i].on, ev[i].t_ms);
    /* Give a pending edge time to pass the deglitch filter. */
    dec_update(&rx->dec, dsp_time_ms(d) - 20);
}
