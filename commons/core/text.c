/* BlackDeck - text: UTF-8 to the 8-bit charset, and the character-cell grid.
 *
 * The fonts hold 224 glyphs (codes 0x20..0xFF): ASCII, 32 symbols at
 * 0x80..0x9F (box drawing, blocks, arrows...) and Latin-1 at 0xA0..0xFF.
 * Strings are UTF-8 everywhere in the firmware; utf8_dec() maps each
 * character to that charset as it is drawn.
 *
 * The tui_* functions draw in character cells, (column,row) in the COLS x ROWS
 * grid of the current font, with colors taken from the active theme. They sit
 * on the pixel primitives of gfx.c. */
#include <stdarg.h>
#include "core/bd.h"

#define SYM_FIRST 0x80                       /* charset code of the first symbol glyph */
#define N_SYM     32

/* Unicode code point of each symbol glyph, in charset order (see the CH_ enum in bd.h). */
static const uint16_t sym_cp[N_SYM] = {
    0x2500, 0x2502, 0x250C, 0x2510, 0x2514, 0x2518, 0x251C, 0x2524, 0x252C, 0x2534, 0x253C,
    0x2550, 0x2588, 0x2580, 0x2584, 0x258C, 0x2590, 0x2591, 0x2592, 0x2593, 0x2190, 0x2191,
    0x2192, 0x2193, 0x2022, 0x25B6, 0x25C0, 0x25B2, 0x25BC, 0x25A0, 0x2026, 0x2713
};

/* ----------------------------------------------------------------- UTF-8 */

/* What a byte that is not valid UTF-8 is shown as: itself if it could be
 * Latin-1 text, '?' otherwise. */
static int stray_byte(uint8_t b)
{
    return b >= 0xA0 ? b : '?';
}

/* Decode the UTF-8 sequence at p (never reading at or beyond `end`) and return
 * its code in the 8-bit charset; *adv receives the number of bytes consumed,
 * always at least 1. Control characters become spaces, characters without a
 * glyph '?', and invalid sequences are taken one byte at a time. */
int utf8_dec(const char *p, const char *end, int *adv)
{
    const uint8_t *s = (const uint8_t *)p;
    int left = (int)(end - p), n = 1;         /* bytes available; length of this sequence */
    uint32_t cp = s[0];
    if (cp < 0x80) {                          /* ASCII */
        *adv = 1;
        return cp < 0x20 ? ' ' : (cp == 0x7F ? '?' : (int)cp);
    }
    if ((cp & 0xE0) == 0xC0) {                /* lead byte of a 2, 3 or 4 byte sequence */
        n = 2;
        cp &= 0x1F;
    } else if ((cp & 0xF0) == 0xE0) {
        n = 3;
        cp &= 0x0F;
    } else if ((cp & 0xF8) == 0xF0) {
        n = 4;
        cp &= 0x07;
    } else {                                  /* stray byte: treat as Latin-1 */
        *adv = 1;
        return stray_byte(s[0]);
    }
    if (left < n) {                           /* sequence cut short by the end of the text */
        *adv = 1;
        return stray_byte(s[0]);
    }
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) {          /* not a continuation byte */
            *adv = 1;
            return stray_byte(s[0]);
        }
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    *adv = n;

    /* code point -> charset */
    if (cp >= 0xA0 && cp < 0x100)
        return (int)cp;
    for (int i = 0; i < N_SYM; i++) {
        if (sym_cp[i] == cp)
            return SYM_FIRST + i;
    }
    if (cp == 0x2018 || cp == 0x2019)         /* typographic quotes and dashes -> ASCII */
        return '\'';
    if (cp == 0x201C || cp == 0x201D)
        return '"';
    if (cp == 0x2013 || cp == 0x2014)
        return '-';
    return '?';
}

/* Number of character cells a UTF-8 string takes on screen. */
int utf8_len(const char *s)
{
    const char *e = s + strlen(s);
    int n = 0, adv;
    while (s < e) {
        utf8_dec(s, e, &adv);
        s += adv;
        n++;
    }
    return n;
}

/* ------------------------------------------------------------ text grid */

/* Foreground and background color of a text attribute in the active theme. */
void tui_colors(int attr, color_t *fg, color_t *bg)
{
    switch (attr) {
    case A_DIM:  *fg = T.dim; *bg = T.bg;  break;
    case A_HI:   *fg = T.hi;  *bg = T.bg;  break;
    case A_INV:  *fg = T.bg;  *bg = T.fg;  break;
    case A_HINV: *fg = T.bg;  *bg = T.hi;  break;
    case A_DINV: *fg = T.bg;  *bg = T.dim; break;
    default:     *fg = T.fg;  *bg = T.bg;  break;
    }
}

/* Tall rows. Menus and lists are drawn with taller rows than plain text, so
 * that an entry is easier to hit with a finger: from grid row `tall_first` on,
 * every row takes TALL_H pixels instead of FH, with its text centred in it.
 * The mode is switched on only while a list is being drawn (tui_tall()). */
#define TALL_H (FH + FH / 2)                 /* pixel height of a tall row */
static int tall_first = -1;                  /* first tall grid row, -1 = mode off */

/* Draw rows from grid row `first_row` on as tall rows; -1 switches back to the
 * plain grid. Callers switch it off again before waiting for input: the bars
 * and the pop-ups are drawn on the plain grid. */
void tui_tall(int first_row)
{
    tall_first = first_row;
}

/* Pixel height of a tall row. */
int tui_tall_h(void)
{
    return TALL_H;
}

/* Top pixel and pixel height of grid row `row` in the current mode. */
static void row_span(int row, int *y, int *h)
{
    if (tall_first >= 0 && row >= tall_first) {
        *y = tall_first * FH + (row - tall_first) * TALL_H;
        *h = TALL_H;
    } else {
        *y = row * FH;
        *h = FH;
    }
}

/* Draw glyph `ch` in the cell at pixel column x of grid row `row`. In a tall
 * row the glyph is centred and the strips above and below it are filled with
 * the background; for the line and block symbols they repeat the first and
 * the last pixel row of the glyph instead, so frames and scrollbars stay joined. */
static void put_cell(int x, int row, int ch, color_t fg, color_t bg)
{
    int y, h;
    row_span(row, &y, &h);
    if (x < 0 || x + FW > LCD_W || y < 0 || y + h > LCD_H)
        return;
    int pad = (h - FH) / 2, gy = y + pad;     /* gy: top of the glyph */
    gfx_char(x, gy, ch, fg, bg);
    if (h == FH)
        return;
    if (ch >= SYM_FIRST && ch <= CH_SHADE3 && ch != CH_HLINE && ch != CH_DHLINE) {
        for (int r = y; r < y + h; r++) {
            if (r >= gy && r < gy + FH)
                continue;
            const uint16_t *src = gfx_fb + (r < gy ? gy : gy + FH - 1) * LCD_W + x;
            memcpy(gfx_fb + r * LCD_W + x, src, FW * sizeof *src);
        }
        gfx_dirty(x, y, FW, h);
    } else {
        gfx_fill(x, y, FW, pad, bg);
        gfx_fill(x, gy + FH, FW, h - FH - pad, bg);
    }
}

/* Draw the character with 8-bit code `ch` in one cell. Cells outside the grid are ignored. */
void tui_char(int col, int row, int ch, int attr)
{
    color_t fg, bg;
    if (col < 0 || col >= COLS || row < 0)
        return;
    tui_colors(attr, &fg, &bg);
    put_cell(OX + col * FW, row, ch, fg, bg);
}

/* Draw a UTF-8 string in exactly `width` cells starting at (col,row): a longer
 * string is cut and ends with an ellipsis, a shorter one is padded with spaces. */
void tui_textn(int col, int row, int width, const char *s, int attr)
{
    color_t fg, bg;
    int y, h;
    row_span(row, &y, &h);
    if (row < 0 || y + h > LCD_H)
        return;
    tui_colors(attr, &fg, &bg);
    const char *e = s + strlen(s);
    int adv, i = 0;
    for (; i < width; i++) {
        if (s == e) {
            int start = MAX(0, col + i), end = MIN(COLS, col + width);
            if (end > start)
                gfx_fill(OX + start * FW, y, (end - start) * FW, h, bg);
            break;
        }
        int ch = utf8_dec(s, e, &adv);
        s += adv;
        if (i == width - 1 && s < e)
            ch = CH_ELLIP;
        if (col + i >= 0 && col + i < COLS)
            put_cell(OX + (col + i) * FW, row, ch, fg, bg);
    }
    /* Erase the margins as well when removing a full-width selection. */
    if (OX && col == 0 && (bg != T.bg || width == COLS))
        gfx_fill(0, y, OX, h, bg);
    if (OX && col + width == COLS && (bg != T.bg || width == COLS))
        gfx_fill(OX + COLS * FW, y, LCD_W - OX - COLS * FW, h, bg);
}

/* Draw a UTF-8 string at (col,row), cut at the right edge of the grid. */
void tui_text(int col, int row, const char *s, int attr)
{
    tui_textn(col, row, MIN(utf8_len(s), COLS - col), s, attr);
}

/* printf at (col,row). The formatted text is limited to 159 bytes. */
void tui_printf(int col, int row, int attr, const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    tui_text(col, row, buf, attr);
}

/* Fill a block of w x h cells with the character `ch`. */
void tui_fill(int col, int row, int w, int h, int ch, int attr)
{
    for (int r = row; r < row + h; r++) {
        for (int c = col; c < col + w; c++)
            tui_char(c, r, ch, attr);
    }
}

/* Draw a w x h box (at least 2 x 2): line-drawing frame in `attr`, inside
 * cleared, and `title` (may be NULL) highlighted in the top edge when the box
 * is wide enough for it. */
void tui_box(int col, int row, int w, int h, const char *title, int attr)
{
    if (w < 2 || h < 2)
        return;
    tui_fill(col + 1, row + 1, w - 2, h - 2, ' ', A_NORM);
    for (int i = 1; i < w - 1; i++) {
        tui_char(col + i, row, CH_HLINE, attr);
        tui_char(col + i, row + h - 1, CH_HLINE, attr);
    }
    for (int i = 1; i < h - 1; i++) {
        tui_char(col, row + i, CH_VLINE, attr);
        tui_char(col + w - 1, row + i, CH_VLINE, attr);
    }
    tui_char(col, row, CH_TL, attr);
    tui_char(col + w - 1, row, CH_TR, attr);
    tui_char(col, row + h - 1, CH_BL, attr);
    tui_char(col + w - 1, row + h - 1, CH_BR, attr);
    if (title && *title && w > 6) {           /* " title " starting two cells into the top edge */
        tui_char(col + 2, row, ' ', attr);
        tui_textn(col + 3, row, MIN(utf8_len(title), w - 6), title, A_HI);
        tui_char(col + 3 + MIN(utf8_len(title), w - 6), row, ' ', attr);
    }
}
