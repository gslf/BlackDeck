/* BlackDeck - T-Deck Plus HAL: sound.
 *
 * Square-wave beeps on the I2S speaker amplifier. hal_tone() only queues a request; a small
 * task synthesises the samples, so the caller never blocks. The I2S clock runs only while a
 * tone plays, which lets the amplifier idle (and the CPU light-sleep) in between. */
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/voice.h"
#include "hal/esp/microphone.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "flavours/tdeck/board.h"

#include "driver/i2s_std.h"
#include "driver/i2s_tdm.h"
#include "driver/i2c_master.h"
#include "esp_codec_dev_defaults.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static SemaphoreHandle_t audio_lock;
static bool voice_active;

#define SND_RATE VOICE_RATE                       /* sample rate in Hz, 16-bit mono */
#define SND_BLOCK 256                        /* samples generated per I2S write */
#define SND_FADE 64                          /* samples of fade-in / fade-out on each tone */
#define TONE_QUEUE_LEN 4                     /* tones that can wait; more are dropped */

/* One queued beep: frequency in Hz, length in ms, volume 1..10. */
typedef struct {
    uint16_t hz, ms;
    uint8_t vol;
} tone_t;

static i2s_chan_handle_t i2s_tx;

/* Beeps, CW and WAV playback share the same 16-bit mono speaker path. */
static bool speaker_write(const int16_t *pcm, int n)
{
    size_t written = 0, bytes = (size_t)n * sizeof *pcm;
    return i2s_channel_write(i2s_tx, pcm, bytes, &written, 250) == ESP_OK && written == bytes;
}

static QueueHandle_t tone_queue;             /* NULL when sound is not available */
static volatile bool tone_busy;              /* the tone task is playing right now */

/* Task: wait for a tone, switch the I2S channel on, play it and everything queued behind it,
 * flush with silence and switch the channel off again. */
static void tone_task(void *arg)
{
    static int16_t buf[SND_BLOCK];
    tone_t t;
    for (;;) {
        if (xQueueReceive(tone_queue, &t, portMAX_DELAY) != pdTRUE ||
            xSemaphoreTake(audio_lock, 0) != pdTRUE)
            continue;
        tone_busy = true;
        if (i2s_channel_enable(i2s_tx) != ESP_OK) {
            xSemaphoreGive(audio_lock);
            tone_busy = false;
            continue;
        }
        do {
            int total = SND_RATE * t.ms / 1000;                       /* samples in this tone */
            int amp = t.vol * t.vol * 280;                            /* quadratic volume curve */
            int half = MAX(1, SND_RATE / (2 * MAX(t.hz, 20)));        /* samples per half period */
            for (int done = 0; done < total; ) {
                int n = MIN(SND_BLOCK, total - done);
                for (int i = 0; i < n; i++) {
                    int pos = done + i;
                    int env = MIN(MIN(pos, total - pos), SND_FADE);   /* soft edges: no clicks */
                    buf[i] = (int16_t)((((pos / half) & 1) ? amp : -amp) * env / SND_FADE);
                }
                if (!speaker_write(buf, n))
                    break;
                done += n;
            }
        } while (xQueueReceive(tone_queue, &t, 0) == pdTRUE);
        memset(buf, 0, sizeof buf);
        for (int i = 0; i < AUDIO_DMA_COUNT; i++) /* push the tail of the tone out of the DMA buffers */
            speaker_write(buf, AUDIO_DMA_FRAMES);
        i2s_channel_disable(i2s_tx);          /* amplifier idles when the clock stops */
        tone_busy = false;
        xSemaphoreGive(audio_lock);
    }
}

/* Queue a beep of hz Hz lasting ms milliseconds at volume vol (0 = silent .. 10). Returns at
 * once; the tone is dropped if too many are already waiting. */
void hal_tone(int hz, int ms, int vol)
{
    if (voice_active)
        return;
    if (!tone_queue || vol <= 0 || ms <= 0)
        return;
    tone_t t = { (uint16_t)CLAMP(hz, 40, 7000), (uint16_t)MIN(ms, 2000), (uint8_t)MIN(vol, 10) };
    xQueueSend(tone_queue, &t, 0);
}

/* True while the I2S clock is needed (a tone is playing or waiting). Also true when sound
 * never came up, which keeps hal_nap() on the safe side. */
bool board_audio_busy(void)
{
    return tone_queue == NULL || tone_busy || uxQueueMessagesWaiting(tone_queue);
}

/* Create the I2S transmit channel and the tone task. On any failure sound simply stays off. */
void board_audio_init(void)
{
    audio_lock = xSemaphoreCreateMutex();
    if (!audio_lock)
        return;
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.auto_clear = true;
    cc.dma_frame_num = AUDIO_DMA_FRAMES;
    cc.dma_desc_num = AUDIO_DMA_COUNT;
    if (i2s_new_channel(&cc, &i2s_tx, NULL) != ESP_OK)
        return;
    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SND_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = { .mclk = I2S_GPIO_UNUSED, .bclk = PIN_I2S_BCK, .ws = PIN_I2S_WS, .dout = PIN_I2S_DOUT,
                      .din = I2S_GPIO_UNUSED },
    };
    if (i2s_channel_init_std_mode(i2s_tx, &sc) != ESP_OK)
        return;
    tone_queue = xQueueCreate(TONE_QUEUE_LEN, sizeof(tone_t));
    if (tone_queue && xTaskCreate(tone_task, "tone", 3072, NULL, 5, NULL) != pdPASS) {
        vQueueDelete(tone_queue);
        tone_queue = NULL;
    }
}


/* ES7210 input is on a separate I2S bus from the speaker. */
esp_codec_dev_handle_t board_microphone(void)
{
    i2c_master_bus_handle_t bus;
    if (i2c_master_get_bus_handle(I2C_NUM_0, &bus) != ESP_OK)
        return NULL;
    i2s_chan_handle_t rx;
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    /* LilyGO wires MIC1 and MIC3. The ES7210 puts them in slots 0 and
     * 1 of a four-slot Philips TDM frame on the same data pin. */
    cc.dma_frame_num = 160;
    i2s_tdm_config_t fmt = {
        .clk_cfg = I2S_TDM_CLK_DEFAULT_CONFIG(VOICE_RATE),
        .slot_cfg = I2S_TDM_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                        I2S_SLOT_MODE_STEREO, 0x0f),
        .gpio_cfg = { .mclk = 48, .ws = 21, .bclk = 47, .din = 14, .dout = I2S_GPIO_UNUSED },
    };
    fmt.slot_cfg.total_slot = 4;
    if (i2s_new_channel(&cc, NULL, &rx) != ESP_OK)
        return NULL;
    if (i2s_channel_init_tdm_mode(rx, &fmt) != ESP_OK) {
        i2s_del_channel(rx);
        return NULL;
    }
    audio_codec_i2c_cfg_t ic = { .port = I2C_NUM_0, .bus_handle = bus, .addr = ES7210_CODEC_DEFAULT_ADDR };
    audio_codec_i2s_cfg_t is = { .port = I2S_NUM_1, .rx_handle = rx };
    const audio_codec_ctrl_if_t *ctrl = audio_codec_new_i2c_ctrl(&ic);
    const audio_codec_data_if_t *data = audio_codec_new_i2s_data(&is);
    es7210_codec_cfg_t adc = { .ctrl_if = ctrl, .mic_selected = ES7210_SEL_MIC1 | ES7210_SEL_MIC3 };
    const audio_codec_if_t *codec = ctrl ? es7210_codec_new(&adc) : NULL;
    esp_codec_dev_cfg_t cfg = { .dev_type = ESP_CODEC_DEV_TYPE_IN, .codec_if = codec, .data_if = data };
    esp_codec_dev_handle_t dev = data && codec ? esp_codec_dev_new(&cfg) : NULL;
    if (!dev) {
        if (codec) audio_codec_delete_codec_if(codec);
        if (data) audio_codec_delete_data_if(data);
        if (ctrl) audio_codec_delete_ctrl_if(ctrl);
        i2s_del_channel(rx);
    }
    return dev;
}

static bool playing;
bool hal_voice_start(bool record)
{
#ifdef BD_QEMU
    return false;
#endif
    if (!audio_lock || xSemaphoreTake(audio_lock, pdMS_TO_TICKS(500)) != pdTRUE)
        return false;
    if (record ? !mic_start(MIC_ES7210_TDM13) : (!i2s_tx || i2s_channel_enable(i2s_tx) != ESP_OK)) {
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
    return playing && speaker_write(pcm, n);
}

void hal_voice_stop(void)
{
    if (playing) {
        static const int16_t silence[AUDIO_DMA_FRAMES];
        for (int i = 0; i < AUDIO_DMA_COUNT; i++)
            hal_voice_write(silence, AUDIO_DMA_FRAMES);
        i2s_channel_disable(i2s_tx);
        playing = false;
    }
    mic_stop();
    voice_active = false;
    xSemaphoreGive(audio_lock);
}
