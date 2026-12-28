/* BlackDeck - chess: playing moves in the game shown on screen.
 *
 * The actions behind the keys and the menu: play a move (with its sound and the
 * end-of-game notice), let the computer move, hint, undo, new game. Every change
 * to the game is saved at once. */
#include "modules/chess/chess_i.h"

#define MSG_MS        1300                   /* how long a status message stays */
#define HINT_MSG_MS   5000                   /* ... and a hint */
#define HINT_DEPTH    8                      /* search limits for a hint */
#define HINT_MS       1200

/* Show a status message in the panel for MSG_MS. */
void chess_flash(const char *s)
{
    bd_strlcpy(U.msg, s, sizeof U.msg);
    U.msg_until = hal_ms() + MSG_MS;
    if (!U.msg_until)
        U.msg_until = 1;                     /* 0 means "no message" */
}

/* Is it the computer's turn? */
bool chess_cpu_turn(void)
{
    return U.mode != MODE_TWO && E->side != U.mode;
}

/* Play the legal move m in the game, with its sound, the end-of-game notice
 * and the save. cpu: the move is the computer's (only changes the sounds). */
void chess_play(move_t m, bool cpu)
{
    bool cap = chess_is_tactical(m);
    chess_game_play(m);
    U.sel = -1;
    U.ntyped = 0;
    U.want_promo = false;
    U.hint = 0;
    U.msg_until = 0;
    if (E->state == ST_MATE) {               /* beeps: frequency in Hz, duration in ms */
        sys_beep(cpu ? 330 : 1320, 250);     /* low when the computer mates, high otherwise */
        ui_toast("checkmate - %s wins", E->side ? "white" : "black");
    } else if (E->state != ST_PLAY) {
        sys_beep(660, 200);
        ui_toast("draw");
    } else if (E->incheck) {
        sys_beep(1480, 40);
    } else {
        sys_beep(cap ? 520 : cpu ? 740 : 880, cap ? 30 : 15);
    }
    chess_save_game();
}

/* Search progress callback: show the depth reached. */
static void on_progress(void)
{
    chess_draw_panel();                      /* flushed by the next input poll */
}

/* CPU to move: think at the configured level and play the result.
 * Returns the reason the search stopped if the user interrupted it (AB_LEAVE,
 * AB_MENU; no move is played then), AB_NONE otherwise. */
int chess_cpu_move(void)
{
    const level_t *lv = &chess_levels[CLAMP(cfg.chess_level, 1, N_LEVELS) - 1];
    U.thinking = 1;
    E->depth = 0;
    chess_draw(false);
    gfx_flush();
    move_t m = chess_think(lv->depth, lv->ms, lv->noise, on_progress);
    U.thinking = 0;
    if (E->abort == AB_LEAVE || E->abort == AB_MENU)
        return E->abort;
    if (m)
        chess_play(m, true);
    return AB_NONE;
}

/* Let the engine suggest a move for the human: highlighted on the board and
 * named in the status line for a few seconds. */
void chess_hint(void)
{
    char c[8], b[24];
    if (E->state != ST_PLAY || chess_cpu_turn())
        return;
    U.thinking = 1;
    E->depth = 0;
    chess_draw(false);
    gfx_flush();
    move_t m = chess_think(HINT_DEPTH, HINT_MS, 0, on_progress);
    U.thinking = 0;
    if (E->abort == AB_LEAVE || E->abort == AB_MENU || !m)
        return;
    U.hint = m;
    U.sel = -1;
    U.ntyped = 0;
    chess_coord(m, c);
    snprintf(b, sizeof b, "hint: %s", c);
    chess_flash(b);
    U.msg_until = hal_ms() + HINT_MSG_MS;
    if (!U.msg_until)
        U.msg_until = 1;
}

/* Take back the human's last move (and the computer's reply to it). */
void chess_undo(void)
{
    if (!E->nu) {
        chess_flash("nothing to undo");
        return;
    }
    chess_game_undo();
    if (U.mode != MODE_TWO) {
        while (E->nu && chess_cpu_turn())
            chess_game_undo();
    }
    U.sel = -1;
    U.ntyped = 0;
    U.want_promo = false;
    U.hint = 0;
    chess_save_game();
}

/* Start a new game; mode = MODE_* is remembered as the default for next time. */
void chess_new_game(int mode)
{
    U.mode = mode;
    U.flip = mode == MODE_BLACK;
    U.sel = -1;
    U.ntyped = 0;
    U.want_promo = false;
    U.hint = 0;
    U.msg_until = 0;
    U.cf = 4;                                /* cursor on the human's king pawn */
    U.cr = U.flip ? 6 : 1;
    if (cfg.chess_side != mode) {
        cfg.chess_side = (uint8_t)mode;
        cfg_save();
    }
    chess_game_new();
    chess_save_game();
}
