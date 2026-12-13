/* BlackDeck - GAMES: STACK. Drop the blocks, clear the lines.
 *
 * A 12x20 well of 10-pixel cells. The board holds only locked blocks; the
 * falling piece and its landing ghost are overlaid at render time, and a
 * shadow copy of what is on screen (`shown`) lets st_render() repaint only
 * the cells that changed. */
#include "apps/games/games_i.h"

#define ST_W 12                              /* well size, cells */
#define ST_H 20
#define ST_CELL 10                           /* cell size, px */
#define ST_MAX_CLEAR 4                       /* most lines one piece can complete */
#define ST_LINES_PER_LEVEL 8
#define ST_SIDE_GAP 14                       /* px between the well and the side panel */

/* What a cell of the well can show. The board itself only stores EMPTY / LOCKED. */
enum { ST_EMPTY, ST_LOCKED, ST_FALLING, ST_GHOST, ST_CLEARING };

/* A piece in its spawn orientation: `cnt` cells with x,y inside an n x n
 * rotation box. */
typedef struct {
    uint8_t n, cnt;
    int8_t c[4][2];
} shape_t;

static const shape_t shapes[] = {
    { 4, 4, { { 0, 1 }, { 1, 1 }, { 2, 1 }, { 3, 1 } } },   /* I */
    { 2, 4, { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } } },   /* O */
    { 3, 4, { { 1, 0 }, { 0, 1 }, { 1, 1 }, { 2, 1 } } },   /* T */
    { 3, 4, { { 0, 0 }, { 0, 1 }, { 1, 1 }, { 2, 1 } } },   /* J */
    { 3, 4, { { 2, 0 }, { 0, 1 }, { 1, 1 }, { 2, 1 } } },   /* L */
    { 3, 4, { { 1, 0 }, { 2, 0 }, { 0, 1 }, { 1, 1 } } },   /* S */
    { 3, 4, { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 2, 1 } } },   /* Z */
    { 3, 3, { { 0, 1 }, { 1, 1 }, { 2, 1 } } },             /* small pieces: rarer */
    { 2, 3, { { 0, 0 }, { 0, 1 }, { 1, 1 } } },
    { 2, 2, { { 0, 0 }, { 1, 0 } } },
};
#define ST_BIG_SHAPES 7                      /* the first seven are the classic four-cell pieces */

typedef struct {
    uint8_t board[ST_H][ST_W];               /* locked blocks (ST_EMPTY / ST_LOCKED) */
    uint8_t shown[ST_H][ST_W];               /* what each cell currently shows on screen */
    int piece;                               /* falling shape index, -1 = none */
    int rot;                                 /* its rotation, quarter turns 0..3 */
    int x, y;                                /* its rotation box position in the well, cells */
    int next;                                /* shape index of the next piece */
    int lines, level;
    int bx, by;                              /* top-left pixel of the well */
    uint32_t score;
} stack_t;

static stack_t st;

/* Position (*x, *y) inside the rotation box of cell `i` of shape `p` after
 * `r` quarter turns. */
static void st_cell(int p, int r, int i, int *x, int *y)
{
    const shape_t *s = &shapes[p];
    int cx = s->c[i][0], cy = s->c[i][1];
    for (r &= 3; r > 0; r--) {
        int t = cx;
        cx = s->n - 1 - cy;
        cy = t;
    }
    *x = cx;
    *y = cy;
}

/* Can shape `p`, rotation `r`, sit with its box at (px, py)? Cells above the
 * top of the well are allowed (pieces enter from there). */
static bool st_fits(int p, int r, int px, int py)
{
    for (int i = 0; i < shapes[p].cnt; i++) {
        int x, y;
        st_cell(p, r, i, &x, &y);
        x += px;
        y += py;
        if (x < 0 || x >= ST_W || y >= ST_H) {
            return false;
        }
        if (y >= 0 && st.board[y][x]) {
            return false;
        }
    }
    return true;
}

/* Draw a random shape: each big piece has weight 3/24, each small one 1/24.
 * A draw equal to `avoid` is re-rolled once, to make repeats less likely. */
static int st_pick(int avoid)
{
    int p = 0;
    for (int t = 0; t < 2; t++) {
        int r = (int)(bd_rand() % 24);
        p = r < 3 * ST_BIG_SHAPES ? r / 3 : ST_BIG_SHAPES + (r - 3 * ST_BIG_SHAPES);
        if (p != avoid) {
            break;
        }
    }
    return p;
}

/* Paint well cell (x, y) as `v` (an ST_* value). */
static void st_draw_cell(int x, int y, int v)
{
    int px = st.bx + x * ST_CELL, py = st.by + y * ST_CELL;
    gfx_fill(px, py, ST_CELL, ST_CELL, T.bg);
    switch (v) {
    case ST_EMPTY:                           /* dot grid */
        gfx_pixel(px + ST_CELL - 1, py + ST_CELL - 1, T.dim);
        break;
    case ST_LOCKED:
        gfx_fill(px, py, ST_CELL - 1, ST_CELL - 1, T.fg);
        break;
    case ST_FALLING:
        gfx_fill(px, py, ST_CELL - 1, ST_CELL - 1, T.hi);
        break;
    case ST_GHOST:                           /* landing ghost */
        gfx_rect(px, py, ST_CELL - 1, ST_CELL - 1, T.dim);
        break;
    default:                                 /* ST_CLEARING: a bar across the row */
        gfx_fill(px, py + 3, ST_CELL, ST_CELL - 7, T.hi);
        break;
    }
}

/* Bring the screen in line with the board + falling piece + ghost, repainting
 * only the cells whose content changed. */
static void st_render(void)
{
    uint8_t want[ST_H][ST_W];
    for (int y = 0; y < ST_H; y++) {
        for (int x = 0; x < ST_W; x++) {
            want[y][x] = st.board[y][x];
        }
    }
    if (st.piece >= 0) {
        int ghost_y = st.y;                  /* where the piece would land */
        while (ghost_y < ST_H && st_fits(st.piece, st.rot, st.x, ghost_y + 1)) {
            ghost_y++;
        }
        /* pass 0 marks the ghost (never over a block), pass 1 the piece itself on top */
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < shapes[st.piece].cnt; i++) {
                int x, y;
                st_cell(st.piece, st.rot, i, &x, &y);
                x += st.x;
                y += pass ? st.y : ghost_y;
                if (x < 0 || x >= ST_W || y < 0 || y >= ST_H) {
                    continue;
                }
                if (pass) {
                    want[y][x] = ST_FALLING;
                } else if (!want[y][x]) {
                    want[y][x] = ST_GHOST;
                }
            }
        }
    }
    for (int y = 0; y < ST_H; y++) {
        for (int x = 0; x < ST_W; x++) {
            if (want[y][x] != st.shown[y][x]) {
                st.shown[y][x] = want[y][x];
                st_draw_cell(x, y, want[y][x]);
            }
        }
    }
}

/* Side panel values: the next piece (centered in a 4x2 cell box), level and
 * lines. The labels are drawn by st_draw_all(). */
static void st_side(void)
{
    char b[16];
    int rx = st.bx + ST_W * ST_CELL + ST_SIDE_GAP;
    int y = st.by + FH + 4;
    const shape_t *s = &shapes[st.next];
    int x0 = 9, x1 = 0, y0 = 9, y1 = 0;      /* bounding box of the shape's cells */
    for (int i = 0; i < s->cnt; i++) {
        x0 = MIN(x0, s->c[i][0]);
        x1 = MAX(x1, s->c[i][0]);
        y0 = MIN(y0, s->c[i][1]);
        y1 = MAX(y1, s->c[i][1]);
    }
    gfx_fill(rx, y, 4 * ST_CELL, 2 * ST_CELL, T.bg);
    for (int i = 0; i < s->cnt; i++) {
        gfx_fill(rx + (s->c[i][0] - x0) * ST_CELL + (4 - (x1 - x0 + 1)) * ST_CELL / 2,
                 y + (s->c[i][1] - y0) * ST_CELL + (2 - (y1 - y0 + 1)) * ST_CELL / 2,
                 ST_CELL - 1, ST_CELL - 1, T.fg);
    }
    y += 2 * ST_CELL + 10 + FH;
    snprintf(b, sizeof b, "%-4d", st.level);
    gfx_text(rx, y, b, T.fg, T.bg);
    y += 2 * FH + 6;
    snprintf(b, sizeof b, "%-5d", st.lines);
    gfx_text(rx, y, b, T.fg, T.bg);
}

/* Redraw everything under the HUD: well, side panel labels, key legend, cells. */
static void st_draw_all(void)
{
    static const char *const legend[] = {    /* the arrows are UTF-8: left right, up, down */
        "\xE2\x86\x90\xE2\x86\x92 move", "\xE2\x86\x91  turn", "\xE2\x86\x93  drop", "spc slam", "p  pause", "^q leave",
    };
    gfx_fill(0, G_TOP - 2, LCD_W, LCD_H - G_TOP + 2, T.bg);
    int bw = ST_W * ST_CELL, bh = ST_H * ST_CELL;
    gfx_fill(st.bx - 3, st.by, 2, bh + 2, T.fg);            /* the well: left wall, */
    gfx_fill(st.bx + bw + 1, st.by, 2, bh + 2, T.fg);       /* right wall, */
    gfx_fill(st.bx - 3, st.by + bh, bw + 6, 2, T.fg);       /* floor */
    int rx = st.bx + bw + ST_SIDE_GAP, y = st.by;
    gfx_text(rx, y, "NEXT", T.dim, T.bg);
    y += FH + 4 + 2 * ST_CELL + 10;
    gfx_text(rx, y, "LEVEL", T.dim, T.bg);
    y += 2 * FH + 6;
    gfx_text(rx, y, "LINES", T.dim, T.bg);
    for (int i = 0; i < ARRAY_N(legend); i++) {             /* bottom-aligned, left of the well */
        gfx_text(8, st.by + bh - (ARRAY_N(legend) - i) * FH, legend[i], T.dim, T.bg);
    }
    memset(st.shown, 0xFF, sizeof st.shown);                /* nothing on screen: repaint all cells */
    st_render();
    st_side();
    games_hud_reset();
}

/* Bring the next piece into play at the top centre and draw a new "next".
 * Returns false when it does not fit (the well is full). */
static bool st_spawn(void)
{
    st.piece = st.next;
    st.next = st_pick(st.piece);
    st.rot = 0;
    st.x = (ST_W - shapes[st.piece].n) / 2;
    st.y = 0;
    st_side();
    return st_fits(st.piece, st.rot, st.x, st.y);
}

/* Milliseconds between gravity steps at the current level. */
static int st_interval(void)
{
    return MAX(70, 720 - (st.level - 1) * 60);
}

/* Freeze the piece, clear lines, bring the next one.
 * 1 = continue, 0 = topped out, -1 = leave during the animation. */
static int st_lock(void)
{
    bool out = false;                        /* part of the piece locked above the well */
    for (int i = 0; i < shapes[st.piece].cnt; i++) {
        int x, y;
        st_cell(st.piece, st.rot, i, &x, &y);
        x += st.x;
        y += st.y;
        if (y < 0) {
            out = true;
            continue;
        }
        if (x >= 0 && x < ST_W && y < ST_H) {
            st.board[y][x] = ST_LOCKED;
        }
    }
    st.piece = -1;

    int full[ST_MAX_CLEAR], nfull = 0;       /* completed rows, top to bottom */
    for (int y = 0; y < ST_H && nfull < ST_MAX_CLEAR; y++) {
        int c = 0;
        for (int x = 0; x < ST_W; x++) {
            c += st.board[y][x] != 0;
        }
        if (c == ST_W) {
            full[nfull++] = y;
        }
    }
    if (nfull) {
        static const uint16_t pts[ST_MAX_CLEAR + 1] = { 0, 100, 250, 450, 800 };   /* per lines cleared */
        for (int i = 0; i < nfull; i++) {    /* flash the rows */
            for (int x = 0; x < ST_W; x++) {
                st.shown[full[i]][x] = ST_CLEARING;
                st_draw_cell(x, full[i], ST_CLEARING);
            }
        }
        sys_beep(nfull >= 4 ? 1320 : 990, 70);
        if (!games_nap(140)) {
            return -1;
        }
        /* rows are ascending: each collapse keeps later indices valid */
        for (int i = 0; i < nfull; i++) {
            for (int y = full[i]; y > 0; y--) {
                memcpy(st.board[y], st.board[y - 1], ST_W);
            }
            memset(st.board[0], 0, ST_W);
        }
        st.score += (uint32_t)pts[nfull] * (uint32_t)st.level;
        st.lines += nfull;
        st.level = st.lines / ST_LINES_PER_LEVEL + 1;
    } else {
        sys_beep(260, 12);
    }
    if (out) {
        return false;
    }
    return st_spawn();
}

/* Rotate the falling piece a quarter turn, trying small sideways / upward
 * shifts ("wall kicks") when it does not fit in place. */
static void st_rotate(void)
{
    static const int8_t kick[6][2] = { { 0, 0 }, { -1, 0 }, { 1, 0 }, { -2, 0 }, { 2, 0 }, { 0, -1 } };
    int nr = (st.rot + 1) & 3;
    for (int i = 0; i < 6; i++) {
        if (st_fits(st.piece, nr, st.x + kick[i][0], st.y + kick[i][1])) {
            st.rot = nr;
            st.x += kick[i][0];
            st.y += kick[i][1];
            break;
        }
    }
}

/* Play one round. Returns true to play again, false to leave the game. */
static bool stack_play(void)
{
    memset(&st, 0, sizeof st);
    st.bx = (LCD_W - ST_W * ST_CELL) / 2;
    st.by = G_TOP + (LCD_H - G_TOP - ST_H * ST_CELL - 3) / 2;
    st.level = 1;
    st.next = st_pick(-1);
    st.piece = st.next;
    st_draw_all();
    st_spawn();
    uint32_t fall = hal_ms() + (uint32_t)st_interval();     /* time of the next gravity step */
    for (;;) {
        st_render();
        games_hud("STACK", "%06u  HI %06u", (unsigned)st.score, (unsigned)cfg.hiscore[G_STACK]);
        int left = (int)(fall - hal_ms());
        int k = left > 0 ? games_key(left) : K_NONE;
        if (games_quit || (k && IS_BACK(k))) {
            return false;
        }
        bool lock = false;
        if (k == K_NONE) {
            if (left > 0 && (int)(fall - hal_ms()) > 0) {
                continue;                    /* woke up early: not time to fall yet */
            }
            if (st_fits(st.piece, st.rot, st.x, st.y + 1)) {
                st.y++;
            } else {
                lock = true;
            }
            fall = hal_ms() + (uint32_t)st_interval();
        } else if (k == 'p') {
            if (!games_pause()) {
                return false;
            }
            st_draw_all();
            fall = hal_ms() + (uint32_t)st_interval();
        } else if (k == K_LEFT || k == 'a' || k == 'j') {
            if (st_fits(st.piece, st.rot, st.x - 1, st.y)) {
                st.x--;
            }
        } else if (k == K_RIGHT || k == 'd' || k == 'l') {
            if (st_fits(st.piece, st.rot, st.x + 1, st.y)) {
                st.x++;
            }
        } else if (k == K_UP || k == 'w' || k == 'i' || k == K_OK) {
            st_rotate();
        } else if (k == K_DOWN || k == 's' || k == 'k') {   /* soft drop: 1 point per row */
            if (st_fits(st.piece, st.rot, st.x, st.y + 1)) {
                st.y++;
                st.score++;
                fall = hal_ms() + (uint32_t)st_interval();
            }
        } else if (k == ' ' || k == K_ENTER) {              /* slam: 2 points per row */
            while (st_fits(st.piece, st.rot, st.x, st.y + 1)) {
                st.y++;
                st.score += 2;
            }
            lock = true;
            fall = hal_ms() + (uint32_t)st_interval();
        }
        if (lock) {
            st_render();
            int result = st_lock();
            if (result < 0)
                return false;
            if (!result) {
                break;
            }
            fall = hal_ms() + (uint32_t)st_interval();
        }
    }
    if (games_quit) {
        return false;
    }
    st_render();
    sys_beep(160, 250);
    return games_over(G_STACK, st.score, "STACKED OUT");
}

/* STACK: title card, then rounds until the player leaves. */
void games_run_stack(void)
{
    static const char *const help[] = {
        "left right / a d|move", "up / w / click|rotate", "down / s|step down",
        "space / enter|slam", "p|pause",
    };
    if (!games_intro(G_STACK, help, ARRAY_N(help))) {
        return;
    }
    while (stack_play()) {
    }
}
