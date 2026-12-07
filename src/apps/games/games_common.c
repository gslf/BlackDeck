/* BlackDeck - GAMES: helpers shared by all five games.
 *
 * Input with quit handling, the HUD line, message panels, the pause / game
 * over / title screens, and the paddle axis used by WALL and DUEL. */
#include <stdarg.h>
#include "apps/games/games_i.h"

bool games_quit;

/* ------------------------------------------------------------ input, time */

/* Wait up to `ms` milliseconds (-1 = forever) for a key; see games_i.h. */
int games_key(int ms)
{
    int k = in_get(ms);
    if (k == K_QUIT || sys_pending()) {
        games_quit = true;
        return K_QUIT;
    }
    if (k >= 'A' && k <= 'Z') {
        k += 32;                             /* fold to lower case */
    }
    return k;
}

/* Swallow input for `ms` milliseconds; false = must quit. */
bool games_nap(int ms)
{
    uint32_t end = hal_ms() + (uint32_t)ms;
    int left;
    while ((left = (int)(end - hal_ms())) > 0) {
        games_key(left);
        if (games_quit) {
            return false;
        }
    }
    return true;
}

/* -------------------------------------------------------------- drawing */

/* Draw `s` horizontally centered at pixel row `y`, on the background color. */
void games_ctext(int y, const char *s, color_t fg)
{
    gfx_text((LCD_W - utf8_len(s) * FW) / 2, y, s, fg, T.bg);
}

/* Draw ASCII text magnified `scale` times with the current UI font.
 * Control characters are skipped (they take no space). */
void games_big_text(int x, int y, const char *s, int scale, color_t c)
{
    const bd_font_t *font = FW == 8 ? &font8x16 : &font6x12;
    for (; *s; s++, x += FW * scale) {
        int ch = (uint8_t)*s;
        if (ch < 0x20) {
            continue;
        }
        gfx_bitmap(x, y, FW, FH, font->data + (ch - 0x20) * FH, scale, c);
    }
}

/* Text currently shown in the HUD, to skip repaints when nothing changed. */
static char hud_last[72];

/* Forget what the HUD shows. "\x01" can never equal a formatted HUD text, so
 * the next games_hud() call always repaints. */
void games_hud_reset(void)
{
    hud_last[0] = 1;
    hud_last[1] = 0;
}

/* Top status line: inverted name tag on the left, formatted text on the right,
 * a blank row and a dim rule underneath. */
void games_hud(const char *name, const char *fmt, ...)
{
    char text[72];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    if (!strcmp(text, hud_last)) {
        return;
    }
    bd_strlcpy(hud_last, text, sizeof hud_last);

    int name_len = utf8_len(name);
    int tag_w = (name_len + 2) * FW;         /* the name with one cell of padding each side */
    int text_len = utf8_len(text);
    gfx_fill(0, 0, tag_w, FH, T.fg);
    gfx_text(FW, 0, name, T.bg, T.fg);
    gfx_fill(tag_w, 0, LCD_W - tag_w, FH, T.bg);
    gfx_text(MAX(tag_w + FW, LCD_W - 3 - text_len * FW), 0, text, T.fg, T.bg);
    gfx_fill(0, FH, LCD_W, 1, T.bg);
    gfx_fill(0, FH + 1, LCD_W, 1, T.dim);
}

/* Centered message box: title + up to three lines (the last one is dimmed). */
void games_panel(const char *title, const char *l1, const char *l2, const char *l3)
{
    const char *line[3] = { l1, l2, l3 };
    int n = 0;                               /* index of the last used line + 1 */
    int w = utf8_len(title);                 /* widest text, in characters */
    for (int i = 0; i < 3; i++) {
        if (line[i]) {
            n = i + 1;
            w = MAX(w, utf8_len(line[i]));
        }
    }
    int pw = MIN((w + 4) * FW, LCD_W - 8);
    int ph = FH * (n + 1) + 22;
    int x = (LCD_W - pw) / 2;
    int y = (LCD_H - ph) / 2;
    gfx_fill(x - 4, y - 4, pw + 8, ph + 8, T.bg);           /* clear a margin around the box */
    gfx_rect(x, y, pw, ph, T.fg);                           /* double frame */
    gfx_rect(x + 2, y + 2, pw - 4, ph - 4, T.dim);
    games_ctext(y + 7, title, T.hi);
    gfx_fill(x + 8, y + 10 + FH, pw - 16, 1, T.dim);        /* rule under the title */
    for (int i = 0; i < n; i++) {
        if (line[i]) {
            games_ctext(y + 15 + FH + i * FH, line[i], i == n - 1 && n > 1 ? T.dim : T.fg);
        }
    }
}

/* --------------------------------------------------------- common screens */

/* PAUSED box. false = leave the game; true = resume (the caller redraws everything). */
bool games_pause(void)
{
    games_panel("PAUSED", "p / enter: resume", "hold" G_DOT ": leave game", NULL);
    for (;;) {
        int k = games_key(-1);
        if (games_quit || IS_BACK(k)) {
            return false;
        }
        if (k == 'p' || games_is_go(k) || k == ' ') {
            return true;
        }
    }
}

/* Records the score, shows the verdict; true = play again. */
bool games_over(int g, uint32_t score, const char *title)
{
    char score_line[32], high_line[32];
    bool record = score > cfg.hiscore[g];
    if (record) {
        cfg.hiscore[g] = score;
        cfg_save();
    }
    snprintf(score_line, sizeof score_line, "SCORE %06u", (unsigned)score);
    if (record) {
        snprintf(high_line, sizeof high_line, "NEW HIGH SCORE!");
    } else {
        snprintf(high_line, sizeof high_line, "HIGH  %06u", (unsigned)cfg.hiscore[g]);
    }
    games_panel(title, score_line, high_line, "enter: again   hold" G_DOT ": menu");
    if (record) {
        sys_beep(1320, 120);
    }
    if (!games_nap(350)) {                   /* ignore keys still being mashed from the game */
        return false;
    }
    for (;;) {
        int k = games_key(-1);
        if (games_quit || IS_BACK(k) || k == K_BKSP) {
            return false;
        }
        if (games_is_go(k)) {
            return true;
        }
    }
}

/* Title card: big name, tagline, "keys|what" help lines; false = back. */
bool games_intro(int g, const char *const *help, int n)
{
    char hi[24];
    const char *name = games_info[g].name;
    ui_nobar();
    gfx_clear(T.bg);
    gfx_text(4, 4, "BLACKDECK ARCADE", T.dim, T.bg);
    snprintf(hi, sizeof hi, "HI %06u", (unsigned)cfg.hiscore[g]);
    gfx_text(LCD_W - 4 - utf8_len(hi) * FW, 4, hi, T.dim, T.bg);

    int scale = 3;
    int title_w = (int)strlen(name) * FW * scale;
    int y = FH + 14;
    games_big_text((LCD_W - title_w) / 2, y, name, scale, T.hi);
    y += FH * scale + 3;
    gfx_fill(24, y, LCD_W - 48, 1, T.dim);
    y += 6;
    games_ctext(y, games_info[g].desc, T.fg);
    y += FH + 8;

    /* help table: keys right-aligned against the screen centre, meaning to the right of it */
    for (int i = 0; i < n; i++, y += FH) {
        char keys[32];
        const char *bar = strchr(help[i], '|');
        if (!bar) {
            continue;
        }
        size_t keys_len = MIN((size_t)(bar - help[i]), sizeof keys - 1);
        memcpy(keys, help[i], keys_len);
        keys[keys_len] = 0;
        gfx_text(LCD_W / 2 - FW - utf8_len(keys) * FW, y, keys, T.fg, T.bg);
        gfx_text(LCD_W / 2 + FW, y, bar + 1, T.dim, T.bg);
    }

    /* blink "press a key" until one arrives */
    for (bool on = true;; on = !on) {
        games_ctext(LCD_H - FH - 5, "press a key", on ? T.hi : T.bg);
        int k = games_key(450);
        if (games_quit || IS_BACK(k) || k == K_BKSP) {
            return false;
        }
        if (k) {
            return true;
        }
    }
}

/* --------------------------------------------------------- paddle helper */

/* Nudge the target by `d` pixels. A glide in progress is cancelled first, so
 * the nudge starts from where the paddle is now. */
void games_slide_step(slide_t *s, int d)
{
    if (s->glide) {
        s->glide = 0;
        s->tgt = s->pos;
    }
    s->tgt = CLAMP(s->tgt + d, s->lo, s->hi);
}

/* Start a continuous glide (dir = -1 / +1) or stop where the paddle is (dir = 0). */
void games_slide_glide(slide_t *s, int dir)
{
    s->glide = dir;
    if (!dir) {
        s->tgt = s->pos;
    }
}

/* One frame of paddle movement; a glide ends by itself at either end of the range. */
void games_slide_tick(slide_t *s, int vmax, int vglide)
{
    if (s->glide) {
        s->tgt = CLAMP(s->pos + s->glide * vglide, s->lo, s->hi);
    }
    int d = s->tgt - s->pos;
    s->pos += CLAMP(d, -vmax, vmax);
    if (s->glide && (s->pos <= s->lo || s->pos >= s->hi)) {
        s->glide = 0;
    }
}

/* Unit directions (x256) for paddle returns: sin, cos of 5/15/30/45/56 deg. */
const int16_t games_ball_dir[G_BALL_DIRS][2] = {
    { 22, 255 }, { 66, 247 }, { 128, 222 }, { 181, 181 }, { 212, 143 },
};
