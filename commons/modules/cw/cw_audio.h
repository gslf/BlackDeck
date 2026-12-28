#pragma once
#include "cwtty/engine.h"
#include "cwtty/dsp.h"
#include "cwtty/decoder.h"
#include "cwtty/settings.h"
#include "hal/voice.h"

/* A training target (or a user message) has at most 48 ASCII symbols.
 * Each can have up to 9 elements plus inter-character and word gaps. */
enum { CW_BLOCK = AUDIO_DMA_FRAMES, CW_MESSAGE = 48 };
typedef struct {
    engine_t engine;
    cw_decoder dec;
    int32_t segments[CW_MESSAGE * 20];
    int count, index;
    struct cw_worker *worker;
    bool stopping, failed;
    bool overflow;
} cw_tx;

typedef struct {
    rx_dsp dsp;
    dsp_resampler converter;
    cw_decoder dec;
} cw_rx;

void cw_tx_init(cw_tx *tx, const settings_t *cfg, int volume);
bool cw_play(cw_tx *tx, const settings_t *cfg, const char *text);
void cw_generate(cw_tx *tx, int16_t pcm[CW_BLOCK]);
void cw_rx_init(cw_rx *rx, const settings_t *cfg);
void cw_listen(cw_rx *rx, const int16_t pcm[VOICE_SAMPLES]);
