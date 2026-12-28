/* BlackDeck - chess engine: move generation and the rules that need a board scan.
 *
 * Moves are generated pseudo-legally (a move may leave the own king in check)
 * onto the shared move stack E->ms; the caller plays each one with chess_make()
 * and drops it if chess_illegal() says so. Also here: the attack test behind
 * check detection, and the draw rules used by both the search and the game
 * (insufficient material, repetition). */
#include "modules/chess/chess_i.h"

/* Step offsets on the 0x88 board. */
static const int8_t dirs[8] = { -16, -1, 1, 16, -17, -15, 15, 17 };   /* rook 0-3, bishop 4-7 */
static const int8_t ndirs[8] = { -33, -31, -18, -14, 14, 18, 31, 33 };   /* knight jumps */
#define N_ROOK_DIRS 4                        /* dirs[0..3] are the straight lines */

/* Is square sq attacked by a piece of colour `by`? */
int chess_attacked(int sq, int by)
{
    const uint8_t *b = E->board;
    int p = PC(by, PAWN), t, i;

    /* pawns: look one rank back from the attacker's point of view, both diagonals */
    t = sq + (by ? 15 : -15);
    if (!OFF(t) && b[t] == p)
        return 1;
    t = sq + (by ? 17 : -17);
    if (!OFF(t) && b[t] == p)
        return 1;

    p = PC(by, KNIGHT);
    for (i = 0; i < 8; i++) {
        t = sq + ndirs[i];
        if (!OFF(t) && b[t] == p)
            return 1;
    }

    p = PC(by, KING);
    for (i = 0; i < 8; i++) {
        t = sq + dirs[i];
        if (!OFF(t) && b[t] == p)
            return 1;
    }

    /* sliders: walk each line to the first piece; rook or queen on straight
     * lines, bishop or queen on diagonals */
    for (i = 0; i < 8; i++) {
        int d = dirs[i], a = PC(by, i < N_ROOK_DIRS ? ROOK : BISHOP), q = PC(by, QUEEN);
        for (t = sq + d; !OFF(t); t += d) {
            if (b[t]) {
                if (b[t] == a || b[t] == q)
                    return 1;
                break;
            }
        }
    }
    return 0;
}

/* Push a move on the shared stack; promo != 0 pushes the four promotions
 * (queen first). Moves that do not fit are silently dropped. */
static void addm(int from, int to, int promo)
{
    if (E->nms >= MSTACK)
        return;
    if (promo) {
        if (E->nms + 4 > MSTACK)
            return;
        for (int p = PROMO_QUEEN; p >= 0; p--)
            E->ms[E->nms++].m = MV(from, to, p);
    } else {
        E->ms[E->nms++].m = MV(from, to, 0);
    }
}

/* Pseudo-legal moves of the side to move, pushed on the shared stack;
 * caps: only captures and promotions. */
void chess_gen(int caps)
{
    const uint8_t *b = E->board;
    int c = E->side, t, i;

    for (int sq = 0; sq < BOARD_END; sq++) {
        if (OFF(sq)) {                       /* past the h-file: jump to the next rank */
            sq += 7;
            continue;
        }
        int pc = b[sq];
        if (!pc || PCOL(pc) != c)
            continue;
        switch (PT(pc)) {
        case PAWN: {
            int fwd = c ? -16 : 16;
            t = sq + fwd;
            if (OFF(t))
                break;
            int promo = RK(t) == (c ? 0 : 7);
            if (!b[t] && (!caps || promo)) {
                addm(sq, t, promo);
                /* double step from the starting rank */
                if (!caps && RK(sq) == (c ? 6 : 1) && !b[t + fwd])
                    addm(sq, t + fwd, 0);
            }
            for (i = -1; i <= 1; i += 2) {   /* captures, en passant included */
                t = sq + fwd + i;
                if (OFF(t))
                    continue;
                if (b[t] ? PCOL(b[t]) != c : t == E->ep)
                    addm(sq, t, promo);
            }
            break;
        }
        case KNIGHT:
            for (i = 0; i < 8; i++) {
                t = sq + ndirs[i];
                if (OFF(t))
                    continue;
                if (b[t] ? PCOL(b[t]) != c : !caps)
                    addm(sq, t, 0);
            }
            break;
        case KING:
            for (i = 0; i < 8; i++) {
                t = sq + dirs[i];
                if (OFF(t))
                    continue;
                if (b[t] ? PCOL(b[t]) != c : !caps)
                    addm(sq, t, 0);
            }
            /* castling: squares between king and rook empty, king not in check and
             * not passing over an attacked square (the arrival square is covered
             * by the usual legality test) */
            if (!caps && sq == (c ? SQ_E8 : SQ_E1) && (E->castle & (c ? CASTLE_BLACK : CASTLE_WHITE))) {
                int r = PC(c, ROOK);
                if ((E->castle & (c ? CASTLE_BK : CASTLE_WK)) && !b[sq + 1] && !b[sq + 2] && b[sq + 3] == r &&
                    !chess_attacked(sq, c ^ 1) && !chess_attacked(sq + 1, c ^ 1))
                    addm(sq, sq + 2, 0);
                if ((E->castle & (c ? CASTLE_BQ : CASTLE_WQ)) && !b[sq - 1] && !b[sq - 2] && !b[sq - 3] &&
                    b[sq - 4] == r && !chess_attacked(sq, c ^ 1) && !chess_attacked(sq - 1, c ^ 1))
                    addm(sq, sq - 2, 0);
            }
            break;
        default: {                           /* bishop, rook, queen */
            int pt = PT(pc);
            int first = pt == BISHOP ? N_ROOK_DIRS : 0, last = pt == ROOK ? N_ROOK_DIRS : 8;
            for (i = first; i < last; i++) {
                int d = dirs[i];
                for (t = sq + d; !OFF(t); t += d) {
                    if (b[t]) {
                        if (PCOL(b[t]) != c)
                            addm(sq, t, 0);
                        break;
                    }
                    if (!caps)
                        addm(sq, t, 0);
                }
            }
        }
        }
    }
}

/* Count the legal moves of the side to move; if `out` is not NULL they are also
 * stored there (room for 256). The move stack is left as it was. */
int chess_legal_moves(move_t *out)
{
    int base = E->nms, n = 0;
    chess_gen(0);
    for (int i = base; i < E->nms; i++) {
        chess_make(E->ms[i].m);
        if (!chess_illegal()) {
            if (out)
                out[n] = E->ms[i].m;
            n++;
        }
        chess_unmake();
    }
    E->nms = base;
    return n;
}

/* Draw by insufficient material: bare kings, a single minor piece, or only
 * bishops that all stand on squares of one colour. */
int chess_insufficient(void)
{
    const uint8_t (*n)[7] = E->cnt;
    if (n[0][PAWN] | n[1][PAWN] | n[0][ROOK] | n[1][ROOK] | n[0][QUEEN] | n[1][QUEEN])
        return 0;
    int minors = n[0][KNIGHT] + n[0][BISHOP] + n[1][KNIGHT] + n[1][BISHOP];
    if (minors <= 1)
        return 1;
    if (n[0][KNIGHT] | n[1][KNIGHT])
        return 0;
    int col = -1;                            /* only bishops: all on one colour? */
    for (int sq = 0; sq < BOARD_END; sq++) {
        if (OFF(sq) || PT(E->board[sq]) != BISHOP)
            continue;
        int k = (FL(sq) + RK(sq)) & 1;
        if (col < 0)
            col = k;
        else if (col != k)
            return 0;
    }
    return 1;
}

/* How many earlier positions (same side to move) equal the current one. Only
 * looks back as far as the last capture or pawn move, and stops counting once
 * `stop_at` have been found. */
int chess_repetitions(int stop_at)
{
    int n = 0;
    for (int i = E->nu - 2; i >= 0 && i >= E->nu - E->half; i -= 2) {
        if (E->undo[i].hash == E->hash && ++n >= stop_at)
            break;
    }
    return n;
}
