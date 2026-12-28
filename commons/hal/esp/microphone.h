#pragma once
#include <stdbool.h>
#include "esp_codec_dev.h"

/* Each board supplies its own I2S bus and codec wiring. */
esp_codec_dev_handle_t board_microphone(void);
typedef enum { MIC_STEREO_LEFT, MIC_ES7210_TDM13 } mic_layout_t;
bool mic_start(mic_layout_t layout);
bool mic_read(int16_t *pcm);
void mic_stop(void);
