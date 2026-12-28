/* CWtty keyer with a fixed-rate mono PCM backend for BlackDeck. */
#ifndef CWTTY_ENGINE_H
#define CWTTY_ENGINE_H

#include <stdint.h>
#include "keyer.h"
#include "hal/voice.h"

typedef struct {
    int dit, dah, straight;
    int dit_edge, dah_edge, straight_edge;
    uint64_t clock;
    keyer_t keyer;
    uint32_t straight_hold;
    int op_state;
    uint32_t phase, increment;
    int env, rise;
    int16_t ramp[VOICE_RATE / 100 + 1];  /* up to 10 ms */
} engine_t;

typedef void (*engine_edge)(void *ctx, uint64_t sample, int on);

void engine_init(engine_t *e, int mode, int wpm, int hz, int rise_ms, int volume);
void engine_render(engine_t *e, int16_t *out, int frames, int playback, engine_edge edge, void *ctx);
void engine_release(engine_t *e);

#endif
