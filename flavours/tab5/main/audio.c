#include "tab5.h"
#include "hal/hal.h"
#include "hal/voice.h"
#include "hal/esp/microphone.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "bsp/esp-bsp.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev_defaults.h"
#include "freertos/queue.h"

static SemaphoreHandle_t audio_lock;
static bool voice_active;

enum { RATE = VOICE_RATE, BLOCK = 256 };
typedef struct { int hz, ms, vol; } tone_t;
static QueueHandle_t tones;

static void play(void *arg)
{
    esp_codec_dev_handle_t speaker = arg;
    int16_t samples[BLOCK * 2];
    tone_t t;
    for (;;) {
        if (xQueueReceive(tones, &t, portMAX_DELAY) != pdTRUE ||
            xSemaphoreTake(audio_lock, 0) != pdTRUE)
            continue;
        int length = RATE * t.ms / 1000;
        for (int pos = 0; pos < length; pos += BLOCK) {
            int n = MIN(BLOCK, length - pos);
            for (int j = 0; j < n; ++j) {
                int i = pos + j, fade = MIN(96, MIN(i, length - i));
                int sign = (i * t.hz * 2 / RATE) & 1 ? 1 : -1;
                samples[2*j] = samples[2*j+1] = sign * t.vol * t.vol * 180 * fade / 96;
            }
            if (esp_codec_dev_write(speaker, samples, n * 4) != ESP_CODEC_DEV_OK)
                break;
        }
        xSemaphoreGive(audio_lock);
    }
}

/* The BSP defaults to 6 x 240 frames and starts at 48 kHz mono. Use
 * one 16 kHz stereo bus for the DAC and ADC from the first DMA frame.
 * Only the bus owner can choose the DMA geometry at channel creation. */
static const audio_codec_data_if_t *audio_bus;
static esp_codec_dev_handle_t output;
static bool playing;

static bool bus_init(void)
{
    i2s_chan_handle_t tx = NULL, rx = NULL;
    i2s_chan_config_t bus = I2S_CHANNEL_DEFAULT_CONFIG(CONFIG_BSP_I2S_NUM, I2S_ROLE_MASTER);
    bus.dma_frame_num = AUDIO_DMA_FRAMES;
    bus.dma_desc_num = AUDIO_DMA_COUNT;
    bus.auto_clear = true;
    i2s_std_config_t fmt = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = BSP_I2S_MCLK, .bclk = BSP_I2S_SCLK, .ws = BSP_I2S_LCLK,
                     .dout = BSP_I2S_DOUT, .din = BSP_I2S_DSIN},
    };
    if (i2s_new_channel(&bus, &tx, &rx) != ESP_OK)
        return false;
    if (i2s_channel_init_std_mode(tx, &fmt) == ESP_OK && i2s_channel_init_std_mode(rx, &fmt) == ESP_OK) {
        audio_codec_i2s_cfg_t cfg = {.port = CONFIG_BSP_I2S_NUM, .rx_handle = rx, .tx_handle = tx};
        audio_bus = audio_codec_new_i2s_data(&cfg);
    }
    if (audio_bus) return true;
    i2s_del_channel(rx);
    i2s_del_channel(tx);
    return false;
}

static esp_codec_dev_handle_t codec_open(bool input)
{
    audio_codec_i2c_cfg_t i2c = {
        .port = BSP_I2C_NUM, .bus_handle = bsp_i2c_get_handle(),
        .addr = input ? ES7210_CODEC_DEFAULT_ADDR : ES8388_CODEC_DEFAULT_ADDR,
    };
    const audio_codec_ctrl_if_t *ctrl = audio_codec_new_i2c_ctrl(&i2c);
    if (!ctrl) return NULL;
    esp_codec_dev_cfg_t cfg = {.data_if = audio_bus};
    const audio_codec_gpio_if_t *gpio = NULL;
    if (input) {
        es7210_codec_cfg_t adc = {.ctrl_if = ctrl};
        cfg.dev_type = ESP_CODEC_DEV_TYPE_IN;
        cfg.codec_if = es7210_codec_new(&adc);
    } else {
        gpio = audio_codec_new_gpio();
        es8388_codec_cfg_t dac = {.ctrl_if = ctrl, .gpio_if = gpio, .pa_pin = BSP_POWER_AMP_IO,
                                 .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
                                 .hw_gain = {.pa_voltage = 5.0, .codec_dac_voltage = 3.3}};
        cfg.dev_type = ESP_CODEC_DEV_TYPE_OUT;
        cfg.codec_if = gpio ? es8388_codec_new(&dac) : NULL;
    }
    esp_codec_dev_handle_t dev = cfg.codec_if ? esp_codec_dev_new(&cfg) : NULL;
    if (!dev) {
        if (cfg.codec_if) audio_codec_delete_codec_if(cfg.codec_if);
        if (gpio) audio_codec_delete_gpio_if(gpio);
        audio_codec_delete_ctrl_if(ctrl);
    }
    return dev;
}

void tab5_audio_init(void)
{
    audio_lock = xSemaphoreCreateMutex();
    if (!audio_lock)
        return;
    if (!bus_init() || bsp_feature_enable(BSP_FEATURE_SPEAKER, true) != ESP_OK)
        return;
    esp_codec_dev_handle_t speaker = codec_open(false);
    esp_codec_dev_sample_info_t fmt = { .sample_rate = RATE, .channel = 2, .bits_per_sample = 16 };
    if (!speaker || esp_codec_dev_open(speaker, &fmt) != ESP_CODEC_DEV_OK)
        return;
    output = speaker;
    esp_codec_dev_set_out_vol(speaker, 65);
    tones = xQueueCreate(4, sizeof(tone_t));
    if (tones && xTaskCreate(play, "tone", 4096, speaker, 3, NULL) != pdPASS) {
        vQueueDelete(tones);
        tones = NULL;
    }
}

void hal_tone(int hz, int ms, int vol)
{
    if (voice_active)
        return;
    tone_t t = { CLAMP(hz, 40, 7000), MIN(ms, 2000), MIN(vol, 10) };
    if (tones && ms > 0 && vol > 0)
        xQueueSend(tones, &t, 0);
}

esp_codec_dev_handle_t board_microphone(void)
{
    return codec_open(true);
}

bool hal_voice_start(bool record)
{
    if (!output || xSemaphoreTake(audio_lock, pdMS_TO_TICKS(500)) != pdTRUE)
        return false;
    if (record && !mic_start(MIC_STEREO_LEFT)) {
        xSemaphoreGive(audio_lock);
        return false;
    }
    playing = !record;
    voice_active = true;
    return true;
}

bool hal_voice_read(int16_t *pcm) { return mic_read(pcm); }

bool hal_voice_write(const int16_t *pcm, int n)
{
    int16_t stereo[VOICE_SAMPLES * 2];
    for (int i = 0; i < n; ++i)
        stereo[2*i] = stereo[2*i+1] = pcm[i];
    return esp_codec_dev_write(output, stereo, n * 4) == ESP_CODEC_DEV_OK;
}

void hal_voice_stop(void)
{
    if (playing) {
        static const int16_t silence[AUDIO_DMA_FRAMES];
        for (int i = 0; i < AUDIO_DMA_COUNT; ++i)
            hal_voice_write(silence, AUDIO_DMA_FRAMES);
        playing = false;
    }
    mic_stop();
    voice_active = false;
    xSemaphoreGive(audio_lock);
}
