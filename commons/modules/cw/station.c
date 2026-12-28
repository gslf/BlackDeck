#include "cw.h"
#include "cw_audio.h"
#include "cwtty/util.h"
#include "modules/capture.h"
#include "hal/hal.h"
#include "core/sys_i.h"
#include <time.h>

#define CW_DIR "/int/cw"
#define CW_PREFS CW_DIR "/settings.txt"
#define CW_STATS CW_DIR "/practice.txt"

typedef struct {
    const char *name;
    size_t offset;
    int lo, hi, step, initial;
} option;
#define OPT(label, field, lo, hi, step, def) {label, offsetof(settings_t, field), lo, hi, step, def}
enum {
    MATERIAL,
    CHARSET,
    KOCH,
    GROUP,
    LEVEL,
    HINT,
    STRICT,
    SPEED,
    EFFECTIVE,
    PITCH,
    KEYER,
    SWAP,
    RISE,
    TUNE,
    WIDTH,
    SENS,
    AFC,
    RX_SPEED,
    LOCK
};
static const option options[] = {OPT("Material", train_content, 0, 2, 1, 0),
                                 OPT("Alphabet", train_charset, 0, 5, 1, 0),
                                 OPT("Koch letters", train_koch, 2, 41, 1, 6),
                                 OPT("Group length", train_group, 1, 5, 1, 1),
                                 OPT("Copy level", train_level, 1, 4, 1, 1),
                                 OPT("Show TX hint", train_hint, 0, 1, 1, 0),
                                 OPT("Strict pauses", train_strict, 0, 1, 1, 0),
                                 OPT("Speed (WPM)", wpm, 5, 60, 1, 18),
                                 OPT("Farnsworth", farnsworth, 0, 60, 1, 0),
                                 OPT("Tone (Hz)", tone_hz, 300, 1200, 25, 600),
                                 OPT("Keyer", keyer_mode, 0, KEYER_MODE_COUNT - 1, 1, KEYER_IAMBIC_B),
                                 OPT("Swap paddles", swap_paddles, 0, 1, 1, 0),
                                 OPT("Rise (ms)", rise_ms, 1, 10, 1, 5),
                                 OPT("RX pitch (Hz)", rx_freq, 200, 1500, 10, 600),
                                 OPT("RX filter (Hz)", rx_bw, 50, 500, 25, 100),
                                 OPT("Sensitivity", rx_sens, 1, 10, 1, 6),
                                 OPT("Auto tune", rx_afc, 0, 1, 1, 1),
                                 OPT("RX speed", rx_wpm, 5, 60, 1, 18),
                                 OPT("RX speed lock", rx_lock, 0, 1, 1, 0)};

static int *field(settings_t *c, int i) { return (int *)((char *)c + options[i].offset); }

int cw_today(void)
{
    time_t now = time(NULL);
    struct tm tm;
    if (!localtime_r(&now, &tm) || tm.tm_year < 124)
        return 0;
    return stats_day(1900 + tm.tm_year, tm.tm_mon + 1, tm.tm_mday);
}

void cw_center(int row, const char *text, int attr)
{
    tui_text(MAX(0, (COLS - utf8_len(text)) / 2), row, text, attr);
}

static void load(cw_session *s)
{
    FILE *f = fs_open(CW_PREFS, "r");
    for (int i = 0; i < ARRAY_N(options); i++) {
        const option *o = &options[i];
        int value = o->initial;
        if (f && fscanf(f, "%d", &value) != 1)
            value = o->initial;
        *field(&s->c, i) = CLAMP(value, o->lo, o->hi);
    }
    if (f)
        fclose(f);
    s->c.farnsworth = MIN(s->c.farnsworth, s->c.wpm);
    char *data = fs_read_all(CW_STATS, NULL, STATS_TEXT_CAP);
    if (data) {
        stats_parse(&s->stats, data);
        free(data);
    }
}

void cw_save(cw_session *s)
{
    if (!s->dirty)
        return;
    char *buf = malloc(STATS_TEXT_CAP);
    bool ok = buf && fs_mkdir(CW_DIR);
    if (ok) {
        int n = 0;
        for (int i = 0; i < ARRAY_N(options); i++)
            n += snprintf(buf + n, STATS_TEXT_CAP - n, "%d\n", *field(&s->c, i));
        ok = fs_write_all(CW_PREFS, buf, n);
        n = stats_format(&s->stats, buf, STATS_TEXT_CAP);
        ok = ok && n > 0 && fs_write_all(CW_STATS, buf, n);
    }
    free(buf);
    if (ok)
        s->dirty = false;
    else
        ui_toast("Cannot save CW settings and scores");
}

static void preferences(cw_session *s)
{
    ui_list_t l = {ARRAY_N(options)};
    int rows = ui_tall_rows(BODY_ROWS - 3);
    for (;;) {
        ui_frame("CW / SETUP", "Up/down:select  Left/right:change");
        ui_list_fix(&l, rows);
        tui_tall(1);
        for (int j = 0; j < rows && j + l.top < l.n; ++j) {
            int i = j + l.top, val = *field(&s->c, i);
            int a = l.sel == i ? A_INV : A_NORM;
            char text[48];
            snprintf(text, sizeof text, "%d", val);
            const char *v = text;
            if (i == MATERIAL)
                v = TRAIN_CONTENT_NAMES[val];
            else if (i == CHARSET)
                v = TRAIN_CHARSET_NAMES[val];
            else if (i == KEYER)
                v = keyer_mode_name(val);
            else if (i == LEVEL)
                snprintf(text, sizeof text, "%d (%d listens)", val, 5 - val);
            else if (i == EFFECTIVE && !val)
                v = "Off";
            else if (options[i].hi == 1)
                v = val ? "On" : "Off";
            tui_textn(1, j + 1, 16, options[i].name, a);
            tui_textn(17, j + 1, COLS - 19, v, a);
        }
        ui_scrollbar(1, rows, l.n, l.top);
        tui_tall(-1);
        char chars[80];
        training_charset(&s->c, chars, sizeof chars);
        tui_textn(1, ROWS - 3, COLS - 2, chars, A_HI);
        tui_text(1, ROWS - 2, "Tap left / right to decrease / add", A_DIM);
        int k = in_get(-1);
        if (IS_BACK(k) || k == K_BKSP)
            break;
        if (k == K_TOUCH) {
            int j = ui_tall_hit(1, in_ty);
            if (j < 0 || j >= rows || j + l.top >= l.n)
                continue;
            l.sel = l.top + j;
            k = in_tx < LCD_W / 2 ? K_LEFT : K_RIGHT;
        }
        if (k == K_UP || k == K_DOWN) {
            ui_list_key(&l, k, rows);
            continue;
        }
        if (k != K_LEFT && k != K_RIGHT && k != K_OK && k != K_ENTER)
            continue;
        const option *o = &options[l.sel];
        int *v = field(&s->c, l.sel), dir = k == K_LEFT ? -1 : 1;
        *v += dir * o->step;
        int hi = l.sel == EFFECTIVE ? s->c.wpm : o->hi;
        if (*v < o->lo)
            *v = hi;
        if (*v > hi)
            *v = o->lo;
        if (l.sel == EFFECTIVE && *v > 0 && *v < 5)
            *v = dir < 0 ? 0 : 5;
        if (l.sel == SPEED && s->c.farnsworth > *v)
            s->c.farnsworth = *v;
        s->dirty = true;
    }
    cw_save(s);
}

static void reference(cw_session *s)
{
    int sel = 0;
    for (;;) {
        int cols = (COLS - 2) / 16;
        int rows = MIN(ROWS - 5, (MORSE_TABLE_COUNT + cols - 1) / cols);
        int page = rows * cols, stride = (COLS - 2) / cols;
        int top = (ROWS - rows) / 2;
        int start = sel / page * page;
        ui_frame("CW / TABLE", "Arrows:move  Enter:hear  Type:find");
        for (int i = 0; i < page && i + start < MORSE_TABLE_COUNT; ++i) {
            const morse_entry *m = &MORSE_TABLE[start + i];
            tui_printf(1 + i / rows * stride, top + i % rows, i + start == sel ? A_HINV : A_NORM, "%-5s %-9s",
                       m->text, m->code);
        }
        const morse_entry *entry = &MORSE_TABLE[sel];
        tui_printf(1, ROWS - 2, A_HI, "%d/%d  %s", sel + 1, MORSE_TABLE_COUNT,
                   entry->name ? entry->name : "Letter or number");
        int k = in_get(-1);
        if (IS_BACK(k) || k == K_BKSP)
            break;
        if (k == K_TOUCH) {
            int x = (in_tx - OX) / FW - 1, y = in_ty / FH - top;
            if (x < 0 || x >= cols * stride || y < 0 || y >= rows)
                continue;
            int pick = start + x / stride * rows + y;
            if (pick >= MORSE_TABLE_COUNT)
                continue;
            sel = pick;
            k = K_ENTER;
        }
        if (k == K_ENTER || k == K_OK || k == ' ')
            cw_speaker(s, MORSE_TABLE[sel].text);
        else if (k == K_UP || k == K_DOWN || k == K_RIGHT || k == K_LEFT) {
            sel += k == K_UP ? -1 : k == K_DOWN ? 1 : k == K_LEFT ? -rows : rows;
            sel = CLAMP(sel, 0, MORSE_TABLE_COUNT - 1);
        } else if (k > 32 && k < 127) {
            const morse_entry *m = morse_lookup((char[]){(char)k, 0});
            if (m)
                sel = (int)(m - MORSE_TABLE);
        }
    }
}

static void statistics(cw_session *s)
{
    stats_t *st = &s->stats;
    for (;;) {
        ui_frame("CW / STATS", "E:export  X:reset  Esc:back");
        for (int d = 0; d < 2; d++) {
            stats_dir *a = &st->dir[d];
            char weak[9] = {0};
            stats_weak(st, d, weak, 8);
            int r = 2 + d * 4;
            tui_printf(1, r, A_HI, "%s  %d/%d   %.0f%%", d ? "SEND" : "COPY", a->correct, a->answers,
                       100. * a->correct / MAX(1, a->answers));
            tui_printf(1, r + 1, A_NORM, "%d sessions   %d min   Weak: %s", a->sessions, a->seconds / 60,
                       weak);
            if (!d)
                tui_printf(1, r + 2, A_NORM, "L1-L4 best: %d / %d / %d / %d", st->copy_rec[0].value,
                           st->copy_rec[1].value, st->copy_rec[2].value, st->copy_rec[3].value);
            else
                tui_printf(1, r + 2, A_NORM, "Best run: %d   Peak: %.1f WPM", st->send_rec.value,
                           st->send_best10 / 10.);
        }
        tui_printf(1, 10, A_DIM, "Koch %d   First listen %d/%d", st->koch, st->copy_first, st->copy_items);
        tui_printf(1, 11, A_DIM, "Days: %d   Streak: %d   Best: %d", st->days,
                   stats_day_streak(st, cw_today()), st->best_day_streak);
        if (ROWS >= 19) {
            int max = 1, day = cw_today();
            for (int i = 0; i < 28; i++)
                max = MAX(max, stats_activity(st, day, i));
            tui_text(1, 13, "Activity / last 28 days", A_HI);
            for (int i = 0; i < 28; i++) {
                int h = (int)((ROWS - 16) * FH * (double)stats_activity(st, day, 27 - i) / max);
                int w = (LCD_W - 2 * FW) / 28;
                gfx_fill(FW + i * w, (ROWS - 2) * FH - h - 1, w - 2, h + 1, h ? T.hi : T.dim);
            }
        }
        int k = in_get(-1);
        if (IS_BACK(k) || k == K_BKSP)
            return;
        if (k == 'x' && ui_confirm("Clear all CW practice records?")) {
            stats_reset(st);
            s->dirty = true;
            cw_save(s);
        } else if (k == 'e') {
            char path[80], *buf = malloc(STATS_TEXT_CAP);
            int n = buf ? stats_format(st, buf, STATS_TEXT_CAP) : 0;
            if (n > 0 && capture_path(path, sizeof path, "/sd/cw", "STATS-", "txt") &&
                fs_write_all(path, buf, n))
                ui_toast("Saved %s", path);
            else
                ui_toast("Cannot export to SD");
            free(buf);
        }
    }
}

void cw_run(void)
{
    cw_session *s = calloc(1, sizeof *s);
    if (!s) {
        ui_msg("CW", "Out of memory");
        return;
    }
    rng_seed(bd_rand());
    load(s);
    int choice = 0;
    while (!sys_pending()) {
        choice = cw_dashboard(s, choice);
        if (choice < 0)
            break;
        switch (choice) {
        case 0:
            cw_training(s, false);
            break;
        case 1:
            cw_training(s, true);
            break;
        case 2:
            cw_receiver(s, false);
            break;
        case 3:
            cw_practice_tx(s, false);
            break;
        case 4:
            cw_receiver(s, true);
            break;
        case 5: {
            char text[CW_MESSAGE + 1] = "";
            if (ui_input("TEXT TO MORSE", text, sizeof text) && *text)
                cw_speaker(s, text);
            break;
        }
        case 6:
            reference(s);
            break;
        case 7:
            statistics(s);
            break;
        case 8:
            preferences(s);
            break;
        }
        cw_save(s);
    }
    free(s);
}
