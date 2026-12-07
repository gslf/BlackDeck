/* BlackDeck - GAMES: SERPENT. Eat, grow, don't bite yourself.
 *
 * The board is a grid of SN_CELL-pixel cells sized to the screen. The snake is
 * a ring buffer of cell indices plus an occupancy map; only the cells that
 * change (new head, old head, vacated tail, food) are redrawn each step. */
#include "apps/games/games_i.h"

#define SN_CELL 8                            /* cell size, px */
#define SN_MAXW 39                           /* largest board, cells */
#define SN_MAXH 28
#define SN_N (SN_MAXW * SN_MAXH)
#define SN_START_LEN 4                       /* length of a newborn snake */
#define SN_MAX_TURNS 2                       /* turns that can be queued ahead */

/* What sn_cell() can paint in a cell. */
enum { SN_EMPTY, SN_BODY, SN_HEAD, SN_FOOD };

/* Directions. Opposites differ by 2, so `d ^ 2` is the U-turn of `d`. */
enum { SN_UP, SN_RIGHT, SN_DOWN, SN_LEFT };

typedef struct {
    int w, h, n;                             /* board size in cells, n = w * h */
    int x0, y0;                              /* top-left pixel of the board */
    int len;                                 /* snake length, cells */
    int head;                                /* index of the head in body[] */
    int dir;                                 /* current heading (SN_UP..SN_LEFT) */
    int nturns;                              /* turns waiting in turns[] */
    int food;                                /* cell holding the food, -1 = none */
    int eaten;                               /* food eaten so far (drives speed and level) */
    uint8_t turns[SN_MAX_TURNS];             /* queued headings, oldest first */
    uint32_t score;
    uint16_t body[SN_N];                     /* ring buffer of cell indices */
    uint8_t occupied[SN_N];                  /* 1 where the snake is */
} serpent_t;

static serpent_t *sn;                        /* allocated while the game runs (it is ~3 KB) */

/* Paint cell index `c` as `kind` (SN_EMPTY / SN_BODY / SN_HEAD / SN_FOOD). */
static void sn_cell(int c, int kind)
{
    int x = sn->x0 + (c % sn->w) * SN_CELL;
    int y = sn->y0 + (c / sn->w) * SN_CELL;
    gfx_fill(x, y, SN_CELL, SN_CELL, T.bg);
    if (kind == SN_BODY) {
        gfx_fill(x + 1, y + 1, SN_CELL - 2, SN_CELL - 2, T.fg);
    } else if (kind == SN_HEAD) {
        gfx_fill(x, y, SN_CELL, SN_CELL, T.hi);
    } else if (kind == SN_FOOD) {            /* a small plus sign */
        gfx_fill(x + 3, y + 1, 2, 6, T.hi);
        gfx_fill(x + 1, y + 3, 6, 2, T.hi);
    }
}

/* Cell index of the i-th segment counted from the head (0 = head, len-1 = tail). */
static int sn_at(int i)
{
    return sn->body[((sn->head - i) % sn->n + sn->n) % sn->n];
}

/* Put new food on a free cell; sn->food stays -1 when the board is full. */
static void sn_food(void)
{
    sn->food = -1;
    if (sn->len >= sn->n) {
        return;
    }
    /* a few random tries first, then scan forward so a free cell is always found */
    int c = (int)(bd_rand() % (uint32_t)sn->n);
    for (int t = 0; t < 40 && sn->occupied[c]; t++) {
        c = (int)(bd_rand() % (uint32_t)sn->n);
    }
    for (int t = 0; t < sn->n && sn->occupied[c]; t++) {
        c = (c + 1) % sn->n;
    }
    if (!sn->occupied[c]) {
        sn->food = c;
    }
}

/* Redraw the whole playfield: border, snake, food. */
static void sn_draw_all(void)
{
    gfx_fill(0, G_TOP - 2, LCD_W, LCD_H - G_TOP + 2, T.bg);
    gfx_rect(sn->x0 - 2, sn->y0 - 2, sn->w * SN_CELL + 4, sn->h * SN_CELL + 4, T.dim);
    for (int i = sn->len - 1; i >= 0; i--) {
        sn_cell(sn_at(i), i ? SN_BODY : SN_HEAD);
    }
    if (sn->food >= 0) {
        sn_cell(sn->food, SN_FOOD);
    }
    games_hud_reset();
}

/* Update the status line: score, high score, length. */
static void sn_hud(void)
{
    games_hud("SERPENT", "%06u  HI %06u  LEN %d", (unsigned)sn->score, (unsigned)cfg.hiscore[G_SERPENT],
              sn->len);
}

/* Heading asked for by key `k`, or -1 when it is not a steering key. */
static int sn_key_dir(int k)
{
    if (k == K_UP || k == 'w' || k == 'i') {
        return SN_UP;
    }
    if (k == K_RIGHT || k == 'd' || k == 'l') {
        return SN_RIGHT;
    }
    if (k == K_DOWN || k == 's' || k == 'k') {
        return SN_DOWN;
    }
    if (k == K_LEFT || k == 'a' || k == 'j') {
        return SN_LEFT;
    }
    return -1;
}

/* Start a new round: size the board to the screen and lay a short snake
 * heading right, a little left of the centre. */
static void sn_init(void)
{
    memset(sn, 0, sizeof *sn);
    sn->w = MIN(SN_MAXW, (LCD_W - 8) / SN_CELL);
    sn->h = MIN(SN_MAXH, (LCD_H - G_TOP - 4) / SN_CELL);
    sn->n = sn->w * sn->h;
    sn->x0 = (LCD_W - sn->w * SN_CELL) / 2;
    sn->y0 = G_TOP + 2 + (LCD_H - G_TOP - 4 - sn->h * SN_CELL) / 2;
    sn->len = SN_START_LEN;
    sn->dir = SN_RIGHT;
    sn->head = SN_START_LEN - 1;
    for (int i = 0; i < SN_START_LEN; i++) {
        int c = (sn->h / 2) * sn->w + sn->w / 2 - 6 + i;
        sn->body[i] = (uint16_t)c;
        sn->occupied[c] = 1;
    }
    sn_food();
}

/* Play one round. Returns true to play again, false to leave the game. */
static bool serpent_play(void)
{
    static const int8_t dx[4] = { 0, 1, 0, -1 }, dy[4] = { -1, 0, 1, 0 };   /* per heading */

    sn_init();
    sn_draw_all();
    bool dead = false;
    while (!dead) {
        int level = sn->eaten / 5 + 1;
        int interval = MAX(55, 150 - sn->eaten * 3);        /* ms per step: faster as it grows */
        int left;
        sn_hud();

        /* collect input until the next step is due */
        uint32_t next = hal_ms() + (uint32_t)interval;
        while ((left = (int)(next - hal_ms())) > 0) {
            int k = games_key(left);
            int d = -1;
            if (!k) {
                continue;
            }
            if (games_quit || IS_BACK(k)) {
                return false;
            }
            if (k == 'p') {
                if (!games_pause()) {
                    return false;
                }
                sn_draw_all();
                sn_hud();
                next = hal_ms() + (uint32_t)interval;
            } else {
                d = sn_key_dir(k);
            }
            if (d >= 0 && sn->nturns < SN_MAX_TURNS) {
                /* buffer up to two turns; no repeats, no U-turns */
                int last = sn->nturns ? sn->turns[sn->nturns - 1] : sn->dir;
                if (d != last && d != (last ^ 2)) {
                    sn->turns[sn->nturns++] = (uint8_t)d;
                }
            }
        }

        /* take the oldest queued turn */
        if (sn->nturns) {
            sn->dir = sn->turns[0];
            sn->turns[0] = sn->turns[1];
            sn->nturns--;
        }

        /* move the head one cell */
        int head_cell = sn_at(0);
        int x = head_cell % sn->w, y = head_cell / sn->w;
        x += dx[sn->dir & 3];
        y += dy[sn->dir & 3];
        if (x < 0 || y < 0 || x >= sn->w || y >= sn->h) {   /* hit the wall */
            dead = true;
            break;
        }
        int new_cell = y * sn->w + x;
        bool eat = new_cell == sn->food;
        if (!eat) {
            /* the tail moves away first: chasing it is legal */
            int tail_cell = sn_at(sn->len - 1);
            sn->occupied[tail_cell] = 0;
            sn_cell(tail_cell, SN_EMPTY);
        }
        if (sn->occupied[new_cell]) {                        /* bit itself */
            dead = true;
            break;
        }
        sn_cell(head_cell, SN_BODY);
        sn->head = (sn->head + 1) % sn->n;
        sn->body[sn->head] = (uint16_t)new_cell;
        sn->occupied[new_cell] = 1;
        sn_cell(new_cell, SN_HEAD);
        if (eat) {
            sn->len++;
            sn->eaten++;
            sn->score += 10u * (uint32_t)level;
            sys_beep(880 + 40 * MIN(level, 20), 25);
            sn_food();
            if (sn->food < 0) {
                break;                       /* the board is full: a perfect game */
            }
            sn_cell(sn->food, SN_FOOD);
        }
    }

    if (dead) {
        sys_beep(160, 250);
        for (int i = 0; i < 4; i++) {        /* blink the head */
            sn_cell(sn_at(0), i & 1 ? SN_HEAD : SN_EMPTY);
            if (!games_nap(110)) {
                return false;
            }
        }
    }
    return games_over(G_SERPENT, sn->score, dead ? "GAME OVER" : "PERFECT!");
}

/* SERPENT: title card, then rounds until the player leaves. */
void games_run_serpent(void)
{
    static const char *const help[] = {
        "arrows / w a s d|steer", "p|pause", "hold" G_DOT "|leave game",
    };
    if (!games_intro(G_SERPENT, help, ARRAY_N(help))) {
        return;
    }
    sn = malloc(sizeof *sn);
    if (!sn) {
        ui_msg("GAMES", "Not enough memory for SERPENT.");
        return;
    }
    while (serpent_play()) {
    }
    free(sn);
    sn = NULL;
}
