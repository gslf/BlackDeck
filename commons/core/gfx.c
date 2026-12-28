/* BlackDeck - graphics: framebuffer, dirty tracking, drawing primitives, glyphs.
 *
 * Everything is drawn into gfx_fb, a plain RGB565 array. Each drawing function
 * records which pixels it touched as one dirty span per screen row, and
 * gfx_flush() sends only those to the panel, after dropping whatever turns
 * out to be identical to what the panel already shows (the "shadow" copy).
 * This is what lets apps redraw their whole screen on every key press without
 * paying for it on the slow SPI bus.
 *
 * The character-cell layer built on top of this (tui_*) and the UTF-8 mapping
 * are in text.c. */
#include "core/bd.h"
#if BD_TOUCH_KEYS
#include "app/softkeys.h"
#endif
#include "hal/hal.h"

#define FB_BYTES (LCD_W * LCD_H * sizeof(uint16_t))
#define FONT_FIRST_CH 0x20                   /* code of the first glyph in a font */

uint16_t *gfx_fb;
#ifdef BD_SIM
uint64_t sim_gfx_scan, sim_gfx_fill;
#endif
int FW, FH, COLS, ROWS, OX;
static const bd_font_t *font = &FONT_SMALL;
theme_t T;

/*                       background           text                 dimmed               highlight */
const theme_t themes[N_THEMES] = {
    { "DECK",  RGB(0, 0, 0),       RGB(204, 204, 204), RGB(104, 104, 104), RGB(255, 176, 0) },
    { "AMBER", RGB(0, 0, 0),       RGB(255, 176, 0),   RGB(128, 84, 0),    RGB(255, 232, 170) },
    { "GREEN", RGB(0, 0, 0),       RGB(51, 255, 102),  RGB(24, 124, 50),   RGB(210, 255, 220) },
    { "ICE",   RGB(0, 8, 16),      RGB(127, 219, 255), RGB(58, 110, 132),  RGB(255, 255, 255) },
    { "MONO",  RGB(0, 0, 0),       RGB(232, 232, 232), RGB(120, 120, 120), RGB(255, 255, 255) },
    { "PAPER", RGB(236, 232, 220), RGB(24, 24, 24),    RGB(132, 128, 116), RGB(176, 0, 0) },
};

static int dirty_first = LCD_H, dirty_end;
static bool force_panel;
static uint16_t *shadow;                    /* what the panel currently shows */
/* per-row dirty span: first and last changed x of each row */
static uint16_t dirty_x0[LCD_H], dirty_x1[LCD_H];        /* dirty_x1 < dirty_x0 => clean */

/* ------------------------------------------------------- setup and flush */

/* Allocate the framebuffer (required) and the shadow copy (optional: without
 * it flushing still works, it just sends every dirty span as it is). */
bool gfx_init(void)
{
    gfx_fb = malloc(FB_BYTES);
    if (!gfx_fb)
        return false;
#if BD_TOUCH_KEYS
    if (!softkeys_init())
        return false;
#endif
    T = themes[0];
    gfx_set_font(0);
    shadow = malloc(FB_BYTES);
#if BD_TOUCH_KEYS
    if (!shadow) return false;                /* composed panel image */
#endif
    if (shadow)
        memset(shadow, 0xA5, FB_BYTES);       /* a pattern no cleared screen has: the first flush sends all */
    memset(gfx_fb, 0, FB_BYTES);
    force_panel = true;
    gfx_dirty(0, 0, LCD_W, LCD_H);
    return true;
}

/* Select the font (0 = small, anything else = large) and derive the text grid
 * from it; the grid is centred horizontally. */
void gfx_set_font(int idx)
{
    font = idx ? &FONT_LARGE : &FONT_SMALL;
    FW = font->w;
    FH = font->h;
    COLS = LCD_W / FW;
    ROWS = LCD_H / FH;
    OX = (LCD_W - COLS * FW) / 2;
}

/* Mark a rectangle (clipped to the screen) as changed: widen the dirty span
 * of each of its rows. */
void gfx_dirty(int x, int y, int w, int h)
{
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > LCD_W)
        w = LCD_W - x;
    if (y + h > LCD_H)
        h = LCD_H - y;
    if (w <= 0 || h <= 0)
        return;
#if BD_TOUCH_KEYS
    if (softkeys_drawing) return;
#endif
    dirty_first = MIN(dirty_first, y);
    dirty_end = MAX(dirty_end, y + h);
    uint16_t first = (uint16_t)x, last = (uint16_t)(x + w - 1);
    for (int r = y; r < y + h; r++) {
        if (dirty_x1[r] < dirty_x0[r]) {      /* row was clean */
            dirty_x0[r] = first;
            dirty_x1[r] = last;
        } else {
            if (first < dirty_x0[r])
                dirty_x0[r] = first;
            if (last > dirty_x1[r])
                dirty_x1[r] = last;
        }
    }
}

/* The shadow copy mirrors what the panel shows. Flushing compares against it
 * and sends only the pixels that really changed, so apps may clear and redraw
 * a whole screen per keypress and still put just a few glyphs on the SPI bus.
 *
 * Consecutive changed rows are sent together as one band, as wide as the
 * widest of their spans. */
void gfx_flush(void)
{
#if BD_TOUCH_KEYS
    softkeys_prepare();
#endif
    int y = dirty_first;
    while (y < dirty_end) {
        int band_y0 = -1, band_x0 = LCD_W, band_x1 = -1;
        for (; y < dirty_end; y++) {
            if (dirty_x1[y] < dirty_x0[y]) {  /* clean row: it ends the band, if one is open */
                if (band_y0 >= 0)
                    break;
                continue;
            }
            int x0 = dirty_x0[y], x1 = dirty_x1[y];
            dirty_x0[y] = 1;                  /* mark the row clean */
            dirty_x1[y] = 0;
#ifdef BD_SIM
            sim_gfx_scan += x1 - x0 + 1;
#endif
            if (shadow) {
                /* shrink the span from both ends to the pixels that really differ */
                const uint16_t *f = gfx_fb + y * LCD_W;
                uint16_t *s = shadow + y * LCD_W;
#if BD_TOUCH_KEYS
                f = softkeys_row(y, x0, x1, f);
#endif
                if (!force_panel) {
                    if (x1 - x0 >= 64 && !memcmp(f + x0, s + x0, (x1 - x0 + 1) * sizeof *s))
                        x0 = x1 + 1;
                    while (x0 <= x1 && f[x0] == s[x0])
                        x0++;
                    while (x1 >= x0 && f[x1] == s[x1])
                        x1--;
                }
                if (x0 > x1) {                /* nothing changed after all */
                    if (band_y0 >= 0)
                        break;
                    continue;
                }
                memcpy(s + x0, f + x0, (size_t)(x1 - x0 + 1) * sizeof(uint16_t));
            }
            if (band_y0 < 0)
                band_y0 = y;
            if (x0 < band_x0)
                band_x0 = x0;
            if (x1 > band_x1)
                band_x1 = x1;
        }
        if (band_y0 < 0)
            break;
        /* rows band_y0..y-1 form one band */
        hal_lcd_blit(band_x0, band_y0, band_x1 - band_x0 + 1, y - band_y0, shadow ? shadow : gfx_fb);
    }
    dirty_first = LCD_H;
    dirty_end = 0;
    force_panel = false;
}

/* after the panel lost its contents (sleep, re-init): resend everything */
void gfx_invalidate(void)
{
    force_panel = true;
    gfx_dirty(0, 0, LCD_W, LCD_H);
}

/* ------------------------------------------------------------ primitives */

/* Fill a rectangle (clipped to the screen) with one color. */
void gfx_fill(int x, int y, int w, int h, color_t c)
{
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > LCD_W)
        w = LCD_W - x;
    if (y + h > LCD_H)
        h = LCD_H - y;
    if (w <= 0 || h <= 0)
        return;
#ifdef BD_SIM
    sim_gfx_fill += w * h;
#endif
    /* only rows that really change are marked dirty: redrawing a whole
     * screen every keypress then costs almost nothing on the SPI bus */
    for (int r = y; r < y + h; r++) {
        uint16_t *p = gfx_fb + r * LCD_W + x;
        int first = 0, last = w - 1;          /* first and last pixel of the row not yet of color c */
        while (first < w && p[first] == c)
            first++;
        if (first == w)
            continue;
        while (p[last] == c)
            last--;
        for (int i = first; i <= last; i++)
            p[i] = c;
        gfx_dirty(x + first, r, last - first + 1, 1);
    }
}

/* Fill the whole screen. */
void gfx_clear(color_t c)
{
    gfx_fill(0, 0, LCD_W, LCD_H, c);
}

/* Set one pixel; off-screen coordinates are ignored. */
void gfx_pixel(int x, int y, color_t c)
{
    if ((unsigned)x >= LCD_W || (unsigned)y >= LCD_H)
        return;
    gfx_fb[y * LCD_W + x] = c;
    gfx_dirty(x, y, 1, 1);
}

/* Line from (x0,y0) to (x1,y1), both ends included (Bresenham). */
void gfx_line(int x0, int y0, int x1, int y1, color_t c)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    /* the guard bounds the work when the end points are far off the screen */
    for (int guard = 0; guard < 2 * (LCD_W + LCD_H) + 4096; guard++) {
        gfx_pixel(x0, y0, c);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

/* Outline of a rectangle, one pixel thick. */
void gfx_rect(int x, int y, int w, int h, color_t c)
{
    if (w <= 0 || h <= 0)
        return;
    gfx_fill(x, y, w, 1, c);
    gfx_fill(x, y + h - 1, w, 1, c);
    gfx_fill(x, y, 1, h, c);
    gfx_fill(x + w - 1, y, 1, h, c);
}

/* Copy a w x h image of RGB565 pixels to (x,y), clipped to the screen. */
void gfx_blit(int x, int y, int w, int h, const uint16_t *src)
{
    for (int r = 0; r < h; r++) {
        int yy = y + r;
        if ((unsigned)yy >= LCD_H)
            continue;
        int x0 = x, n = w;
        const uint16_t *s = src + r * w;
        if (x0 < 0) {                         /* skip the part left of the screen */
            s -= x0;
            n += x0;
            x0 = 0;
        }
        if (x0 + n > LCD_W)
            n = LCD_W - x0;
        if (n > 0)
            memcpy(gfx_fb + yy * LCD_W + x0, s, n * sizeof(uint16_t));
    }
    gfx_dirty(x, y, w, h);
}

/* Draw a 1 bit per pixel sprite: w x h bits, most significant bit first, each
 * row starting on a new byte. Set bits are painted in color c as scale x scale
 * squares; clear bits leave the screen alone. */
void gfx_bitmap(int x, int y, int w, int h, const uint8_t *bits, int scale, color_t c)
{
    int stride = (w + 7) / 8;                 /* bytes per row */
    for (int r = 0; r < h; r++) {
        for (int i = 0; i < w; i++) {
            if (bits[r * stride + i / 8] & (0x80 >> (i & 7))) {
                if (scale == 1)
                    gfx_pixel(x + i, y + r, c);
                else
                    gfx_fill(x + i * scale, y + r * scale, scale, scale, c);
            }
        }
    }
}

/* ---------------------------------------------------------------- glyphs */

/* Draw the glyph of 8-bit character code `ch` in the current font with its
 * top left corner at (x,y), in color fg over bg. Codes outside the charset
 * are drawn as '?'. */
void gfx_char(int x, int y, int ch, color_t fg, color_t bg)
{
    if (ch < FONT_FIRST_CH || ch > 0xFF)
        ch = '?';
    int stride = (FW + 7) / 8;
    const uint8_t *glyph = font->data + (ch - FONT_FIRST_CH) * FH * stride;
    if (x < 0 || y < 0 || x + FW > LCD_W || y + FH > LCD_H)
        return;                               /* no partial glyphs */
    uint16_t diff = 0;                        /* becomes non-zero if any pixel changes */
    for (int r = 0; r < FH; r++) {
        uint16_t *p = gfx_fb + (y + r) * LCD_W + x;
        uint16_t b = glyph[r * stride] << 8;
        if (stride == 2)
            b |= glyph[r * stride + 1];
        for (int i = 0; i < FW; i++, b <<= 1) {
            uint16_t v = (b & 0x8000) ? fg : bg;
            diff |= p[i] ^ v;
            p[i] = v;
        }
    }
    if (diff)
        gfx_dirty(x, y, FW, FH);              /* unchanged cells cost no SPI traffic */
}

/* Draw a UTF-8 string starting at pixel (x,y). Returns the x just after the last glyph. */
int gfx_text(int x, int y, const char *s, color_t fg, color_t bg)
{
    const char *e = s + strlen(s);
    int adv;
    while (s < e) {
        int ch = utf8_dec(s, e, &adv);
        s += adv;
        gfx_char(x, y, ch, fg, bg);
        x += FW;
    }
    return x;
}

/* ----------------------------------------------------- screen snapshots */

/* Copy the framebuffer to a new malloc'd buffer; NULL if there is no memory. */
uint16_t *gfx_save(void)
{
    uint16_t *p = malloc(FB_BYTES);
    if (p)
        memcpy(p, gfx_fb, FB_BYTES);
    return p;
}

/* Put a snapshot from gfx_save() back on the screen and free it. NULL is ignored. */
void gfx_restore(uint16_t *snap)
{
    if (!snap)
        return;
    memcpy(gfx_fb, snap, FB_BYTES);
    free(snap);
    gfx_dirty(0, 0, LCD_W, LCD_H);
}
