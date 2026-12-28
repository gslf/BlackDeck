/* Scripted tests use deterministic PCM and the simulated clock. */
#include "hal/hal.h"
#include "hal/voice.h"
#include "hal/sim/sim_i.h"
static FILE *fixture, *output;
#ifndef SIM_NO_SDL
#include <SDL.h>
static SDL_AudioDeviceID device;
#endif

bool hal_voice_start(bool record)
{
    if (sim_script) {
        const char *path = getenv("BD_MIC_PCM");
        if (record && path) {
            fixture = fopen(path, "rb");
            return fixture != NULL;
        }
        path = getenv("BD_SPEAKER_PCM");
        if (!record && path) {
            output = fopen(path, "ab");
            return output != NULL;
        }
        return true;
    }
#ifndef SIM_NO_SDL
    SDL_AudioSpec format = { .freq = VOICE_RATE, .format = AUDIO_S16SYS, .channels = 1, .samples = 512 };
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        device = SDL_OpenAudioDevice(NULL, record, &format, NULL, 0);
    if (device) SDL_PauseAudioDevice(device, 0);
    return device != 0;
#else
    return false;
#endif
}

bool hal_voice_read(int16_t *pcm)
{
    if (fixture) {
        size_t n = fread(pcm, sizeof *pcm, VOICE_SAMPLES, fixture);
        memset(pcm+n, 0, (VOICE_SAMPLES-n)*sizeof *pcm);
        hal_sleep(20);
        return !ferror(fixture);
    }
#ifndef SIM_NO_SDL
    if (device) {
        for (int t = 0; t < 500 && SDL_GetQueuedAudioSize(device) < VOICE_SAMPLES * 2; t += 2)
            SDL_Delay(2);
        return SDL_DequeueAudio(device, pcm, VOICE_SAMPLES * 2) == VOICE_SAMPLES * 2;
    }
#endif
    for (int i = 0; i < VOICE_SAMPLES; ++i)
        pcm[i] = (i % 40 - 20) * 400;
    hal_sleep(20);
    return true;
}

bool hal_voice_write(const int16_t *pcm, int n)
{
#ifndef SIM_NO_SDL
    if (device) {
        while (SDL_GetQueuedAudioSize(device) > VOICE_SAMPLES * 4) SDL_Delay(2);
        return SDL_QueueAudio(device, pcm, n * 2) == 0;
    }
#endif
    if (output && fwrite(pcm, sizeof *pcm, n, output) != (size_t)n)
        return false;
    hal_sleep(n * 1000 / VOICE_RATE);
    return true;
}

void hal_voice_stop(void)
{
    if (output) { fclose(output); output = NULL; }
    if (fixture) { fclose(fixture); fixture = NULL; }
#ifndef SIM_NO_SDL
    if (device) SDL_CloseAudioDevice(device);
    device = 0;
#endif
}
