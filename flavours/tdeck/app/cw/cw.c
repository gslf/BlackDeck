#include "modules/cw/cw.h"

void app_cw(void) { cw_run(); }

int cw_dashboard(cw_session *s, int selected)
{
    static const char *names[] = {"Receive trainer", "Send trainer",    "Microphone decoder",
                                  "Free keying",     "TX / RX monitor", "Text to Morse",
                                  "Morse table",     "Statistics",      "CW settings"};
    ui_list_t l = {ARRAY_N(names), selected};
    for (;;) {
        ui_frame("CW", "Roll + click  1-9:open  ^q:back");
        tui_printf(1, 1, A_HI, "%d WPM   %d Hz   %s", s->c.wpm, s->c.tone_hz,
                   keyer_mode_name(s->c.keyer_mode));
        int top = (ROWS - l.n) / 2;
        for (int i = 0; i < l.n; i++) {
            int attr = i == l.sel ? A_INV : A_NORM;
            tui_printf(2, top + i, attr, " %d  %-24s ", i + 1, names[i]);
        }
        tui_printf(1, ROWS - 2, A_DIM, "Koch %d  Copy L%d  TX best %d", s->c.train_koch, s->c.train_level,
                   s->stats.send_rec.value);
        int k = in_get(-1);
        if (IS_BACK(k) || k == K_BKSP)
            return -1;
        if (k == K_ENTER || k == K_OK)
            return l.sel;
        if (k >= '1' && k <= '9')
            return k - '1';
        if (k == K_TOUCH && in_ty / FH >= top && in_ty / FH < top + l.n)
            return in_ty / FH - top;
        ui_list_key(&l, k, l.n);
    }
}
