/* BlackDeck - GAMES: WALL. Bat the ball, break the bricks.
 *
 * A 10x8 wall of bricks (weak ones take one hit, strong ones two), a bat at
 * the bottom driven by the shared paddle helper, and a ball in 1/256-pixel
 * fixed point. Walls 1-5 are fixed patterns, later ones are random. Only the
 * ball, the bat and the bricks that were hit are repainted each frame. */
#include "apps/games/games_i.h"

#define WL_COLS 10                           /* bricks per row */
#define WL_ROWS 8
#define WL_BRICK_W 30                        /* brick size, px */
#define WL_BRICK_H 8
#define WL_PITCH_X 31                        /* brick spacing (size + gap), px */
#define WL_PITCH_Y 11
#define WL_X0 5                              /* left edge of the first brick column, px */
#define WL_BALL 4                            /* ball size, px (a square) */
#define WL_PAD_W 46                          /* bat size, px */
#define WL_PAD_H 4
#define WL_PAD_Y (LCD_H - 10)                /* top row of the bat */
#define WL_PAD_NUDGE 16                      /* px per arrow / trackball tap */
#define WL_PAD_VMAX 10                       /* bat speed limit, px per frame */
#define WL_PAD_VGLIDE 6                      /* bat speed while gliding, px per frame */
#define WL_START_LIVES 3
#define WL_MAX_LIVES 5                       /* as many as the HUD can show */
#define WL_FIXED_WALLS 5                     /* walls 1..5 use patterns 0..4 in order */

/* Brick states. A hit turns a strong brick into a weak one, a weak one into nothing. */
enum { WL_NONE, WL_WEAK, WL_STRONG };

typedef struct {
    uint8_t brick[WL_ROWS][WL_COLS];         /* WL_NONE / WL_WEAK / WL_STRONG */
    int bricks_left;
    int lives;
    int level;                               /* wall number, from 1 */
    int hits;                                /* brick hits on this wall: the ball speeds up with them */
    int y0;                                  /* top pixel row of the wall */
    int bx, by;                              /* ball top-left corner, 1/256 px */
    int vx, vy;                              /* ball velocity, 1/256 px per frame */
    int shown_bx, shown_by, shown_pad;       /* what is on screen (px), -1 = nothing drawn */
    bool stuck;                              /* the ball rides on the bat, waiting to be served */
    slide_t pad;                             /* the bat: pos = its left edge */
    uint32_t score;
} wall_t;

static wall_t wl;

/* Repaint brick (r, c) in its current state: strong = solid, weak = outline. */
static void wl_brick(int r, int c)
{
    int x = WL_X0 + c * WL_PITCH_X, y = wl.y0 + r * WL_PITCH_Y;
    gfx_fill(x, y, WL_BRICK_W, WL_BRICK_H, wl.brick[r][c] == WL_STRONG ? T.fg : T.bg);
    if (wl.brick[r][c] == WL_WEAK) {
        gfx_rect(x, y, WL_BRICK_W, WL_BRICK_H, T.fg);
    }
}

/* Build the wall for the current level. Only the left half is generated; the
 * right half mirrors it. Higher levels have more strong bricks, and beyond
 * the fixed walls a random pattern with random holes. */
static void wl_gen(void)
{
    int type = wl.level <= WL_FIXED_WALLS ? wl.level - 1 : (int)(bd_rand() % 5);
    int strong = MIN(55, 10 + wl.level * 6);                /* % of bricks that are strong */
    int holes = wl.level > WL_FIXED_WALLS ? 12 : 0;         /* % of bricks knocked out */
    wl.bricks_left = 0;
    for (int r = 0; r < WL_ROWS; r++) {
        for (int c = 0; c < WL_COLS / 2; c++) {
            bool on;
            switch (type) {
            case 0: on = r >= 1 && r <= 5; break;                       /* slab */
            case 1: on = r <= 6 && ((r + c) & 1); break;                /* weave */
            case 2: on = r <= 5 && c >= 4 - r; break;                   /* ziggurat */
            case 3: on = (c & 1) == 0 || r == 3; break;                 /* pillars */
            default: on = bd_rand() % 100 < 62; break;                  /* rubble */
            }
            if (on && holes && (int)(bd_rand() % 100) < holes) {
                on = false;
            }
            uint8_t v = !on ? WL_NONE : (int)(bd_rand() % 100) < strong ? WL_STRONG : WL_WEAK;
            wl.brick[r][c] = wl.brick[r][WL_COLS - 1 - c] = v;          /* mirrored */
            if (v) {
                wl.bricks_left += 2;
            }
        }
    }
    if (!wl.bricks_left) {                   /* never an empty wall */
        wl.brick[2][4] = wl.brick[2][5] = WL_WEAK;
        wl.bricks_left = 2;
    }
    wl.hits = 0;
}

/* Ball speed in 1/256 px per frame: grows with the level and with the bricks hit. */
static int wl_speed(void)
{
    return MIN(1500, 700 + 60 * (wl.level - 1) + 16 * (wl.hits / 3));
}

/* Show or erase the "space to serve" line under the wall. */
static void wl_banner(bool show)
{
    char b[32];
    snprintf(b, sizeof b, "WALL %d  " G_DOT "  space to serve", wl.level);
    games_ctext(wl.y0 + WL_ROWS * WL_PITCH_Y + 26, b, show ? T.dim : T.bg);
}

/* Redraw everything under the HUD except ball and bat (wl_render() does those). */
static void wl_draw_all(void)
{
    gfx_fill(0, G_TOP - 2, LCD_W, LCD_H - G_TOP + 2, T.bg);
    gfx_fill(0, G_TOP - 2, 1, LCD_H, T.dim);                /* side walls */
    gfx_fill(LCD_W - 1, G_TOP - 2, 1, LCD_H, T.dim);
    for (int r = 0; r < WL_ROWS; r++) {
        for (int c = 0; c < WL_COLS; c++) {
            if (wl.brick[r][c]) {
                wl_brick(r, c);
            }
        }
    }
    if (wl.stuck) {
        wl_banner(true);
    }
    wl.shown_bx = wl.shown_by = wl.shown_pad = -1;
    games_hud_reset();
}

/* Update the status line; `lives` is passed in because the final HUD shows none. */
static void wl_hud(int lives)
{
    static const char *const dots[WL_MAX_LIVES + 1] = {
        "", G_DOT, G_DOT G_DOT, G_DOT G_DOT G_DOT, G_DOT G_DOT G_DOT G_DOT, G_DOT G_DOT G_DOT G_DOT G_DOT,
    };
    games_hud("WALL", "%06u  HI %06u  %s", (unsigned)wl.score, (unsigned)cfg.hiscore[G_WALL],
              dots[CLAMP(lives, 0, WL_MAX_LIVES)]);
}

/* Move ball and bat on screen: erase the old images if they moved, draw the new ones. */
static void wl_render(void)
{
    int bx = wl.bx >> 8, by = wl.by >> 8;
    if (wl.shown_bx >= 0 && (bx != wl.shown_bx || by != wl.shown_by)) {
        gfx_fill(wl.shown_bx, wl.shown_by, WL_BALL, WL_BALL, T.bg);
    }
    if (wl.shown_pad >= 0 && wl.shown_pad != wl.pad.pos) {
        gfx_fill(wl.shown_pad, WL_PAD_Y, WL_PAD_W, WL_PAD_H, T.bg);
    }
    gfx_fill(wl.pad.pos, WL_PAD_Y, WL_PAD_W, WL_PAD_H, T.fg);
    gfx_fill(bx, by, WL_BALL, WL_BALL, T.hi);
    wl.shown_bx = bx;
    wl.shown_by = by;
    wl.shown_pad = wl.pad.pos;
}

/* Does the ball (top-left px) touch a brick? Damages the first one found. */
static bool wl_collide(int x, int y)
{
    for (int i = 0; i < 4; i++) {            /* the four corners of the ball */
        int cx = x + (i & 1 ? WL_BALL - 1 : 0) - WL_X0;     /* corner, relative to the wall */
        int cy = y + (i & 2 ? WL_BALL - 1 : 0) - wl.y0;
        if (cx < 0 || cy < 0) {
            continue;
        }
        int c = cx / WL_PITCH_X, r = cy / WL_PITCH_Y;
        if (c >= WL_COLS || r >= WL_ROWS) {
            continue;
        }
        if (cx % WL_PITCH_X >= WL_BRICK_W || cy % WL_PITCH_Y >= WL_BRICK_H) {
            continue;                        /* in the gap between bricks */
        }
        if (!wl.brick[r][c]) {
            continue;
        }
        wl.brick[r][c]--;
        wl.hits++;
        if (!wl.brick[r][c]) {               /* destroyed: higher rows ring lower */
            wl.bricks_left--;
            wl.score += 10u * (uint32_t)wl.level;
            sys_beep(1100 - r * 60, 18);
        } else {                             /* strong brick cracked */
            wl.score += 5;
            sys_beep(520, 12);
        }
        wl_brick(r, c);
        return true;
    }
    return false;
}

/* Send the ball away from the bat. `px` is the ball's left edge in pixels:
 * the further from the middle of the bat it lands, the flatter it leaves. */
static void wl_bat_return(int px)
{
    int off = px + WL_BALL / 2 - (wl.pad.pos + WL_PAD_W / 2);
    int a = abs(off) * G_BALL_DIRS / (WL_PAD_W / 2 + WL_BALL);
    int spd = wl_speed();
    int sign = off < 0 ? -1 : off > 0 ? 1 : (bd_rand() & 1 ? 1 : -1);   /* dead centre: toss a coin */
    a = CLAMP(a, 0, G_BALL_DIRS - 1);
    wl.vx = sign * games_ball_dir[a][0] * spd / 256;
    wl.vy = -games_ball_dir[a][1] * spd / 256;
    wl.by = (WL_PAD_Y - WL_BALL) << 8;
    sys_beep(440, 12);
}

/* One frame of ball flight; true = the ball fell out. The move is cut into
 * sub-steps of at most 2 px so that the ball cannot tunnel through a brick,
 * and each axis is tested on its own to know which velocity to flip. */
static bool wl_move(void)
{
    int vmax = MAX(abs(wl.vx), abs(wl.vy));
    int nsteps = vmax / 512 + 1;             /* 512 = 2 px in 1/256 px */
    int xmin = 1 << 8, xmax = (LCD_W - 1 - WL_BALL) << 8, ymin = G_TOP << 8;
    for (int s = 0; s < nsteps; s++) {
        /* horizontal: side walls, then bricks */
        int nx = wl.bx + wl.vx / nsteps;
        if (nx < xmin) {
            nx = xmin;
            wl.vx = -wl.vx;
            sys_beep(330, 8);
        } else if (nx > xmax) {
            nx = xmax;
            wl.vx = -wl.vx;
            sys_beep(330, 8);
        } else if (wl_collide(nx >> 8, wl.by >> 8)) {
            nx = wl.bx;
            wl.vx = -wl.vx;
        }
        wl.bx = nx;

        /* vertical: ceiling, bricks, then (going down) the bat and the pit */
        int ny = wl.by + wl.vy / nsteps;
        if (ny < ymin) {
            ny = ymin;
            wl.vy = -wl.vy;
            sys_beep(330, 8);
        } else if (wl_collide(wl.bx >> 8, ny >> 8)) {
            ny = wl.by;
            wl.vy = -wl.vy;
        } else if (wl.vy > 0) {
            int px = wl.bx >> 8, py = ny >> 8;
            if (py + WL_BALL >= WL_PAD_Y && py < WL_PAD_Y + WL_PAD_H &&
                px + WL_BALL > wl.pad.pos && px < wl.pad.pos + WL_PAD_W) {
                wl_bat_return(px);
                return false;
            }
            if (py >= LCD_H) {
                wl.by = ny;
                return true;
            }
        }
        wl.by = ny;
    }
    return false;
}

/* Launch the ball from the bat at 30 degrees, left or right at random. */
static void wl_serve(void)
{
    int spd = wl_speed();
    wl.stuck = false;
    wl_banner(false);
    wl.vx = (bd_rand() & 1 ? 1 : -1) * games_ball_dir[2][0] * spd / 256;
    wl.vy = -games_ball_dir[2][1] * spd / 256;
    sys_beep(660, 15);
}

/* Play one round. Returns true to play again, false to leave the game. */
static bool wall_play(void)
{
    memset(&wl, 0, sizeof wl);
    wl.lives = WL_START_LIVES;
    wl.level = 1;
    wl.y0 = G_TOP + 18;
    wl.pad = (slide_t){ (LCD_W - WL_PAD_W) / 2, (LCD_W - WL_PAD_W) / 2, 0, 2, LCD_W - 2 - WL_PAD_W };
    wl.stuck = true;
    wl_gen();
    wl_draw_all();
    for (;;) {
        uint32_t next = hal_ms() + G_FRAME_MS;
        int left;
        wl_hud(wl.lives);

        /* collect input until the frame is due */
        while ((left = (int)(next - hal_ms())) > 0) {
            int k = games_key(left);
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
                wl_draw_all();
                next = hal_ms() + G_FRAME_MS;
            } else if (k == K_LEFT) {
                games_slide_step(&wl.pad, -WL_PAD_NUDGE);
            } else if (k == K_RIGHT) {
                games_slide_step(&wl.pad, WL_PAD_NUDGE);
            } else if (k == 'a' || k == 'j' || k == 'd' || k == 'l') {
                int dir = (k == 'a' || k == 'j') ? -1 : 1;
                if (hal_kbd_held(k))
                    games_slide_glide(&wl.pad, dir);
                else                         /* short tap or classic keyboard */
                    games_slide_step(&wl.pad, dir * WL_PAD_VGLIDE);
            } else if (k == K_TOUCH) {       /* the bat goes under the finger */
                games_slide_glide(&wl.pad, 0);
                wl.pad.tgt = CLAMP(in_tx - WL_PAD_W / 2, wl.pad.lo, wl.pad.hi);
            } else if (wl.stuck && (k == ' ' || games_is_go(k) || k == K_UP || k == 'w' || k == 'i')) {
                wl_serve();
            } else if (k == 's' || k == 'k' || k == ' ' || k == K_DOWN) {
                games_slide_glide(&wl.pad, 0);
            }
        }

        /* Stop on release, before moving the bat again. */
        if ((wl.pad.glide < 0 && !hal_kbd_held('a') && !hal_kbd_held('j')) ||
            (wl.pad.glide > 0 && !hal_kbd_held('d') && !hal_kbd_held('l')))
            games_slide_glide(&wl.pad, 0);
        games_slide_tick(&wl.pad, WL_PAD_VMAX, WL_PAD_VGLIDE);
        if (wl.stuck) {
            wl.bx = (wl.pad.pos + WL_PAD_W / 2 - WL_BALL / 2) << 8;
            wl.by = (WL_PAD_Y - WL_BALL) << 8;
        } else if (wl_move()) {              /* ball lost */
            wl.lives--;
            sys_beep(180, 200);
            wl_render();
            gfx_fill(wl.shown_bx, wl.shown_by, WL_BALL, WL_BALL, T.bg);
            wl.shown_bx = -1;
            if (!wl.lives) {
                break;
            }
            wl.hits /= 2;                    /* the next ball starts a little slower */
            wl.stuck = true;
            wl_banner(true);
            if (!games_nap(350)) {
                return false;
            }
            continue;
        } else if (!wl.bricks_left) {        /* wall cleared: bonus, extra life, next wall */
            wl.score += 100u * (uint32_t)wl.level;
            wl.level++;
            if (wl.lives < 4) {
                wl.lives++;
            }
            sys_beep(1320, 120);
            wl_gen();
            wl.stuck = true;
            games_slide_glide(&wl.pad, 0);
            wl_draw_all();
            if (!games_nap(250)) {
                return false;
            }
            continue;
        }
        wl_render();
    }
    wl_hud(0);
    return games_over(G_WALL, wl.score, "GAME OVER");
}

/* WALL: title card, then rounds until the player leaves. */
void games_run_wall(void)
{
    static const char *const help[] = {
        "left right|nudge the bat", "hold a / d|move left / right",
        "space|serve", "p|pause",
    };
    if (!games_intro(G_WALL, help, ARRAY_N(help))) {
        return;
    }
    while (wall_play()) {
    }
}
