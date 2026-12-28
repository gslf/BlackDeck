/* Host stub for testing the ESP microphone adapter without an I2S bus. */
#pragma once
#include <stdint.h>
#define ESP_CODEC_DEV_OK 0
typedef void *esp_codec_dev_handle_t;
typedef struct { int sample_rate, channel, bits_per_sample; } esp_codec_dev_sample_info_t;
int esp_codec_dev_open(void *, esp_codec_dev_sample_info_t *);
int esp_codec_dev_write_reg(void *, int, int);
int esp_codec_dev_set_in_gain(void *, float);
int esp_codec_dev_read(void *, void *, int);
int esp_codec_dev_close(void *);
