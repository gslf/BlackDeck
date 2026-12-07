/* BlackDeck - GAMES: internal declarations shared by the files of the arcade.
 *
 *   games.c         the GAMES menu and the public entry point app_games()
 *   games_common.c  input, HUD, message panels, title cards, paddle helper
 *   serpent.c       SERPENT  (snake)
 *   stack.c         STACK    (falling blocks)
 *   wall.c          WALL     (brick breaker)
 *   mines.c         MINES    (minesweeper)
 *   duel.c          DUEL     (paddle duel against the machine)
 *
 * Every game is full screen on the framebuffer, draws only what changed, runs
 * on taps (there is no key-release and no auto-repeat) and uses nothing but
 * the four theme colors. */
#ifndef BD_GAMES_I_H
#define BD_GAMES_I_H

#include "core/bd.h"
#include "hal/hal.h"

/* The games, in menu order. The value is also the slot in cfg.hiscore[]. */
enum { G_SERPENT, G_STACK, G_WALL, G_MINES, G_DUEL, N_GAMES };

/* Name and one-line tagline of a game, shown in the menu and on its title card. */
typedef struct {
    const char *name;
    const char *desc;
} game_info_t;

extern const game_info_t games_info[N_GAMES];

#define G_DOT "\xE2\x80\xA2"                 /* UTF-8 bullet: the "hold" key glyph in hints */
#define G_TOP (FH + 4)                       /* first playfield pixel row under the HUD */
#define G_FRAME_MS 20                        /* frame period of the real-time games (50 fps) */

/* Set once K_QUIT is seen (or a system event is pending): every loop of every
 * game must then unwind immediately, back to the caller of app_games(). */
extern bool games_quit;

/* ------------------------------------------------------------ input, time */

/* Wait up to `ms` milliseconds (-1 = forever) for a key. Letters come back in
 * lower case. Returns K_QUIT and raises games_quit when the app must close,
 * K_NONE (0) on timeout. */
int games_key(int ms);

/* True for the keys that mean "go / confirm": enter and the trackball click. */
static inline bool games_is_go(int k)
{
    return k == K_ENTER || k == K_OK;
}

/* Swallow input for `ms` milliseconds (animations, anti-mash).
 * Returns false when the app must quit. */
bool games_nap(int ms);

/* -------------------------------------------------------------- drawing */

/* Draw `s` horizontally centered at pixel row `y`, on the background color. */
void games_ctext(int y, const char *s, color_t fg);

/* Draw ASCII text `s` at (x, y) with the UI font magnified `scale` times,
 * transparent background. */
void games_big_text(int x, int y, const char *s, int scale, color_t c);

/* Forget what the HUD shows, so the next games_hud() repaints it.
 * Call after anything that redraws the whole screen. */
void games_hud_reset(void);

/* Top status line: the game name as an inverted tag on the left, the printf
 * formatted text right-aligned. Repaints only when the text changed. */
void games_hud(const char *name, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* Centered message box: a title and up to three lines (NULL = unused).
 * When there is more than one line the last one is dimmed. */
void games_panel(const char *title, const char *l1, const char *l2, const char *l3);

/* --------------------------------------------------------- common screens */

/* Show the PAUSED box and wait. Returns true to resume (the caller must
 * redraw everything), false to leave the game. */
bool games_pause(void);

/* Record `score` for game `g` (saving a new high score), show the verdict box
 * titled `title` and wait. Returns true to play again, false for the menu. */
bool games_over(int g, uint32_t score, const char *title);

/* Title card of game `g`: big name, tagline and `n` help lines, each written
 * as "keys|what they do". Returns true to start, false to go back. */
bool games_intro(int g, const char *const *help, int n);

/* --------------------------------------------------------- paddle helper */

/* One paddle axis. Arrows / trackball nudge the target and the paddle glides
 * smoothly to it; letter keys start a continuous glide until stopped. */
typedef struct {
    int pos;                                 /* current position, px */
    int tgt;                                 /* position it is moving toward, px */
    int glide;                               /* -1 / +1 while gliding, 0 otherwise */
    int lo, hi;                              /* allowed range of pos, px */
} slide_t;

/* Nudge the target by `d` pixels (cancels a glide in progress). */
void games_slide_step(slide_t *s, int d);

/* Start a continuous glide in direction `dir` (-1 / +1), or stop with 0. */
void games_slide_glide(slide_t *s, int dir);

/* Advance one frame: move toward the target by at most `vmax` px; while
 * gliding the target runs `vglide` px ahead of the paddle. */
void games_slide_tick(slide_t *s, int vmax, int vglide);

/* Unit directions (x256) for paddle returns: { sin, cos } of 5, 15, 30, 45 and
 * 56 degrees away from the paddle's normal. Index 0 sends the ball back almost
 * straight (it hit the middle of the paddle), 4 the most sideways (the edge). */
#define G_BALL_DIRS 5
extern const int16_t games_ball_dir[G_BALL_DIRS][2];

/* ------------------------------------------------------------- the games */

/* Each one shows its title card and then plays rounds until the player
 * leaves (or the app must quit: check games_quit afterwards). */
void games_run_serpent(void);
void games_run_stack(void);
void games_run_wall(void);
void games_run_mines(void);
void games_run_duel(void);

#endif
