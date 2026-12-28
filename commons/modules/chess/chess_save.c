/* BlackDeck - chess: the saved game.
 *
 * The game in progress is written to internal flash after every move and
 * replayed when the app starts again. The file is plain text:
 *
 *   BDCHESS1 <mode> <flip>
 *   e2e4 e7e5 g1f3 ... (coordinate moves, ten per line, promotions as e7e8q)
 *
 * where mode is MODE_* and flip is 1 when the board is shown from black's side. */
#include "modules/chess/chess_i.h"

#define SAVE_PATH     "/int/chess.sav"
#define SAVE_MAX      16384                  /* largest file accepted when loading */
#define SAVE_PER_MOVE 6                      /* bytes per move: 4 squares, promotion, separator */
#define SAVE_HEADER   48                     /* room for the first line */
#define SAVE_PER_LINE 10                     /* moves per line */

static const char promo_letter[] = "nbrq";   /* by promotion field of a move */

/* Write the game (mode, board orientation and all moves played) to SAVE_PATH. */
void chess_save_game(void)
{
    size_t cap = (size_t)E->nu * SAVE_PER_MOVE + SAVE_HEADER;
    char *b = malloc(cap);
    if (!b)
        return;
    int n = snprintf(b, cap, "BDCHESS1 %d %d\n", U.mode, U.flip);
    for (int i = 0; i < E->nu; i++) {
        move_t m = E->undo[i].m;
        int from = MFROM(m), to = MTO(m);
        b[n++] = (char)('a' + FL(from));
        b[n++] = (char)('1' + RK(from));
        b[n++] = (char)('a' + FL(to));
        b[n++] = (char)('1' + RK(to));
        if (E->undo[i].promo)
            b[n++] = promo_letter[MPROMO_BITS(m)];
        b[n++] = (i % SAVE_PER_LINE == SAVE_PER_LINE - 1) ? '\n' : ' ';
    }
    fs_write_all(SAVE_PATH, b, (size_t)n);
    free(b);
}

/* Load the saved game on top of a freshly started one: sets mode and board
 * orientation and replays the moves as far as the file is sane (it stops at the
 * first move that is malformed or not legal). Does nothing without a valid file. */
void chess_load_game(void)
{
    size_t len = 0;
    char *b = fs_read_all(SAVE_PATH, &len, SAVE_MAX);
    if (!b)
        return;
    int mode = -1, flip = 0, pos = 0;
    if (sscanf(b, "BDCHESS1 %d %d%n", &mode, &flip, &pos) >= 2 && pos > 0 && mode >= 0 && mode <= MODE_TWO) {
        U.mode = mode;
        U.flip = flip != 0;
        const char *p = b + pos;
        while (E->state == ST_PLAY) {
            while (*p == ' ' || *p == '\n' || *p == '\r')
                p++;
            if (p[0] < 'a' || p[0] > 'h' || p[1] < '1' || p[1] > '8' ||
                p[2] < 'a' || p[2] > 'h' || p[3] < '1' || p[3] > '8')
                break;
            int from = SQ(p[0] - 'a', p[1] - '1'), to = SQ(p[2] - 'a', p[3] - '1'), promo = 0;
            p += 4;
            const char *q = *p ? strchr(promo_letter, *p) : NULL;
            if (q) {
                promo = KNIGHT + (int)(q - promo_letter);
                p++;
            }
            move_t m = chess_find_move(from, to, promo);
            /* a promotion letter must be there exactly when the move promotes */
            if (!m || (promo != 0) != (chess_is_promo(m) != 0))
                break;
            chess_game_play(m);
        }
    }
    free(b);
}
