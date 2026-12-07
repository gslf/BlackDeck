/* BlackDeck - T-Deck Plus HAL: sound.
 *
 * Square-wave beeps on the I2S speaker amplifier. hal_tone() only queues a request; a small
 * task synthesises the samples, so the caller never blocks. The I2S clock runs only while a
 * tone plays, which lets the amplifier idle (and the CPU light-sleep) in between. */
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/esp/board.h"

#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define SND_RATE 16000                       /* sample rate in Hz, 16-bit mono */
#define SND_BLOCK 256                        /* samples generated per I2S write */
#define SND_FADE 64                          /* samples of fade-in / fade-out on each tone */
#define TONE_QUEUE_LEN 4                     /* tones that can wait; more are dropped */

/* One queued beep: frequency in Hz, length in ms, volume 1..10. */
typedef struct {
    uint16_t hz, ms;
    uint8_t vol;
} tone_t;

static i2s_chan_handle_t i2s_tx;
static QueueHandle_t tone_queue;             /* NULL when sound is not available */
static volatile bool tone_busy;              /* the tone task is playing right now */

/* Task: wait for a tone, switch the I2S channel on, play it and everything queued behind it,
 * flush with silence and switch the channel off again. */
static void tone_task(void *arg)
{
    static int16_t buf[SND_BLOCK];
    tone_t t;
    for (;;) {
        if (xQueueReceive(tone_queue, &t, portMAX_DELAY) != pdTRUE)
            continue;
        tone_busy = true;
        if (i2s_channel_enable(i2s_tx) != ESP_OK) {
            tone_busy = false;
            continue;
        }
        do {
            int total = SND_RATE * t.ms / 1000;                       /* samples in this tone */
            int amp = t.vol * t.vol * 280;                            /* quadratic volume curve */
            int half = MAX(1, SND_RATE / (2 * MAX(t.hz, 20)));        /* samples per half period */
            size_t wr;
            for (int done = 0; done < total; ) {
                int n = MIN(SND_BLOCK, total - done);
                for (int i = 0; i < n; i++) {
                    int pos = done + i;
                    int env = MIN(MIN(pos, total - pos), SND_FADE);   /* soft edges: no clicks */
                    buf[i] = (int16_t)((((pos / half) & 1) ? amp : -amp) * env / SND_FADE);
                }
                i2s_channel_write(i2s_tx, buf, (size_t)n * 2, &wr, pdMS_TO_TICKS(200));
                done += n;
            }
        } while (xQueueReceive(tone_queue, &t, 0) == pdTRUE);
        memset(buf, 0, sizeof buf);
        size_t wr;
        for (int i = 0; i < 4; i++)           /* push the tail of the tone out of the DMA buffers */
            i2s_channel_write(i2s_tx, buf, sizeof buf, &wr, pdMS_TO_TICKS(200));
        i2s_channel_disable(i2s_tx);          /* amplifier idles when the clock stops */
        tone_busy = false;
    }
}

/* Queue a beep of hz Hz lasting ms milliseconds at volume vol (0 = silent .. 10). Returns at
 * once; the tone is dropped if too many are already waiting. */
void hal_tone(int hz, int ms, int vol)
{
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
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.auto_clear = true;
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
