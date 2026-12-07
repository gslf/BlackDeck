/* BlackDeck - GAMES: DUEL. Paddle duel against the machine, first to nine.
 *
 * The player has the left paddle (shared paddle helper), the CPU the right
 * one. The ball and the CPU paddle move in 1/256-pixel fixed point. Each
 * return speeds the ball up; the CPU reacts late and aims with an error that
 * grows with the pace, so long rallies can be won. Only the ball and the
 * paddles are repainted each frame (plus the net / score digits the ball
 * passed over). */
#include "apps/games/games_i.h"

#define DU_PAD_H 30                          /* paddle size, px */
#define DU_PAD_W 4
#define DU_BALL 4                            /* ball size, px (a square) */
#define DU_LEFT_X 8                          /* left edge of the player's paddle */
#define DU_RIGHT_X (LCD_W - 8 - DU_PAD_W)    /* left edge of the CPU's paddle */
#define DU_WIN 9                             /* points to win the match */
#define DU_FIELD_TOP (G_TOP + 1)             /* first pixel row of the court */
#define DU_PAD_NUDGE 16                      /* px per arrow / trackball tap */
#define DU_PAD_VMAX 9                        /* player paddle speed limit, px per frame */
#define DU_PAD_VGLIDE 5                      /* player paddle speed while gliding, px per frame */
#define DU_SERVE_SPEED 850                   /* ball speed after a serve, 1/256 px per frame */
#define DU_MAX_SPEED 1600
#define DU_SERVE_DELAY 40                    /* frames the ball hangs before a serve (0.8 s) */
#define DU_SCORE_GAP 22                      /* px between the net and each score digit */
#define DU_SCORE_SCALE 3                     /* magnification of the score digits */
#define DU_SCORE_Y (DU_FIELD_TOP + 8)        /* top row of the score digits */

typedef struct {
    slide_t me;                              /* player's paddle: pos = its top, px */
    int cpu;                                 /* cpu paddle top, 1/256 px */
    int cpu_aim;                             /* where the cpu wants its paddle centre, px */
    bool chasing;                            /* the cpu has read the current shot */
    int bx, by;                              /* ball top-left corner, 1/256 px */
    int vx, vy;                              /* ball velocity, 1/256 px per frame */
    int spd;                                 /* ball speed, 1/256 px per frame */
    int wait;                                /* frames left before the served ball starts */
    int my_pts, cpu_pts;                     /* match score */
    int rally;                               /* returns in the current rally */
    int shown_bx, shown_by;                  /* what is on screen (px) ... */
    int shown_me, shown_cpu;                 /* ... -1 = paddle not drawn yet */
    bool shown_ball;                         /* a ball image is on screen */
    uint32_t score;
} duel_t;

static duel_t du;

/* Draw the dashed net down the middle of the court. */
static void du_net(void)
{
    for (int y = DU_FIELD_TOP + 2; y < LCD_H; y += 12) {
        gfx_fill(LCD_W / 2 - 1, y, 2, 6, T.dim);
    }
}

/* Draw the two big score digits, one on each side of the net. */
static void du_scores(void)
{
    char digit[2] = { 0, 0 };
    int y = DU_SCORE_Y, w = FW * DU_SCORE_SCALE;
    gfx_fill(LCD_W / 2 - DU_SCORE_GAP - w, y, w, FH * DU_SCORE_SCALE, T.bg);
    gfx_fill(LCD_W / 2 + DU_SCORE_GAP, y, w, FH * DU_SCORE_SCALE, T.bg);
    digit[0] = (char)('0' + CLAMP(du.my_pts, 0, 9));
    games_big_text(LCD_W / 2 - DU_SCORE_GAP - w, y, digit, DU_SCORE_SCALE, T.dim);
    digit[0] = (char)('0' + CLAMP(du.cpu_pts, 0, 9));
    games_big_text(LCD_W / 2 + DU_SCORE_GAP, y, digit, DU_SCORE_SCALE, T.dim);
}

/* Redraw everything under the HUD except ball and paddles (du_render() does those). */
static void du_draw_all(void)
{
    gfx_fill(0, G_TOP - 2, LCD_W, LCD_H - G_TOP + 2, T.bg);
    du_net();
    du_scores();
    du.shown_bx = du.shown_by = du.shown_me = du.shown_cpu = -1;
    du.shown_ball = false;
    games_hud_reset();
}

/* Update the status line; `rally` is passed in because the final HUD shows 0. */
static void du_hud(int rally)
{
    games_hud("DUEL", "%06u  HI %06u  RALLY %02d", (unsigned)du.score, (unsigned)cfg.hiscore[G_DUEL], rally);
}

/* Move ball and paddles on screen: erase the old images if they moved (and
 * repair the net or the score digits if the ball was over them), draw the new ones. */
static void du_render(void)
{
    int bx = du.bx >> 8, by = du.by >> 8, cpu = du.cpu >> 8;
    if (du.shown_ball && (bx != du.shown_bx || by != du.shown_by)) {
        gfx_fill(du.shown_bx, du.shown_by, DU_BALL, DU_BALL, T.bg);
        if (du.shown_bx + DU_BALL >= LCD_W / 2 - 1 && du.shown_bx <= LCD_W / 2) {
            du_net();
        }
        if (du.shown_by < DU_SCORE_Y + FH * DU_SCORE_SCALE &&
            du.shown_bx + DU_BALL > LCD_W / 2 - DU_SCORE_GAP - FW * DU_SCORE_SCALE &&
            du.shown_bx < LCD_W / 2 + DU_SCORE_GAP + FW * DU_SCORE_SCALE) {
            du_scores();
        }
    }
    if (du.shown_me >= 0 && du.shown_me != du.me.pos) {
        gfx_fill(DU_LEFT_X, du.shown_me, DU_PAD_W, DU_PAD_H, T.bg);
    }
    if (du.shown_cpu >= 0 && du.shown_cpu != cpu) {
        gfx_fill(DU_RIGHT_X, du.shown_cpu, DU_PAD_W, DU_PAD_H, T.bg);
    }
    gfx_fill(DU_LEFT_X, du.me.pos, DU_PAD_W, DU_PAD_H, T.fg);
    gfx_fill(DU_RIGHT_X, cpu, DU_PAD_W, DU_PAD_H, T.fg);
    gfx_fill(bx, by, DU_BALL, DU_BALL, T.hi);               /* clipped at the edges */
    du.shown_ball = true;
    du.shown_bx = bx;
    du.shown_by = by;
    du.shown_me = du.me.pos;
    du.shown_cpu = cpu;
}

/* Put the ball on the net at a random height, to leave after a short delay
 * toward `dir` (+1 = the CPU's side, -1 = the player's) at 15, 30 or 45 degrees. */
static void du_serve(int dir)
{
    int a = 1 + (int)(bd_rand() % 3);
    du.spd = DU_SERVE_SPEED;
    du.rally = 0;
    du.wait = DU_SERVE_DELAY;
    du.chasing = false;
    du.bx = ((LCD_W - DU_BALL) / 2) << 8;
    du.by = (DU_FIELD_TOP + 30 + (int)(bd_rand() % (uint32_t)(LCD_H - DU_FIELD_TOP - 60))) << 8;
    du.vx = dir * games_ball_dir[a][1] * du.spd / 256;
    du.vy = (bd_rand() & 1 ? 1 : -1) * games_ball_dir[a][0] * du.spd / 256;
}

/* Paddle return: angle from where the ball met the paddle, a little faster
 * each time. `pad_top` is the paddle's top in px, `dir` the new horizontal
 * direction of the ball (+1 = right). */
static void du_bounce(int pad_top, int dir)
{
    int off = (du.by >> 8) + DU_BALL / 2 - (pad_top + DU_PAD_H / 2);
    int a = abs(off) * G_BALL_DIRS / (DU_PAD_H / 2 + DU_BALL);
    int sign = off < 0 ? -1 : off > 0 ? 1 : (bd_rand() & 1 ? 1 : -1);   /* dead centre: toss a coin */
    a = CLAMP(a, 0, G_BALL_DIRS - 1);
    du.spd = MIN(DU_MAX_SPEED, du.spd + 60);
    du.rally++;
    du.vx = dir * games_ball_dir[a][1] * du.spd / 256;
    du.vy = sign * games_ball_dir[a][0] * du.spd / 256;
    du.chasing = false;
    sys_beep(dir > 0 ? 520 : 440, 12);
}

/* One frame of flight; returns +1 / -1 when the player / the CPU scores, 0
 * otherwise. The move is cut into sub-steps of at most 2 px so that the ball
 * cannot jump over a paddle. */
static int du_move(void)
{
    int vmax = MAX(abs(du.vx), abs(du.vy));
    int nsteps = vmax / 512 + 1;             /* 512 = 2 px in 1/256 px */
    int ymin = DU_FIELD_TOP << 8, ymax = (LCD_H - DU_BALL) << 8;
    for (int s = 0; s < nsteps; s++) {
        /* vertical: bounce off the top and bottom of the court */
        du.by += du.vy / nsteps;
        if (du.by < ymin) {
            du.by = ymin;
            du.vy = -du.vy;
            sys_beep(330, 8);
        } else if (du.by > ymax) {
            du.by = ymax;
            du.vy = -du.vy;
            sys_beep(330, 8);
        }

        /* horizontal: paddles (with 3 px of tolerance behind their face), then the goals */
        du.bx += du.vx / nsteps;
        int px = du.bx >> 8, py = du.by >> 8, cpu = du.cpu >> 8;
        if (du.vx < 0 && px <= DU_LEFT_X + DU_PAD_W && px >= DU_LEFT_X - 3 &&
            py + DU_BALL > du.me.pos && py < du.me.pos + DU_PAD_H) {
            du.bx = (DU_LEFT_X + DU_PAD_W) << 8;
            du_bounce(du.me.pos, 1);
            return 0;
        }
        if (du.vx > 0 && px + DU_BALL >= DU_RIGHT_X && px + DU_BALL <= DU_RIGHT_X + DU_PAD_W + 3 &&
            py + DU_BALL > cpu && py < cpu + DU_PAD_H) {
            du.bx = (DU_RIGHT_X - DU_BALL) << 8;
            du_bounce(cpu, -1);
            return 0;
        }
        if (du.bx < -(DU_BALL << 8)) {       /* out on the left: the CPU scores */
            return -1;
        }
        if (px >= LCD_W) {                   /* out on the right: the player scores */
            return 1;
        }
    }
    return 0;
}

/* The machine: reads the shot late, aims with an error that grows with pace,
 * and has a limited paddle speed (which rises with the player's score). */
static void du_cpu(void)
{
    int lo = DU_FIELD_TOP, hi = LCD_H - DU_PAD_H;           /* range of the paddle top, px */
    int speed = 640 + 25 * du.my_pts;                       /* 1/256 px per frame */
    int want;                                               /* wanted paddle top, px */
    if (du.wait == 0 && du.vx > 0) {
        /* the ball is coming: once it is past x = 110 px, predict where it will arrive */
        if (!du.chasing && du.bx > (110 << 8)) {
            int frames = (((DU_RIGHT_X - DU_BALL) << 8) - du.bx) / MAX(1, du.vx);
            int range = (LCD_H - DU_BALL - DU_FIELD_TOP) << 8;          /* vertical travel of the ball */
            int v = du.by + du.vy * frames - (DU_FIELD_TOP << 8);
            int err = 14 + (du.spd - DU_SERVE_SPEED) / 30;              /* aiming error, +/- px */
            /* fold the straight-line height back into the court (reflections off top and bottom) */
            v %= 2 * range;
            if (v < 0) {
                v += 2 * range;
            }
            if (v > range) {
                v = 2 * range - v;
            }
            du.cpu_aim = DU_FIELD_TOP + (v >> 8) + DU_BALL / 2 +
                         (int)(bd_rand() % (uint32_t)(2 * err + 1)) - err;
            du.chasing = true;
        }
        if (!du.chasing) {
            return;
        }
        want = du.cpu_aim - DU_PAD_H / 2;
    } else {
        want = (lo + hi) / 2;                /* drift home between shots */
        speed /= 2;
    }
    int d = (CLAMP(want, lo, hi) << 8) - du.cpu;
    du.cpu += CLAMP(d, -speed, speed);
}

/* Play one match. Returns true to play again, false to leave the game. */
static bool duel_play(void)
{
    memset(&du, 0, sizeof du);
    int mid = (DU_FIELD_TOP + LCD_H - DU_PAD_H) / 2;        /* paddle top when centered */
    du.me = (slide_t){ mid, mid, 0, DU_FIELD_TOP, LCD_H - DU_PAD_H };
    du.cpu = mid << 8;
    du_serve(1);
    du_draw_all();
    for (;;) {
        uint32_t next = hal_ms() + G_FRAME_MS;
        int left;
        du_hud(MIN(du.rally, 99));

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
                du_draw_all();
                next = hal_ms() + G_FRAME_MS;
            } else if (k == K_UP) {
                games_slide_step(&du.me, -DU_PAD_NUDGE);
            } else if (k == K_DOWN) {
                games_slide_step(&du.me, DU_PAD_NUDGE);
            } else if (k == 'w' || k == 'i') {
                games_slide_glide(&du.me, -1);
            } else if (k == 's' || k == 'k') {
                games_slide_glide(&du.me, 1);
            } else if (k == K_TOUCH) {       /* the paddle goes under the finger */
                games_slide_glide(&du.me, 0);
                du.me.tgt = CLAMP(in_ty - DU_PAD_H / 2, du.me.lo, du.me.hi);
            } else if (k == ' ' || k == 'a' || k == 'd' || k == 'j' || k == 'l' || k == 'x') {
                games_slide_glide(&du.me, 0);
            }
        }

        /* advance one frame */
        games_slide_tick(&du.me, DU_PAD_VMAX, DU_PAD_VGLIDE);
        du_cpu();
        int point = 0;                       /* +1 the player scored, -1 the CPU did */
        if (du.wait > 0) {
            du.wait--;
        } else {
            point = du_move();
        }
        du_render();
        if (point) {
            if (point > 0) {                 /* a point is worth more after a long rally */
                du.my_pts++;
                du.score += 100u + 10u * (uint32_t)MIN(du.rally, 30);
                sys_beep(990, 90);
            } else {
                du.cpu_pts++;
                sys_beep(170, 220);
            }
            du_scores();
            if (du.my_pts >= DU_WIN || du.cpu_pts >= DU_WIN) {
                break;
            }
            du_serve(point);                 /* serve toward whoever just conceded */
            if (!games_nap(300)) {
                return false;
            }
        }
    }
    bool win = du.my_pts >= DU_WIN;
    if (win) {                               /* match bonus, larger for a wider margin */
        du.score += 1000u + 200u * (uint32_t)(DU_WIN - du.cpu_pts);
    }
    du_hud(0);
    return games_over(G_DUEL, du.score, win ? "YOU WIN" : "CPU WINS");
}

/* DUEL: title card, then matches until the player leaves. */
void games_run_duel(void)
{
    static const char *const help[] = {
        "up down|nudge your paddle", "w   s|glide up / down", "space|stop",
        "p   hold" G_DOT "|pause   leave",
    };
    if (!games_intro(G_DUEL, help, ARRAY_N(help))) {
        return;
    }
    while (duel_play()) {
    }
}
