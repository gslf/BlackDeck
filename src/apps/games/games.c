/* BlackDeck - GAMES: a five-cabinet arcade. SERPENT, STACK, WALL, MINES, DUEL.
 *
 * This file is the front door: the GAMES menu (with the high score of each
 * game) and the public entry point app_games(). The games themselves live in
 * one file each; what they share is in games_common.c / games_i.h. */
#include "apps/games/games_i.h"

const game_info_t games_info[N_GAMES] = {
    { "SERPENT", "eat, grow, don't bite yourself" },
    { "STACK",   "drop the blocks, clear the lines" },
    { "WALL",    "bat the ball, break the bricks" },
    { "MINES",   "clear the field, trust the numbers" },
    { "DUEL",    "paddle duel, first to nine" },
};

#define MENU_ROWS_PER_GAME 2                 /* name line + tagline */
#define MENU_SCORE_COLS 8                    /* width of the right-aligned high score column */

/* Run game `g` (a G_* value) until the player comes back to the menu. */
static void run_game(int g)
{
    switch (g) {
    case G_SERPENT: games_run_serpent(); break;
    case G_STACK:   games_run_stack(); break;
    case G_WALL:    games_run_wall(); break;
    case G_MINES:   games_run_mines(); break;
    case G_DUEL:    games_run_duel(); break;
    }
}

/* Text row of the first menu entry: the list sits a little above the middle of the body. */
static int menu_first_row(void)
{
    return BODY_ROW + 1 + (BODY_ROWS - MENU_ROWS_PER_GAME * N_GAMES) / 3;
}

/* Draw the whole menu with entry `sel` highlighted. */
static void menu_draw(int sel)
{
    ui_frame("GAMES", "^q:back");
    tui_text(1, ROWS - 2, "enter:play  1-5/letter:pick", A_DIM);
    int r0 = menu_first_row();
    for (int i = 0; i < N_GAMES; i++) {
        int r = r0 + MENU_ROWS_PER_GAME * i;
        int attr = i == sel ? A_INV : A_NORM;
        if (i == sel) {
            tui_textn(0, r, COLS, "", A_INV);                /* highlight bar across the row */
        }
        tui_char(1, r, i == sel ? CH_TRI_R : ' ', attr);
        tui_char(3, r, '1' + i, i == sel ? A_INV : A_DIM);
        tui_text(5, r, games_info[i].name, i == sel ? A_INV : A_HI);
        if (cfg.hiscore[i]) {
            tui_printf(COLS - MENU_SCORE_COLS, r, attr, "%7u", (unsigned)MIN(cfg.hiscore[i], 9999999u));
        } else {
            tui_text(COLS - MENU_SCORE_COLS, r, "      -", i == sel ? A_INV : A_DIM);
        }
        tui_textn(5, r + 1, COLS - 6, games_info[i].desc, A_DIM);
    }
}

/* The GAMES app: pick a game from the menu, play, come back. Returns when the
 * player leaves the menu or the system needs the screen. */
void app_games(void)
{
    static int sel;                          /* remembered between visits */
    games_quit = false;
    for (;;) {
        sel = CLAMP(sel, 0, N_GAMES - 1);
        menu_draw(sel);
        int r0 = menu_first_row();

        int k = games_key(-1);
        int pick = -1;                       /* game to start, if any */
        if (games_quit || IS_BACK(k) || k == K_BKSP) {
            return;
        }
        if (k == K_UP || k == K_LEFT) {
            sel = (sel + N_GAMES - 1) % N_GAMES;
        } else if (k == K_DOWN || k == K_RIGHT) {
            sel = (sel + 1) % N_GAMES;
        } else if (games_is_go(k)) {
            pick = sel;
        } else if (k >= '1' && k < '1' + N_GAMES) {
            pick = k - '1';
        } else if (k == K_TOUCH) {
            int row = in_ty / FH - r0;
            if (row >= 0 && row < MENU_ROWS_PER_GAME * N_GAMES) {
                pick = row / MENU_ROWS_PER_GAME;
            }
        } else if (k >= 'a' && k <= 'z') {
            /* a unique initial starts the game, a shared one cycles through its games */
            int matches = 0, next = -1;
            for (int i = 1; i <= N_GAMES; i++) {
                int idx = (sel + i) % N_GAMES;
                if (games_info[idx].name[0] + 32 == k) {     /* names are upper case */
                    matches++;
                    if (next < 0) {
                        next = idx;
                    }
                }
            }
            if (matches == 1) {
                pick = next;
            } else if (next >= 0) {
                sel = next;
            }
        }

        if (pick >= 0) {
            sel = pick;
            run_game(pick);
            if (games_quit || sys_pending()) {
                return;
            }
        }
    }
}
