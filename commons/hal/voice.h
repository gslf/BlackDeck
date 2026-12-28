#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Mono signed PCM, fixed 20 ms blocks. A session owns the audio hardware. */
enum { VOICE_RATE = 16000, VOICE_SAMPLES = 320, AUDIO_DMA_FRAMES = VOICE_RATE / 200, AUDIO_DMA_COUNT = 4 };
bool hal_voice_start(bool record);
bool hal_voice_read(int16_t *samples);
bool hal_voice_write(const int16_t *samples, int count);
void hal_voice_stop(void);
