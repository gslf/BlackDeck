/* Exercise the full 16 kHz transmit and microphone DSP paths without a sound card. */
#include "modules/cw/cw_audio.h"
#include "modules/cw/cwtty/morse.h"
#include "modules/cw/cwtty/training.h"
#include <assert.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Check the actual paddle path, including attack, release, block boundaries
 * and the silent tail, against an independent double-precision reference. */
static void check_mark(int dah)
{
    settings_t c = {.wpm = 20, .tone_hz = 600, .rise_ms = 5, .keyer_mode = KEYER_IAMBIC_B};
    cw_tx tx;
    cw_tx_init(&tx, &c, 100);
    tx.engine.dit_edge = !dah;
    tx.engine.dah_edge = dah;
    int16_t block[CW_BLOCK];
    const double pi = acos(-1.);
    const int duration = (dah ? 180 : 60) * VOICE_RATE / 1000;
    int rise = c.rise_ms * VOICE_RATE / 1000, peak = 0;
    for (int base = 0; base < duration + rise * 2; base += CW_BLOCK) {
        cw_generate(&tx, block);
        for (int i = 0; i < CW_BLOCK; ++i) {
            int t = base + i;
            int env = t < rise ? t + 1 : t < duration ? rise : rise - (t - duration + 1);
            if (env <= 0) {
                assert(!block[i]);
                continue;
            }
            double gain = .7 * 32767 * .5 * (1 - cos(pi * env / rise));
            double ref = gain * sin(2 * pi * c.tone_hz * t / VOICE_RATE);
            assert(fabs(block[i] - ref) < 4);
            if (abs(block[i]) > peak) peak = abs(block[i]);
        }
    }
    assert(tx.dec.edge_ms == (dah ? 180 : 60) && !tx.engine.op_state);
    assert(peak > 22000 && peak <= 22938);
    printf("%s 600 Hz %.0f ms, peak %d OK\n", dah ? "DAH" : "DIT", tx.dec.edge_ms, peak);
}

static void roundtrip(int wpm, int hz, int noise, const char *message, FILE *record)
{
    settings_t c = {.wpm = wpm,
                    .tone_hz = hz,
                    .rx_freq = 600,
                    .rx_bw = 125,
                    .rx_wpm = wpm,
                    .rx_sens = 6,
                    .rx_afc = 1,
                    .rise_ms = 5,
                    .keyer_mode = KEYER_IAMBIC_B};
    cw_tx tx;
    static cw_rx rx;
    cw_tx_init(&tx, &c, 70);
    cw_rx_init(&rx, &c);
    char text[128] = "";
    int16_t block[VOICE_SAMPLES];
    int tail = 0;
    for (int i = 0; i < 5000 && tail < 100; i++) {
        if (i == 75)
            assert(cw_play(&tx, &c, message));
        for (int j = 0; j < VOICE_SAMPLES; j += CW_BLOCK)
            cw_generate(&tx, block + j);
        for (int j = 0; j < VOICE_SAMPLES; j++)
            block[j] += rand() % (noise * 2 + 1) - noise;
        if (record)
            assert(fwrite(block, sizeof(*block), VOICE_SAMPLES, record) == VOICE_SAMPLES);
        cw_listen(&rx, block);
        dec_token t;
        while (dec_pop(&rx.dec, &t)) {
            assert(strlen(text) + strlen(t.text) < sizeof text);
            strcat(text, t.text);
        }
        if (i >= 75 && tx.index >= tx.count)
            tail++;
    }
    text[strlen(text) - (strlen(text) > 0 && text[strlen(text) - 1] == ' ')] = 0;
    printf("%d WPM %d Hz + noise %d => [%s]\n", wpm, hz, noise, text);
    assert(!strcmp(text, message));
}

int main(int argc, char **argv)
{
    check_mark(0);
    check_mark(1);
    FILE *f = argc == 2 ? fopen(argv[1], "wb") : NULL;
    assert(argc == 1 || f);
    roundtrip(18, 600, 140, "CQ CQ DE IU1ABC 73", f);
    if (f)
        fclose(f);
    roundtrip(12, 620, 180, "SOS 123 TEST", NULL);
    roundtrip(30, 590, 500, "PARIS 599", NULL);
    roundtrip(20, 600, 300, "<SK> <AR>", NULL);
    settings_t c = {.wpm = 18, .train_level = 4, .train_koch = 2, .train_group = 1};
    training_t t = {0};
    stats_t st = {0};
    t.stats = &st;
    assert(training_start(&t, &c) & TRAIN_PLAY);
    assert(!training_replay(&t, &c));
    assert(training_type(&t, &c, 'X') & TRAIN_FAILED);
    training_next(&t, &c);
    assert(training_type(&t, &c, *t.target) & TRAIN_RECORD);
    assert(t.total == 2 && t.correct == 1 && st.dir[0].answers == 2);
    c.train_dir = TRAIN_SEND;
    cw_decoder dec;
    dec_init(&dec, 18);
    training_start(&t, &c);
    dec_token tok = {.kind = TOK_CHAR, .text = "K", .code = "-.-"};
    strcpy(t.target, "K");
    assert(training_sent(&t, &c, &tok, &dec) & TRAIN_RECORD);
    assert(st.dir[1].correct == 1);
    puts("CW training OK");
}
