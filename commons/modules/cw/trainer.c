#include "cw.h"
#include "stream.h"
#include "core/sys_i.h"
#include "hal/hal.h"

static cw_tx *speaker_open(cw_session *s)
{
    cw_tx *tx = malloc(sizeof *tx);
    if (!tx || !hal_voice_start(false)) {
        free(tx);
        ui_msg("CW", "Speaker unavailable.");
        return NULL;
    }
    cw_tx_init(tx, &s->c, cfg.volume * 10);
    if (!cw_stream_open(tx)) {
        hal_voice_stop();
        free(tx);
        ui_msg("CW", "Cannot start audio task.");
        return NULL;
    }
    if (!cfg.volume)
        ui_toast("Speaker muted in SETUP");
    return tx;
}

static void speaker_close(cw_tx *tx, bool ok)
{
    ok = cw_stream_close(tx) && ok;
    hal_voice_stop();
    free(tx);
    in_activity();
    if (!ok)
        ui_msg("CW", "Speaker write failed.");
}

static bool play(cw_tx *tx, const settings_t *cfg, const char *text)
{
    cw_lock(tx);
    bool ok = cw_play(tx, cfg, text);
    cw_unlock(tx);
    return ok;
}

static bool playing(cw_tx *tx)
{
    cw_lock(tx);
    bool active = tx->index < tx->count || tx->engine.env;
    cw_unlock(tx);
    return active;
}

static void code_hint(const char *text, int row)
{
    char buf[192] = "", tok[16];
    int n;
    while ((n = morse_next_token(text, tok, sizeof tok))) {
        const morse_entry *m = morse_lookup(tok);
        if (strlen(buf) + 12 >= sizeof buf)
            break;
        if (*buf)
            strcat(buf, "  ");
        strcat(buf, m ? m->code : "/");
        text += n;
    }
    if (strlen(buf) < COLS - 2)
        cw_center(row, buf, A_HI);
    else
        tui_textn(1, row, COLS - 2, buf, A_HI);
}

void cw_speaker(cw_session *s, const char *message)
{
    cw_tx *tx = speaker_open(s);
    if (!tx)
        return;
    bool ok = true;
    ui_frame("CW / PLAY", "Space:replay  Esc:back");
    tui_textn(1, ROWS / 2 - 2, COLS - 2, message, A_NORM);
    code_hint(message, ROWS / 2);
    do {
        if (!play(tx, &s->c, message)) {
            ui_toast("No Morse symbols");
            break;
        }
        while (ok && playing(tx)) {
            int k = in_get_ex(0, IN_STREAM);
            if (IS_BACK(k))
                goto done;
            ok = cw_stream_step(tx);
        }
        if (!ok || sys_pending())
            break;
        if (morse_lookup(message))
            break;
    } while (in_get_ex(-1, IN_STREAM) == ' ');
done:
    speaker_close(tx, ok);
}

static int pad_top(void) { return (ROWS - (BD_TOUCH_KEYS ? 5 : 4)) * FH; }

static void pad(int contact, int prev, bool swap)
{
    const char *names[] = {swap ? "J  DAH" : "J  DIT", "SPACE / KEY", swap ? "K  DIT" : "K  DAH"};
    int top = pad_top(), height = (ROWS - 2) * FH - top;
    for (int i = 0; i < 3; i++) {
        int x = i * LCD_W / 3, w = (i + 1) * LCD_W / 3 - x - 4;
        /* Leave the face still. Only a narrow strip follows the finger. */
        if (prev < 0) {
            gfx_fill(x, top, w, height, T.fg);
            gfx_text(x + (w - (int)strlen(names[i]) * FW) / 2, top + (height - FH) / 2, names[i], T.bg, T.fg);
        }
        if (prev < 0 || ((prev ^ contact) & (1 << i)))
            gfx_fill(x + w / 3, top, w / 3, MAX(2, height / 14), contact & (1 << i) ? T.hi : T.dim);
    }
}

/* Read both touch contacts on every input poll, bypassing tap debounce.
 * Press edges also support keyboards that emit single characters. */
static int contacts(cw_tx *tx, const settings_t *c, int k)
{
    engine_t *e = &tx->engine;
    int mask = in_pad_contacts(pad_top(), (ROWS - 2) * FH);
    bool j = in_key_held('j') || (mask & 1);
    bool h = in_key_held('k') || (mask & 4);
    bool key = in_key_held(' ') || (mask & 2);
    bool j_edge = k == 'j' || k == '.' || k == K_LEFT;
    bool h_edge = k == 'k' || k == '-' || k == K_RIGHT;
    bool key_edge = k == ' ';
    bool dit = c->swap_paddles ? h : j, dah = c->swap_paddles ? j : h;
    cw_lock(tx);
    e->dit_edge |= !e->dit && ((c->swap_paddles ? h_edge : j_edge) || dit);
    e->dah_edge |= !e->dah && ((c->swap_paddles ? j_edge : h_edge) || dah);
    e->straight_edge |= !e->straight && (key_edge || key);
    e->dit = dit;
    e->dah = dah;
    e->straight = key;
    cw_unlock(tx);
    return (j || j_edge ? 1 : 0) | (key || key_edge ? 2 : 0) | (h || h_edge ? 4 : 0);
}

typedef struct {
    double edge;
    int length;
    bool valid, down;
} meter_t;

static void tx_meter(cw_tx *tx, const char *last, meter_t *m)
{
    cw_lock(tx);
    cw_decoder *d = &tx->dec;
    if (m->valid && m->edge == d->edge_ms && m->length == d->plen && m->down == tx->engine.op_state) {
        cw_unlock(tx);
        return;
    }
    *m = (meter_t){d->edge_ms, d->plen, true, tx->engine.op_state};
    int speed = (int)(dec_wpm(d) + .5), ratio = (int)(dec_ratio(d)*10 + .5);
    bool down = tx->engine.op_state;
    char pattern[12];
    bd_strlcpy(pattern, d->plen ? dec_pattern(d) : last, sizeof pattern);
    cw_unlock(tx);
    tui_printf(1, ROWS - 6, A_HI, "%s %-10s %2d WPM  %d.%d:1  ", down ? "KEY" : "   ",
               pattern, speed, ratio / 10, ratio % 10);
}

bool cw_practice_tx(cw_session *s, bool trx)
{
    cw_tx *tx = speaker_open(s);
    if (!tx)
        return false;
    bool ok = true, change = false;
    char last[12] = "";
    ui_frame(trx ? "CW / TX  T:RX" : "CW / FREE", "J/K:paddles  S:save  C:clear  Esc:back");
    tui_printf(1, 1, A_HI, "%s  %d Hz  %d WPM", keyer_mode_name(s->c.keyer_mode), s->c.tone_hz, s->c.wpm);
    cw_text(s, 3, ROWS - 10);
    meter_t meter = {0};
    int prev = 0;
    uint32_t last_ui = hal_ms();
    pad(0, -1, s->c.swap_paddles);
    while (!sys_pending()) {
        int k = in_get_ex(0, IN_STREAM);
        if (IS_BACK(k))
            break;
        if (trx && (k == K_TAB || k == 't')) {
            change = true;
            break;
        }
        if (k == 's')
            cw_save_text(s);
        if (k == 'c') {
            s->transcript[0] = last[0] = 0;
            cw_lock(tx);
            dec_clear(&tx->dec);
            cw_unlock(tx);
            meter.valid = false;
            cw_text(s, 3, ROWS - 10);
        }
        int contact = contacts(tx, &s->c, k);
        if (contact != prev)
            pad(contact, prev, s->c.swap_paddles);
        prev = contact;
        if (!(ok = cw_stream_step(tx)))
            break;
        dec_token tok;
        cw_lock(tx);
        while (dec_pop(&tx->dec, &tok)) {
            cw_unlock(tx);
            cw_append(s, tok.text, 3, ROWS - 10);
            if (*tok.code)
                bd_strlcpy(last, tok.code, sizeof last);
            cw_lock(tx);
        }
        cw_unlock(tx);
        tx_meter(tx, last, &meter);
        if (hal_ms() - last_ui >= 250) {
            last_ui = hal_ms();
            ui_tick();
        }
    }
    speaker_close(tx, ok);
    return change;
}

static void draw_lesson(const settings_t *c, const training_t *t, int fx, const char *last, bool first)
{
    bool send = c->train_dir == TRAIN_SEND;
    bool result = t->state == TS_RESULT || t->state == TS_SEND_RESULT;
    const char *hint =
        send ? "J/K:key  H:hint  Bksp:retry  Enter:next" : "Type answer  Space:hear  Enter:next";
    int r = MAX(3, ROWS / 2 - 5);
    if (first) {
        ui_frame(send ? "CW / SEND" : "CW / COPY", hint);
        if (send)
            pad(0, -1, c->swap_paddles);
    } else {
        /* Do not clear the keypad, meter or status bars between symbols. */
        gfx_fill(0, FH, LCD_W, FH, T.bg);
        gfx_fill(0, r * FH, LCD_W, (send ? 5 : 6) * FH, T.bg);
        if (send && ROWS >= 22)
            gfx_fill(0, (ROWS - 8) * FH, LCD_W, FH, T.bg);
        if (!send)
            gfx_fill(0, (ROWS - 3) * FH, LCD_W, 2 * FH, T.bg);
    }
    tui_printf(1, 1, A_DIM, "%d WPM  %d Hz   %d/%d   Run %d", c->wpm, c->tone_hz, t->correct, t->total,
               t->streak);
    if (ROWS >= 20) {
        char label[80];
        snprintf(label, sizeof label, "%s   /   %s", TRAIN_CONTENT_NAMES[c->train_content],
                 c->train_content == TRAIN_CHARS ? TRAIN_CHARSET_NAMES[c->train_charset] : "CWtty");
        cw_center(3, label, A_DIM);
        if (t->nhist) {
            gfx_fill(0, 4 * FH, LCD_W, FH / 3, T.bg);
            int w = MIN(FW * 2, LCD_W / 36);
            for (int i = 0; i < t->nhist; i++)
                gfx_fill((LCD_W - t->nhist * w) / 2 + i * w, 4 * FH, w - 3, FH / 3,
                         t->hist[t->nhist - 1 - i] ? T.hi : T.dim);
        }
    }
    if (send || result) {
        cw_center(r, t->target, A_HINV);
        if (result || (send && c->train_hint))
            code_hint(t->target, r + 1);
    } else {
        char line[48];
        snprintf(line, sizeof line, "LISTEN   %d / %d", t->listens, training_max_listens(c));
        cw_center(r, line, A_HI);
    }
    const char *ans = send ? t->sent : t->typed;
    cw_center(r + 2, *ans ? ans : "_", A_NORM);
    if (result || (fx & TRAIN_WRONG)) {
        const char *feedback = (fx & TRAIN_KOCH)     ? "90% reached! Advance Koch in setup"
                               : (fx & TRAIN_RECORD) ? "CORRECT / NEW RECORD"
                               : t->ok               ? "CORRECT"
                               : (fx & TRAIN_FAILED) ? "OUT OF LISTENS"
                                                     : "TRY AGAIN";
        cw_center(r + 3, feedback, A_HI);
        if (t->meaning && result && !send)
            tui_textn(1, r + 5, COLS - 2, t->meaning, A_NORM);
        if (*last && !t->ok)
            tui_printf(1, r + 4, A_DIM, "Last: %.27s", last);
    } else if (t->meaning && send && ROWS >= 20)
        tui_textn(1, r + 3, COLS - 2, t->meaning, A_DIM);
    if (send && ROWS >= 22) {
        cw_center(ROWS - 8,
                  c->train_hint ? "H toggles the hint" : "H:show hint   Hold Space or tap the key below",
                  A_DIM);
    }
    if (!send) {
        tui_printf(1, ROWS - 3, A_DIM, "Level %d   Best streak %d", c->train_level, training_record(t, c));
        tui_text(1, ROWS - 2, result ? "Enter:next  Space:hear again" : "Bksp:erase  Enter:check  Esc:back",
                 A_NORM);
    }
}

void cw_training(cw_session *s, bool send)
{
    cw_tx *tx = speaker_open(s);
    if (!tx)
        return;
    settings_t local = s->c;
    settings_t *c = &local;
    c->train_dir = send ? TRAIN_SEND : TRAIN_COPY;
    training_t t = {.stats = &s->stats};
    training_clock(&t, hal_ms(), cw_today());
    int fx = training_start(&t, c);
    meter_t meter = {0};
    int prev = 0;
    uint32_t last_ui = hal_ms();
    bool ok = true, dirty = true, first = true;
    char last[96] = "", marks[12] = "";
    while (!sys_pending()) {
        if (fx & TRAIN_CHECKED)
            s->dirty = true;  /* cw_run commits once after leaving the lesson */
        if (fx & TRAIN_PLAY)
            play(tx, c, t.target);
        if (fx & TRAIN_RESEND) {
            cw_lock(tx);
            dec_init(&tx->dec, c->wpm);
            keyer_reset(&tx->engine.keyer);
            cw_unlock(tx);
            *marks = 0;
        }
        if (dirty || fx) {
            draw_lesson(c, &t, fx, last, first);
            first = false;
            meter.valid = false;
            if (send)
                tx_meter(tx, marks, &meter);
        }
        fx = 0;
        bool active = send || playing(tx);
        int k = in_get_ex(active ? 0 : 100, IN_STREAM);
        if (IS_BACK(k))
            break;
        dirty = false;
        if (k != K_NONE || (send && hal_ms() - last_ui >= 250))
            training_clock(&t, hal_ms(), t.today);
        if (send && k == 'h') {
            c->train_hint = !c->train_hint;
            dirty = true;
        } else if (k == K_ENTER || k == K_OK) {
            bd_strlcpy(last, send ? t.sent : t.typed, sizeof last);
            if (t.state == TS_SEND_RESULT)
                c->train_hint = s->c.train_hint;
            cw_lock(tx);
            fx = training_enter(&t, c, &tx->dec);
            cw_unlock(tx);
            dirty = true;
        } else if (k == K_BKSP) {
            fx = training_backspace(&t, c);
            dirty = true;
        } else if (!send && k == ' ' && !active) {
            fx = training_replay(&t, c);
            if (!fx)
                ui_toast("No more listens");
        } else if (!send && k > 32 && k < 127) {
            snprintf(last, sizeof last, "%s%c", t.typed, k);
            fx = training_type(&t, c, k);
            dirty = true;
        }
        if (send) {
            int contact = contacts(tx, c, k);
            if (contact != prev)
                pad(contact, prev, s->c.swap_paddles);
            prev = contact;
            if (contact && t.state == TS_SEND_RESULT)
                fx |= training_pressed(&t, c);
        }
        if (active && !(ok = cw_stream_step(tx)))
            break;
        if (send) {
            dec_token tok;
            cw_lock(tx);
            while (dec_pop(&tx->dec, &tok)) {
                if (*tok.code)
                    bd_strlcpy(marks, tok.code, sizeof marks);
                snprintf(last, sizeof last, "%.82s%s", t.sent, tok.text);
                fx |= training_sent(&t, c, &tok, &tx->dec);
                dirty = true;
            }
            cw_unlock(tx);
            tx_meter(tx, marks, &meter);
        }
        if (hal_ms() - last_ui >= 250) {
            last_ui = hal_ms();
            ui_tick();
        }
    }
    speaker_close(tx, ok);
}
