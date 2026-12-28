#include "modules/cw/cw.h"

void app_cw(void) { cw_run(); }

int cw_dashboard(cw_session *s, int selected)
{
    static const char *names[] = {"Receive trainer", "Send trainer",    "Microphone decoder",
                                  "Free keying",     "TX / RX monitor", "Text to Morse",
                                  "Morse table",     "Statistics",      "CW settings"};
    static const char *help[] = {"Listen to the speaker and type what you hear.",
                                 "Key the target with Space, J / K or the touch paddles.",
                                 "Tune a CW tone from the microphone and transcribe it live.",
                                 "Practise without a target and save the decoded text.",
                                 "Press T to switch between listening and local keying.",
                                 "Play a message through the speaker at your training speed.",
                                 "Browse the alphabet, numbers, punctuation and prosigns.",
                                 "Review your accuracy, streaks and most missed characters.",
                                 "Set the character speed, lesson, keyer and receiver."};
    ui_list_t l = {ARRAY_N(names), selected};
    for (;;) {
        ui_frame("CW / MORSE STATION", "1-9:open   Up/down:select   Enter:open   Esc:back");
        int x = COLS / 2 - 2, top = (ROWS - 18) / 2;
        tui_text(3, top, "TRAINING & TOOLS", A_HI);
        const settings_t *c = &s->c;
        tui_text(x, top, "CURRENT SETUP", A_HI);
        tui_printf(x, top + 2, A_NORM, "Practice   %s", TRAIN_CONTENT_NAMES[c->train_content]);
        if (c->train_content == TRAIN_CHARS) {
            if (c->train_charset == CHARSET_KOCH)
                tui_printf(x, top + 3, A_NORM, "Koch       %d characters", c->train_koch);
            else
                tui_printf(x, top + 3, A_NORM, "Alphabet   %s", TRAIN_CHARSET_NAMES[c->train_charset]);
        }
        tui_printf(x, top + 4, A_NORM, "Copy       Level %d / %d plays", c->train_level,
                   training_max_listens(c));
        tui_printf(x, top + 5, A_NORM, "Keyer      %s", keyer_mode_name(c->keyer_mode));
        tui_printf(x, top + 6, A_NORM, "Receiver   %d Hz / %d Hz BW", c->rx_freq, c->rx_bw);
        tui_text(x, top + 9, "PRACTICE LOG", A_HI);
        for (int i = 0; i < 2; i++) {
            const stats_dir *d = &s->stats.dir[i];
            tui_printf(x, top + 11 + i, A_NORM, "%-10s %d / %d correct", i ? "Send" : "Copy", d->correct,
                       d->answers);
        }
        tui_tall(top + 2);
        for (int i = 0; i < l.n; i++)
            tui_printf(3, top + 2 + i, i == l.sel ? A_INV : A_NORM, "  %d   %-24s  ", i + 1, names[i]);
        tui_tall(-1);
        tui_printf(x, top + 15, A_HI, "%d WPM   %d Hz   %s", s->c.wpm, s->c.tone_hz,
                   keyer_mode_name(s->c.keyer_mode));
        tui_text(3, ROWS - 3, help[l.sel], A_DIM);
        int k = in_get(-1);
        if (IS_BACK(k) || k == K_BKSP)
            return -1;
        if (k == K_ENTER || k == K_OK)
            return l.sel;
        if (k >= '1' && k <= '9')
            return k - '1';
        if (k == K_TOUCH && in_tx < x * FW) {
            int j = ui_tall_hit(top + 2, in_ty);
            if (j >= 0 && j < l.n)
                return j;
        }
        ui_list_key(&l, k, l.n);
    }
}
