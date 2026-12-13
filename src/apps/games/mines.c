/* BlackDeck - GAMES: MINES. Clear the field, trust the numbers.
 *
 * Classic minesweeper in three field sizes. Each cell is one byte: the count
 * of neighbouring mines in the low nibble plus state flags. The mines are
 * placed on the first dig, never on or next to the cell dug, and the clock
 * starts then. The score rewards speed; a lost field scores nothing. */
#include "apps/games/games_i.h"

#define MN_MAXW 18                           /* largest field, cells */
#define MN_MAXH 12
#define MN_N (MN_MAXW * MN_MAXH)
#define MN_MAX_CELL_PX 22                    /* largest cell size, px */
#define MN_SIZES 3

/* Bits of a cell byte. */
enum {
    M_CNT = 0x0F,                            /* number of mines around (0..8) */
    M_MINE = 0x10,
    M_OPEN = 0x20,
    M_FLAG = 0x40,
    M_SEEN = 0x80,                           /* already queued by the flood fill */
};

/* The field sizes offered before each game. */
static const struct {
    uint8_t w, h, mines;
    const char *name;
} mn_size[MN_SIZES] = {
    { 9, 9, 10, "SMALL    9x9   10 mines" },
    { 14, 10, 24, "MEDIUM  14x10  24 mines" },
    { MN_MAXW, MN_MAXH, 40, "LARGE   18x12  40 mines" },
};

typedef struct {
    uint8_t cell[MN_N];                      /* M_* bits, row by row */
    uint16_t stack[MN_N];                    /* work stack of the flood fill */
    int w, h, n;                             /* field size in cells, n = w * h */
    int mines;                               /* mines in the field */
    int cell_px;                             /* cell pitch, px (the last pixel is the grid gap) */
    int x0, y0;                              /* top-left pixel of the field */
    int cursor;                              /* cell under the cursor */
    int nopen, nflag;                        /* opened cells, flags planted */
    int boom;                                /* the mine that was dug up, -1 = none */
    bool placed;                             /* mines are laid (after the first dig) */
    bool over;                               /* game ended: reveal the mines */
} mines_t;

static mines_t mn;

/* Repaint cell `i`, including the cursor ring if it is the current cell. */
static void mn_draw(int i)
{
    int cs = mn.cell_px;
    int x = mn.x0 + (i % mn.w) * cs, y = mn.y0 + (i / mn.w) * cs;
    int in = cs - 1;                         /* painted size of a cell */
    int gx = x + (in - FW + 1) / 2, gy = y + (in - FH + 1) / 2;         /* glyph, centered */
    uint8_t c = mn.cell[i];
    gfx_rect(x - 1, y - 1, cs + 1, cs + 1, T.bg);           /* cursor ring off */
    if (mn.over && (c & M_MINE) && !(c & M_FLAG)) {         /* revealed mine */
        bool boom = i == mn.boom;
        gfx_fill(x, y, in, in, boom ? T.hi : T.bg);
        gfx_char(gx, gy, '*', boom ? T.bg : T.fg, boom ? T.hi : T.bg);
    } else if (c & M_OPEN) {                                /* number, or a dot for zero */
        gfx_fill(x, y, in, in, T.bg);
        if (c & M_CNT) {
            gfx_char(gx, gy, '0' + (c & M_CNT), (c & M_CNT) >= 3 ? T.hi : T.fg, T.bg);
        } else {
            gfx_pixel(x + in / 2, y + in / 2, T.dim);
        }
    } else {                                                /* covered, maybe flagged */
        gfx_fill(x, y, in, in, T.dim);
        if (c & M_FLAG) {
            bool wrong = mn.over && !(c & M_MINE);          /* a flag where there was no mine */
            gfx_char(gx, gy, wrong ? 'x' : CH_TRI_R, wrong ? T.bg : T.hi, T.dim);
        }
    }
    if (i == mn.cursor && !mn.over) {
        gfx_rect(x - 1, y - 1, cs + 1, cs + 1, T.hi);
        gfx_rect(x, y, in, in, T.hi);
    }
}

/* Redraw the whole field. The cursor cell goes last so that its ring is not
 * overdrawn by its neighbours. */
static void mn_draw_all(void)
{
    gfx_fill(0, G_TOP - 2, LCD_W, LCD_H - G_TOP + 2, T.bg);
    for (int i = 0; i < mn.n; i++) {
        if (i != mn.cursor) {
            mn_draw(i);
        }
    }
    mn_draw(mn.cursor);
    games_ctext(LCD_H - FH, "wasd enter:dig f:flag p:pause ^q:leave", T.dim);
    games_hud_reset();
}

/* Visit the up-to-8 neighbours of cell i: runs the following statement once
 * for each, with `j` (declared by the macro) set to the neighbour's index.
 * _d walks the 3x3 block around i, skipping the centre and cells off the field. */
#define MN_EACH(i, j) \
    for (int _d = 0, j; _d < 9; _d++) \
        if (_d != 4 && (i) % mn.w + _d % 3 - 1 >= 0 && (i) % mn.w + _d % 3 - 1 < mn.w && \
            (i) / mn.w + _d / 3 - 1 >= 0 && (i) / mn.w + _d / 3 - 1 < mn.h && \
            ((j) = (i) + (_d / 3 - 1) * mn.w + _d % 3 - 1, true))

/* Lay the mines at random, keeping cell `safe` and its neighbours clear, then
 * compute every cell's neighbour count. */
static void mn_place(int safe)
{
    int left = mn.mines, guard = 0;
    while (left > 0 && guard++ < 20000) {    /* the guard bounds the loop on a crowded field */
        int c = (int)(bd_rand() % (uint32_t)mn.n);
        int dx = abs(c % mn.w - safe % mn.w), dy = abs(c / mn.w - safe / mn.w);
        if ((mn.cell[c] & M_MINE) || (dx <= 1 && dy <= 1)) {
            continue;
        }
        mn.cell[c] |= M_MINE;
        left--;
    }
    mn.mines -= left;                        /* count only the mines actually placed */
    for (int i = 0; i < mn.n; i++) {
        int cnt = 0;
        MN_EACH(i, j) cnt += (mn.cell[j] & M_MINE) != 0;
        mn.cell[i] = (uint8_t)((mn.cell[i] & ~M_CNT) | cnt);
    }
    mn.placed = true;
}

/* Open a cell and flood outward from empty ones (explicit stack, each cell
 * queued once). Opening a mine ends the game. */
static void mn_open(int start)
{
    int sp = 0;
    if (mn.cell[start] & (M_OPEN | M_FLAG)) {
        return;
    }
    if (!mn.placed) {
        mn_place(start);
    }
    if (mn.cell[start] & M_MINE) {
        mn.over = true;
        mn.boom = start;
        return;
    }
    mn.cell[start] |= M_SEEN;
    mn.stack[sp++] = (uint16_t)start;
    while (sp > 0) {
        int i = mn.stack[--sp];
        mn.cell[i] |= M_OPEN;
        mn.nopen++;
        mn_draw(i);
        if (mn.cell[i] & M_CNT) {
            continue;                        /* a number: the flood stops here */
        }
        MN_EACH(i, j) {
            if (!(mn.cell[j] & (M_OPEN | M_FLAG | M_SEEN | M_MINE)) && sp < MN_N) {
                mn.cell[j] |= M_SEEN;
                mn.stack[sp++] = (uint16_t)j;
            }
        }
    }
}

/* The "dig" action on cell `i`: open it if covered; on an open number, open
 * everything around it once the flags around it add up to the number. */
static void mn_action(int i)
{
    uint8_t c = mn.cell[i];
    if (c & M_FLAG) {
        return;
    }
    if (!(c & M_OPEN)) {
        mn_open(i);
        sys_beep(700, 10);
        return;
    }
    int flags = 0;                           /* on a number: open around it when the flags add up */
    MN_EACH(i, j) flags += (mn.cell[j] & M_FLAG) != 0;
    if (!(c & M_CNT) || flags != (c & M_CNT)) {
        return;
    }
    MN_EACH(i, j) {
        if (!mn.over) {
            mn_open(j);
        }
    }
}

/* Start a new field of size index `sz` (0..2), sized and centered on the screen. */
static void mn_init(int sz)
{
    memset(&mn, 0, sizeof mn);
    sz = CLAMP(sz, 0, MN_SIZES - 1);
    mn.w = mn_size[sz].w;
    mn.h = mn_size[sz].h;
    mn.n = mn.w * mn.h;
    mn.mines = mn_size[sz].mines;
    mn.cell_px = MIN(MN_MAX_CELL_PX, MIN((LCD_W - 8) / mn.w, (LCD_H - FH - G_TOP - 6) / mn.h));
    mn.x0 = (LCD_W - mn.w * mn.cell_px) / 2 + 1;
    mn.y0 = G_TOP + (LCD_H - FH - G_TOP - mn.h * mn.cell_px) / 2 + 1;
    mn.cursor = (mn.h / 2) * mn.w + mn.w / 2;
    mn.boom = -1;
}

/* Play one field of size index `sz`. Returns true to play again, false to leave. */
static bool mines_play(int sz)
{
    mn_init(sz);
    mn_draw_all();
    uint32_t t0 = 0;                         /* hal_ms() when the clock started (first dig) */
    int secs = 0;
    bool won = false;
    while (!mn.over && !won) {
        if (mn.placed) {
            secs = MIN(999, (int)((hal_ms() - t0) / 1000));
        }
        /* "\xE2\x96\xB6" is the flag glyph: mines left to flag */
        games_hud("MINES", "\xE2\x96\xB6%02d  TIME %03d  HI %06u", mn.mines - mn.nflag, secs,
                  (unsigned)cfg.hiscore[G_MINES]);
        int k = games_key(200);              /* short wait, so the clock keeps ticking */
        int old = mn.cursor;
        int x = mn.cursor % mn.w, y = mn.cursor / mn.w;
        if (!k) {
            continue;
        }
        if (games_quit || IS_BACK(k)) {
            return false;
        }
        bool was_placed = mn.placed;
        if (k == 'p') {
            uint32_t paused_at = hal_ms();
            gfx_fill(0, G_TOP - 2, LCD_W, LCD_H - FH - G_TOP + 2, T.bg); /* no peeking while paused */
            if (!games_pause()) {
                return false;
            }
            t0 += hal_ms() - paused_at;      /* the pause does not count */
            mn_draw_all();
        } else if (k == K_UP || k == 'w' || k == 'i') {
            y = MAX(0, y - 1);
        } else if (k == K_DOWN || k == 's' || k == 'k') {
            y = MIN(mn.h - 1, y + 1);
        } else if (k == K_LEFT || k == 'a' || k == 'j') {
            x = MAX(0, x - 1);
        } else if (k == K_RIGHT || k == 'd' || k == 'l') {
            x = MIN(mn.w - 1, x + 1);
        } else if (games_is_go(k) || k == ' ' || k == 'e') {
            mn_action(mn.cursor);
        } else if (k == 'f' || k == 'x') {
            if (!(mn.cell[mn.cursor] & M_OPEN)) {
                mn.cell[mn.cursor] ^= M_FLAG;
                mn.nflag += mn.cell[mn.cursor] & M_FLAG ? 1 : -1;
                sys_beep(500, 10);
            }
        } else if (k == K_TOUCH) {
            int tx = (in_tx - mn.x0) / mn.cell_px, ty = (in_ty - mn.y0) / mn.cell_px;
            if (in_tx >= mn.x0 && in_ty >= mn.y0 && tx < mn.w && ty < mn.h) {
                if (ty * mn.w + tx == mn.cursor) {
                    mn_action(mn.cursor);    /* tap = aim, tap again = dig */
                } else {
                    x = tx;
                    y = ty;
                }
            }
        }
        if (!was_placed && mn.placed) {
            t0 = hal_ms();                   /* first dig: start the clock */
        }
        mn.cursor = y * mn.w + x;
        if (old != mn.cursor) {
            mn_draw(old);
        }
        mn_draw(mn.cursor);
        won = !mn.over && mn.placed && mn.nopen >= mn.n - mn.mines;
    }

    /* reveal the field */
    uint32_t score = 0;
    mn.over = true;
    if (won) {
        for (int i = 0; i < mn.n; i++) {     /* show every mine as flagged */
            if (mn.cell[i] & M_MINE) {
                mn.cell[i] |= M_FLAG;
            }
        }
        /* 100 per mine, minus 2 per second, never less than 10 per mine */
        score = (uint32_t)MAX(mn.mines * 10, mn.mines * 100 - secs * 2);
        sys_beep(1320, 150);
    } else {
        sys_beep(120, 400);
    }
    for (int i = 0; i < mn.n; i++) {
        mn_draw(i);
    }
    games_hud("MINES", "%s  TIME %03d  " G_DOT " press a key", won ? "CLEARED" : "BOOM!", secs);
    if (!games_nap(400)) {
        return false;
    }
    int k = games_key(-1);
    if (IS_BACK(k)) {
        return false;
    }
    return games_over(G_MINES, score, won ? "FIELD CLEARED" : "BOOM!");
}

/* MINES: title card, field size menu, then rounds until the player leaves. */
void games_run_mines(void)
{
    static const char *const help[] = {
        "arrows / w a s d|move", "enter / click|dig", "... on a number|dig around it", "f|flag",
        "p|pause",
    };
    static int last = 0;                     /* size chosen last time: preselected in the menu */
    const char *items[MN_SIZES];
    if (!games_intro(G_MINES, help, ARRAY_N(help))) {
        return;
    }
    for (int i = 0; i < MN_SIZES; i++) {
        items[i] = mn_size[i].name;
    }
    gfx_clear(T.bg);
    games_ctext(LCD_H - 2 * FH, "enter: select field", T.fg);
    games_ctext(LCD_H - FH, "^q: leave game", T.dim);
    int sz = ui_menu("FIELD", items, MN_SIZES, last);
    if (sys_pending()) {
        games_quit = true;
    }
    if (sz < 0 || games_quit) {
        return;
    }
    last = sz;
    while (mines_play(sz)) {
    }
}
