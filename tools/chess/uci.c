/* BlackDeck chess engine behind a minimal UCI front-end, for strength tests on a PC.
 *
 * Build from the repository root (engine files only, no user interface):
 *
 *   gcc -O2 -I. -Icommons -Iflavours/tdeck -o uci tools/chess/uci.c commons/modules/chess/chess_board.c \
 *       commons/modules/chess/chess_movegen.c commons/modules/chess/chess_search.c \
 *       commons/modules/chess/chess_game.c commons/modules/chess/chess_notation.c
 *
 * The clock is virtual: time advances with the node count at `nps` nodes per
 * second, so a fast PC plays exactly the moves the T-Deck would find in the
 * same thinking time. Extra commands: `nps N`, `level N` (1-10), `status`. */
#include <stdio.h>
#include <stdint.h>
#include "modules/chess/chess_i.h"

static uint32_t vnps = 60000;        /* speed of the virtual clock, nodes per second */
static uint32_t vbase;               /* virtual time at which the current search started */

/* ---- the few system functions the engine needs ---- */

/* Virtual clock in ms: advances with the nodes searched. */
uint32_t hal_ms(void)
{
    return vbase + (uint32_t)((uint64_t)(E ? E->nodes : 0) * 1000 / vnps);
}

/* No keyboard: the search is never interrupted. */
int in_get(int t)
{
    (void)t;
    return 0;
}

void in_activity(void)
{
}

/* xorshift32 with a fixed seed, so games can be reproduced. */
uint32_t bd_rand(void)
{
    static uint32_t s = 2463534242u;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

/* "position startpos moves e2e4 e7e5 ...": new game, then replay the moves.
 * Only the standard starting position is supported. */
static void set_position(char *p)
{
    chess_game_new();
    char *m = strstr(p, "moves");
    if (!m)
        return;
    for (char *t = strtok(m + 5, " \n"); t; t = strtok(NULL, " \n")) {
        if (strlen(t) < 4 || E->state != ST_PLAY)
            break;
        int promo = 0;
        if (t[4] == 'n') promo = KNIGHT;
        else if (t[4] == 'b') promo = BISHOP;
        else if (t[4] == 'r') promo = ROOK;
        else if (t[4] == 'q') promo = QUEEN;
        move_t mv = chess_find_move(SQ(t[0] - 'a', t[1] - '1'), SQ(t[2] - 'a', t[3] - '1'), promo);
        if (!mv) {
            printf("info string illegal move %s\n", t);
            break;
        }
        chess_game_play(mv);
    }
}

/* Read UCI commands from stdin until "quit". */
int main(void)
{
    char line[8192], c[8];
    int level = N_LEVELS;
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (!chess_eng_alloc())
        return 1;
    chess_game_new();
    while (fgets(line, sizeof line, stdin)) {
        if (!strncmp(line, "ucinewgame", 10)) {
            if (E->tt)
                memset(E->tt, 0, (E->ttmask + 1) * sizeof(tt_t));
            chess_game_new();
        } else if (!strncmp(line, "uci", 3)) {
            printf("id name BlackDeck\nid author BlackDeck\nuciok\n");
        } else if (!strncmp(line, "isready", 7)) {
            printf("readyok\n");
        } else if (!strncmp(line, "nps ", 4)) {
            vnps = (uint32_t)atoi(line + 4);
        } else if (!strncmp(line, "level ", 6)) {
            level = CLAMP(atoi(line + 6), 1, N_LEVELS);
        } else if (!strncmp(line, "position", 8)) {
            set_position(line);
        } else if (!strncmp(line, "status", 6)) {
            printf("status %d\n", E->state);         /* ST_*: 0 = game in progress */
        } else if (!strncmp(line, "go", 2)) {
            const level_t *lv = &chess_levels[level - 1];
            vbase += 100000;                  /* each search starts on a fresh stretch of the clock */
            move_t m = E->state == ST_PLAY ? chess_think(lv->depth, lv->ms, lv->noise, NULL) : 0;
            uint32_t el = hal_ms() - E->t0;
            if (m)
                chess_coord(m, c);
            else
                strcpy(c, "0000");
            printf("info depth %d score cp %d nodes %u time %u\nbestmove %s\n", E->depth, E->score,
                   (unsigned)E->nodes, (unsigned)el, c);
        } else if (!strncmp(line, "quit", 4)) {
            break;
        }
    }
    return 0;
}
