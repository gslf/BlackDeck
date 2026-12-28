#include "hal/voice.h"
#include "hal/esp/microphone.h"

static esp_codec_dev_handle_t mic;
static bool recording;
static int slots, selected;

bool mic_start(mic_layout_t layout)
{
    if (!mic)
        mic = board_microphone();
    if (!mic || recording)
        return false;

    slots = layout == MIC_ES7210_TDM13 ? 4 : 2;
    selected = 0;
    esp_codec_dev_sample_info_t fmt = { .sample_rate = VOICE_RATE, .channel = slots, .bits_per_sample = 16 };
    if (esp_codec_dev_open(mic, &fmt) != ESP_CODEC_DEV_OK)
        goto fail;
    if (layout == MIC_ES7210_TDM13) {
        /* esp_codec_dev enables TDM automatically only for 3+ enabled ADCs.
         * With only MIC1 and MIC3 connected, explicitly request the four-slot
         * stream after each open, which otherwise resets SDP_INTERFACE2. */
        enum { SDP_INTERFACE2 = 0x12, TDM_I2S = 0x02 };
        if (esp_codec_dev_write_reg(mic, SDP_INTERFACE2, TDM_I2S) != ESP_CODEC_DEV_OK)
            goto fail;
    }
    if (esp_codec_dev_set_in_gain(mic, 30) != ESP_CODEC_DEV_OK)
        goto fail;
    recording = true;
    return true;
fail:
    esp_codec_dev_close(mic);
    return false;
}

bool mic_read(int16_t *pcm)
{
    int16_t input[VOICE_SAMPLES * 4];
    if (!recording || esp_codec_dev_read(mic, input, VOICE_SAMPLES * slots * sizeof *input) != ESP_CODEC_DEV_OK)
        return false;
    if (slots == 4) {
        /* T-Deck order is MIC1, MIC3, MIC2, MIC4. Compare AC ranges, so
         * a stuck input cannot win. Keep one mic unless the other is much
         * stronger, avoiding cancellation or constant channel switching. */
        int span[2];
        for (int ch = 0; ch < 2; ch++) {
            int low = input[ch], high = input[ch];
            for (int i = 1; i < VOICE_SAMPLES; i++) {
                int sample = input[4*i + ch];
                if (sample < low) low = sample;
                if (sample > high) high = sample;
            }
            span[ch] = high - low;
        }
        if (span[1 - selected] > 4 * span[selected])
            selected = 1 - selected;
    }
    for (int i = 0; i < VOICE_SAMPLES; i++)
        pcm[i] = input[slots*i + selected];
    return true;
}

void mic_stop(void)
{
    if (recording)
        esp_codec_dev_close(mic);
    recording = false;
}
