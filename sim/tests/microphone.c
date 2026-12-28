#include <assert.h>
#include "hal/esp/microphone.h"
#include "hal/voice.h"

static int channels, level[2];
static bool tdm, fail;
void *board_microphone(void) { return &channels; }

int esp_codec_dev_open(void *mic, esp_codec_dev_sample_info_t *fmt)
{
    assert(mic == &channels && !channels);
    assert(fmt->sample_rate == 16000 && fmt->bits_per_sample == 16);
    channels = fmt->channel;
    tdm = false;
    return 0;
}

int esp_codec_dev_write_reg(void *mic, int reg, int value)
{
    assert(channels == 4 && reg == 0x12 && value == 2);
    tdm = true;
    return fail ? -1 : 0;
}

int esp_codec_dev_set_in_gain(void *mic, float gain)
{
    assert(channels && gain == 30);
    return 0;
}

int esp_codec_dev_close(void *mic)
{
    assert(channels);
    channels = 0;
    return 0;
}

int esp_codec_dev_read(void *mic, void *data, int bytes)
{
    assert(bytes == channels * VOICE_SAMPLES * 2);
    int16_t *p = data;
    for (int i = 0; i < VOICE_SAMPLES; i++) {
        for (int c = 0; c < channels; c++) {
            /* The unused slots contain a louder signal to catch routing errors. */
            int amplitude = c < 2 ? level[c] : 32000;
            *p++ = amplitude ? (i & 1 ? amplitude : -amplitude) : 18000;
        }
    }
    return 0;
}

static void check(int first, int second, int expected)
{
    int16_t pcm[VOICE_SAMPLES];
    level[0] = first;
    level[1] = second;
    assert(mic_read(pcm));
    for (int i = 0; i < VOICE_SAMPLES; i++)
        assert(pcm[i] == (i & 1 ? expected : -expected));
}

int main(void)
{
    fail = true;
    assert(!mic_start(MIC_ES7210_TDM13) && !channels);
    fail = false;
    for (int pass = 0; pass < 2; pass++) {
        assert(mic_start(MIC_ES7210_TDM13) && tdm && channels == 4);
        check(1000, 1100, 1000);
        check(0, 1200, 1200);
        check(1400, 1200, 1200);
        check(1300, 0, 1300);
        mic_stop();
    }
    assert(mic_start(MIC_STEREO_LEFT) && !tdm && channels == 2);
    check(25, 30000, 25);
    mic_stop();
    return 0;
}
