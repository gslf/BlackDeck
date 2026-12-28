/* Voice memos are streamed in 20 ms blocks. Only the WAV length needs
 * patching on stop, including when a global shortcut changes apps. */
#include "modules/capture.h"
#include "modules/voice/voice.h"
#include "hal/voice.h"
#include <math.h>

enum { WAV_HEADER = 44, BYTES_SEC = VOICE_RATE * 2 };
static void tui_center(int row, const char *s, int attr)
{
    tui_text(MAX(0, (COLS - utf8_len(s)) / 2), row, s, attr);
}

static bool header(FILE *file, uint32_t bytes)
{
    /* Both ESP targets and the desktop simulator use little-endian PCM. */
    uint32_t words[] = { 0, bytes+36, 0, 0, 16, 0x10001, VOICE_RATE, BYTES_SEC, 0x100002, 0, bytes };
    memcpy(words, "RIFF", 4);
    memcpy(words+2, "WAVEfmt ", 8);
    memcpy(words+9, "data", 4);
    return !fseek(file, 0, SEEK_SET) && fwrite(words, 1, WAV_HEADER, file) == WAV_HEADER;
}

static uint32_t wav_length(FILE *f)
{
    uint32_t h[11];
    if (fread(h, 1, sizeof h, f) != sizeof h || memcmp(h, "RIFF", 4) ||
        memcmp(h+2, "WAVEfmt ", 8) || h[4] != 16 || h[5] != 0x10001 ||
        h[6] != VOICE_RATE || h[7] != BYTES_SEC || h[8] != 0x100002 ||
        memcmp(h+9, "data", 4) || (h[10] & 1))
        return 0;
    return h[10];
}

static bool play_block(int16_t *pcm, int n)
{
    for (int i = 0; i < n; ++i)
        pcm[i] = pcm[i] * cfg.volume / 10;
    return hal_voice_write(pcm, n);
}

/* Exercise the same PCM path as a memo without needing a working mic or SD. */
static void speaker_test(void)
{
    if (!cfg.volume) {
        ui_toast("Muted: check SETUP / Sound");
        return;
    }
    if (!hal_voice_start(false)) {
        ui_msg("VOICE", "Speaker unavailable.");
        return;
    }
    ui_busy("Testing speaker / 500 Hz");
    int16_t block[VOICE_SAMPLES];
    bool ok = true;
    for (int i = 0; ok && i < 30; i++) {
        for (int j = 0; j < VOICE_SAMPLES; j++) {
            int fade = i == 0 ? j : i == 29 ? VOICE_SAMPLES - j : VOICE_SAMPLES;
            block[j] = (int16_t)(12000 * sinf(6.2831853f * 500 * j / VOICE_RATE) * fade / VOICE_SAMPLES);
        }
        ok = play_block(block, VOICE_SAMPLES);
    }
    hal_voice_stop();
    in_activity();
    if (!ok)
        ui_msg("VOICE", "Speaker write failed.");
}

static void stream(FILE *f, const char *path, bool record)
{
    uint32_t size = record ? 0 : wav_length(f);
    if (!record && !size) {
        fclose(f);
        ui_msg("VOICE", "Expected a BlackDeck WAV (16 kHz, 16-bit mono PCM).");
        return;
    }
    if (!record && !cfg.volume) {
        fclose(f);
        ui_toast("Muted: check SETUP / Sound");
        return;
    }
    if (!hal_voice_start(record)) {
        fclose(f);
        if (record) fs_remove(path);
        ui_msg("VOICE", record ? "Microphone unavailable." : "Speaker unavailable.");
        return;
    }
    ui_frame(record ? "VOICE / REC" : "VOICE / PLAY", "Space / Enter / tap to stop");
    int row = ROWS / 2;
    tui_center(row - 3, record ? "RECORDING" : "PLAYING", A_HI);
    tui_center(row - 1, fs_base(path), A_NORM);
    uint32_t done = 0;
    int low = INT16_MAX, high = INT16_MIN;
    bool signal = false;
    bool ok = !record || header(f, 0);
    while (ok && (record || done < size)) {
        int k = in_get_ex(0, IN_STREAM);
        if (IS_BACK(k) || k == K_ENTER || k == K_OK || k == K_TOUCH || k == ' ' || k == 'r')
            break;
        int16_t pcm[VOICE_SAMPLES];
        int n = record ? VOICE_SAMPLES : MIN(VOICE_SAMPLES, (size - done) / 2);
        if (record) {
            ok = hal_voice_read(pcm) && fwrite(pcm, 2, n, f) == (size_t)n;
        } else {
            ok = fread(pcm, 2, n, f) == (size_t)n;
            if (ok)
                ok = play_block(pcm, n);
        }
        if (!ok) break;
        done += 2 * n;
        /* Peak-to-peak ignores a fixed DC offset. A logarithmic meter
         * keeps quiet speech visible on both displays. */
        for (int i = 0; i < n; ++i) {
            low = MIN(low, pcm[i]);
            high = MAX(high, pcm[i]);
        }
        if (done % (BYTES_SEC / 10) == 0 || (!record && done == size)) {
            int span = high - low;
            int db = (int)lroundf(20 * log10f(MAX(1, span) / 65535.f));
            signal |= span > 8;
            unsigned seconds = done / BYTES_SEC;
            tui_printf(COLS / 2 - 4, row + 1, A_HI, "%02u:%02u.%u", seconds / 60, seconds % 60,
                       done / (BYTES_SEC / 10) % 10);
            int w = LCD_W / 2, x = LCD_W / 4, y = (row + 3) * FH;
            gfx_fill(x, y, w, FH / 2, T.dim);
            gfx_fill(x, y, CLAMP(db + 72, 0, 72) * w / 72, FH / 2, T.hi);
            char label[32];
            if (span <= 8)
                snprintf(label, sizeof label, "  NO SIGNAL  ");
            else
                snprintf(label, sizeof label, "  %3d dBFS   ", db);
            tui_center(row + 4, label, A_NORM);
            low = INT16_MAX;
            high = INT16_MIN;
        }
        if (done >= 0x70000000) break;
    }
    hal_voice_stop();
    in_activity();
    bool valid = !record || (done && header(f, done));
    if (fclose(f)) ok = false;
    if (record && !valid) {
        fs_remove(path);
        if (done) ok = false;
    }
    if (!ok && !sys_pending())
        ui_msg("VOICE", "Audio or file error. Check storage and the audio device.");
    else if (!sys_pending() && done >= BYTES_SEC / 2 && !signal && high - low <= 8)
        ui_toast(record ? "No mic signal in this recording" : "No audio signal in this WAV");
}

void voice_play(const char *path)
{
    FILE *f = fs_open(path, "rb");
    if (f) stream(f, path, false);
    else ui_msg("VOICE", "Cannot open the recording.");
}

void voice_run(const char *hints, bool show_size)
{
    ui_list_t list = {0};
    while (!sys_pending()) {
        char dir[24], path[PATH_MAX_BD];
        snprintf(dir, sizeof dir, "%s/voice", fs_home());
        fs_ent_t *files = NULL;
        int count = fs_list(dir, &files);
        list.n = 0;
        for (int i = 0; i < count; ++i)
            if (!files[i].dir && !strcmp(fs_ext(files[i].name), "wav"))
                files[list.n++] = files[i];
        int rows = ui_tall_rows(BODY_ROWS - 2);
        for (;;) {
            ui_list_fix(&list, rows);
            ui_frame("VOICE", hints);
            tui_printf(1, BODY_ROW, A_HI, "[ R ]  Record new memo    %s", dir);
            if (!list.n)
                tui_center(ROWS / 2, "No recordings yet", A_DIM);
            tui_tall(3);
            for (int i = 0; i < rows && list.top + i < list.n; ++i) {
                fs_ent_t *f = &files[list.n - 1 - list.top - i];
                int attr = list.sel == list.top + i ? A_INV : A_NORM;
                unsigned sec = f->size > WAV_HEADER ? (f->size - WAV_HEADER) / BYTES_SEC : 0;
                tui_textn(1, 3+i, COLS - 10, f->name, attr);
                if (show_size)
                    tui_printf(COLS - 23, 3+i, attr, "%8u KiB", (unsigned)f->size / 1024);
                tui_printf(COLS - 8, 3+i, attr, "%02u:%02u", sec / 60, sec % 60);
            }
            tui_tall(-1);
            ui_scrollbar(3, rows, list.n, list.top);
            int k = in_get(-1);
            if (IS_BACK(k)) {
                free(files);
                return;
            }
            if (ui_list_key(&list, k, rows)) continue;
            if (k == K_TOUCH) {
                if (in_ty < FH * 3) k = 'r';
                else {
                    int i = ui_tall_hit(3, in_ty);
                    if (i < 0 || i >= rows || list.top+i >= list.n) continue;
                    list.sel = list.top+i;
                    k = K_ENTER;
                }
            }
            if (k == 't' || k == 'T') {
                speaker_test();
                continue;
            }
            if (k == 'r' || k == 'R') {
                FILE *f = capture_path(path, sizeof path, dir, "", "wav") ? fs_open(path, "wb") : NULL;
                if (f) stream(f, path, true);
                else ui_msg("VOICE", "Cannot create a recording.");
                list.sel = list.top = 0;
                break;
            }
            if (!list.n) continue;
            fs_join(path, sizeof path, dir, files[list.n-1-list.sel].name);
            if (k == K_ENTER || k == K_OK || k == ' ') voice_play(path);
            if (k == 'd' && ui_confirm("Delete %s?", fs_base(path))) {
                if (!fs_remove(path)) ui_toast("delete failed");
                break;
            }
        }
        free(files);
    }
}
