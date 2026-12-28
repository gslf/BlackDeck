#include "cw.h"
#include "cw_audio.h"
#include "core/sys_i.h"
#include "hal/hal.h"
#include "modules/capture.h"

void cw_append(cw_session *s, const char *token, int row, int lines)
{
    size_t n = strlen(s->transcript), add = strlen(token);
    bool truncated = n + add >= sizeof s->transcript;
    if (truncated) {
        size_t skip = n + add + 1 - sizeof s->transcript;
        memmove(s->transcript, s->transcript + skip, n + 1 - skip);
        n -= skip;
    }
    memcpy(s->transcript + n, token, add + 1);
    /* Decoder tokens are ASCII. Redraw the history only on scroll. */
    int width = COLS - 4, end = n + add;
    int first = MAX(0, end / width + 1 - lines);
    if (truncated || (first && (int)n / width != end / width)) {
        cw_text(s, row, lines);
        return;
    }
    for (int i = n; i < end; i++)
        tui_char(2 + i % width, row + i / width - first, s->transcript[i], A_NORM);
    tui_char(2 + end % width, row + end / width - first, ' ', A_INV);
}

void cw_text(const cw_session *s, int row, int lines)
{
    int width = COLS - 4, n = strlen(s->transcript);
    int first = MAX(0, n / width + 1 - lines);
    for (int i = 0; i < lines; i++) {
        int pos = (i + first) * width;
        /* Pass one complete line so tui_textn never substitutes an ellipsis. */
        char line[width + 1];
        int used = CLAMP(n - pos, 0, width);
        if (used)
            memcpy(line, s->transcript + pos, used);
        line[used] = 0;
        tui_textn(2, row + i, width, line, A_NORM);
    }
    tui_char(2 + n % width, row + n / width - first, ' ', A_INV);
}

void cw_save_text(cw_session *s)
{
    if (!*s->transcript) {
        ui_toast("No text yet");
        return;
    }
    char dir[24], path[80];
    snprintf(dir, sizeof dir, "%s/cw", fs_home());
    if (capture_path(path, sizeof path, dir, "CW-", "txt") &&
        fs_write_all(path, s->transcript, strlen(s->transcript)))
        ui_toast("Saved %s", path);
    else
        ui_toast("Cannot save transcript");
}

/* Immediately below the tuning scale, a scrolling spectrogram. Each
 * horizontal strip is one FFT frame. Centre line follows the tuned pitch. */
static void waterfall(const rx_dsp *d, int top, int height)
{
    int start = 2 * FW, width = LCD_W - 2 * start;
    int rows = MIN(height, DSP_WF_ROWS);
    gfx_fill(start, top, width, height, T.bg);
    for (int j = 0; j < rows; j++) {
        const float *row = dsp_wf_row(d, j);
        if (!row)
            break;
        int y = top + j * height / rows;
        int h = top + (j + 1) * height / rows - y;
        for (int b = 13; b <= 96; b++) {
            int x = (b - 13) * width / 84;
            float floor = d->spec_floor > -72 ? d->spec_floor : -72;
            float power = row[b] - floor;
            if (power > 5)
                gfx_fill(start + x, y, (b - 12) * width / 84 - x, h,
                         power > 25   ? T.hi
                         : power > 14 ? T.fg
                                      : T.dim);
        }
    }
    int x = start + (int)((d->freq - 200) * (width - 1) / 1300);
    gfx_line(x, top, x, top + height - 1, T.hi);
}

static void monitor(cw_rx *rx, const settings_t *c)
{
    rx_dsp *d = &rx->dsp;
    int height = ROWS >= 21 ? 5 : 2;
    tui_printf(1, 2, A_HI, "%4d Hz  %3d BW  S%2d  %s  %2d WPM %c ", (int)(d->freq + .5f), c->rx_bw,
               c->rx_sens, d->afc ? "AFC" : "   ", (int)(dec_wpm(&rx->dec) + .5), c->rx_lock ? 'L' : ' ');
    waterfall(d, 4 * FH, height * FH);
    int y = 4 + height;
    tui_text(2, y, d->state ? " KEY " : "     ", d->state ? A_HINV : A_DIM);
    tui_printf(9, y, A_NORM, "%4d dB  SNR %3d  %-10s", (int)d->env_db, (int)d->snr_db, dec_pattern(&rx->dec));
    if (ROWS >= 21) {
        /* Last 1.6 seconds of signal envelope and detector threshold. */
        int bottom = (y + 3) * FH;
        gfx_fill(2 * FW, bottom - 2 * FH, LCD_W - 4 * FW, 2 * FH, T.bg);
        int width = LCD_W - 4 * FW;
        for (int x = 0; x < width; x++) {
            unsigned age = 1601 - x * 1600 / width;
            float v = dsp_env_ago(d, age);
            int h = (int)(CLAMP(v + 100, 0, 100) * (2 * FH - 1) / 100);
            if (h)
                gfx_fill(2 * FW + x, bottom - h, 1, h, v > d->thr_db ? T.hi : T.dim);
        }
    }
}

static bool listen(cw_session *s, bool trx)
{
    cw_rx *rx = malloc(sizeof *rx);
    if (!rx) {
        ui_msg("CW", "Out of memory");
        return false;
    }
    settings_t *c = &s->c;
    cw_rx_init(rx, c);
    if (!hal_voice_start(true)) {
        free(rx);
        ui_msg("CW / RX", "Cannot open microphone.");
        return false;
    }
    bool change = false, ok = true;
    ui_frame(trx ? "CW / RX  T:TX" : "CW / MIC", "A:AFC B:BW L:lock F:peak S:save C:clr");
    tui_text(2, 3, "200", A_DIM);
    tui_text(COLS - 6, 3, "1500", A_DIM);
    cw_center(3, "FREQUENCY / Hz", A_DIM);
    int first = ROWS >= 21 ? 14 : 8;
    tui_text(1, ROWS - 2, "L/R:tune  U/D:sens  +/-:WPM  Esc:back", A_DIM);
    if (ROWS >= 21)
        tui_text(2, 12, "TRANSCRIPT   /   Live microphone", A_HI);
    cw_text(s, first, ROWS - 3 - first);
    unsigned frame = 0;
    while (!sys_pending()) {
        int k = in_get_ex(0, IN_STREAM);
        if (IS_BACK(k))
            break;
        if (trx && (k == K_TAB || k == 't')) {
            change = true;
            break;
        }
        rx_dsp *d = &rx->dsp;
        if (k == K_TOUCH && in_ty >= 4 * FH && in_ty < (ROWS >= 21 ? 9 : 6) * FH) {
            dsp_set_freq(d, 200 + 1300.f * (in_tx - 2 * FW) / (LCD_W - 4 * FW));
        } else if (k == K_LEFT || k == K_RIGHT)
            dsp_set_freq(d, d->freq + (k == K_LEFT ? -10 : 10));
        else if (k == K_UP || k == K_DOWN)
            d->sens = c->rx_sens = CLAMP(c->rx_sens + (k == K_UP ? 1 : -1), 1, 10);
        else if (k == 'b') {
            c->rx_bw = c->rx_bw >= 500 ? 50 : c->rx_bw + 25;
            dsp_set_bw(d, c->rx_bw);
        } else if (k == 'a')
            d->afc = c->rx_afc = !c->rx_afc;
        else if (k == 'f') {
            float snr;
            float hz = dsp_find_peak(d, DSP_MIN_HZ, DSP_MAX_HZ, &snr);
            if (snr > 8)
                dsp_set_freq(d, hz);
            else
                ui_toast("No clear peak yet");
        } else if (k == 'l' || k == '+' || k == '=' || k == '-') {
            if (k == 'l')
                c->rx_lock = !c->rx_lock;
            else
                c->rx_wpm = CLAMP(c->rx_wpm + (k == '-' ? -1 : 1), 5, 60);
            dec_init(&rx->dec, c->rx_wpm);
            dec_set_speed(&rx->dec, c->rx_wpm, c->rx_lock);
        } else if (k == 's')
            cw_save_text(s);
        else if (k == 'c') {
            *s->transcript = 0;
            dec_clear(&rx->dec);
            cw_text(s, first, ROWS - 3 - first);
        }
        if (k != K_NONE) {
            c->rx_freq = (int)(d->freq + .5f);
            s->dirty = true;
        }
        int16_t pcm[VOICE_SAMPLES];
        if (!hal_voice_read(pcm)) {
            ok = false;
            break;
        }
        cw_listen(rx, pcm);
        dec_token token;
        while (dec_pop(&rx->dec, &token)) {
            cw_append(s, token.text, first, ROWS - 3 - first);
        }
        if (frame++ % 5 == 0) {
            monitor(rx, c);
            ui_tick();
        }
    }
    hal_voice_stop();
    in_activity();
    free(rx);
    if (!ok)
        ui_msg("CW / RX", "Microphone read failed.");
    return change;
}

/* Half-duplex monitor: never route the speaker back into the microphone. */
void cw_receiver(cw_session *s, bool trx)
{
    while (listen(s, trx) && cw_practice_tx(s, true)) {
    }
}
