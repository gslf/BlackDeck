/* BlackDeck - chess engine: the position.
 *
 * Owns the engine context (allocation, Zobrist keys, transposition table memory),
 * sets a position up from a FEN string and plays / takes back moves on it.
 * Hash, material, piece-square sums, game phase and piece counts are all updated
 * incrementally, one piece placed or removed at a time, so the search never has
 * to recompute them. */
#include "modules/chess/chess_i.h"

eng_t *chess_eng;

const char chess_start_fen[] = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq -";

/* Piece values in centipawns and weight in the game phase, indexed by piece type. */
const int16_t chess_pval[7] = { 0, 100, 320, 330, 500, 900, 0 };
const uint8_t chess_pphase[7] = { 0, 0, 1, 1, 2, 4, 0 };

/* Rows of chess_pst[] that are not simply "piece type - 1". */
enum { PST_PAWN_EG = 6, PST_KING_EG = 7 };

/* Piece-square tables, white's view, a8 first. Rows 0-5 are pawn..king for the
 * middlegame; pawn and king have a second table for the endgame (rows 6 and 7),
 * the other pieces use the same one in both. */
const int8_t chess_pst[8][64] = {
    { /* pawn, middlegame */
        0, 0, 0, 0, 0, 0, 0, 0,   50, 50, 50, 50, 50, 50, 50, 50,
        12, 14, 20, 28, 28, 20, 14, 12,   6, 8, 12, 24, 24, 12, 8, 6,
        0, 2, 6, 22, 22, 4, 0, 0,   4, 0, -4, 4, 4, -8, 0, 4,
        4, 8, 8, -20, -20, 10, 10, 4,   0, 0, 0, 0, 0, 0, 0, 0 },
    { /* knight */
        -50, -36, -28, -26, -26, -28, -36, -50,   -36, -18, 0, 4, 4, 0, -18, -36,
        -28, 2, 12, 16, 16, 12, 2, -28,   -26, 6, 16, 22, 22, 16, 6, -26,
        -26, 2, 16, 20, 20, 16, 2, -26,   -28, 6, 10, 14, 14, 10, 6, -28,
        -36, -18, 0, 6, 6, 0, -18, -36,   -50, -34, -28, -26, -26, -28, -34, -50 },
    { /* bishop */
        -20, -10, -10, -10, -10, -10, -10, -20,   -10, 0, 0, 0, 0, 0, 0, -10,
        -10, 0, 6, 10, 10, 6, 0, -10,   -10, 6, 6, 12, 12, 6, 6, -10,
        -10, 0, 12, 12, 12, 12, 0, -10,   -10, 10, 10, 8, 8, 10, 10, -10,
        -10, 8, 0, 2, 2, 0, 8, -10,   -20, -10, -12, -10, -10, -12, -10, -20 },
    { /* rook */
        0, 0, 0, 0, 0, 0, 0, 0,   8, 12, 12, 12, 12, 12, 12, 8,
        -4, 0, 0, 0, 0, 0, 0, -4,   -4, 0, 0, 0, 0, 0, 0, -4,
        -4, 0, 0, 0, 0, 0, 0, -4,   -4, 0, 0, 0, 0, 0, 0, -4,
        -4, 0, 0, 0, 0, 0, 0, -4,   0, 0, 2, 8, 8, 4, 0, 0 },
    { /* queen */
        -20, -10, -10, -5, -5, -10, -10, -20,   -10, 0, 0, 0, 0, 0, 0, -10,
        -10, 0, 5, 5, 5, 5, 0, -10,   -5, 0, 5, 6, 6, 5, 0, -5,
        -5, 0, 5, 6, 6, 5, 0, -5,   -10, 4, 5, 5, 5, 5, 0, -10,
        -10, 0, 4, 0, 0, 0, 0, -10,   -20, -10, -10, -4, -4, -10, -10, -20 },
    { /* king, middlegame */
        -30, -40, -40, -50, -50, -40, -40, -30,   -30, -40, -40, -50, -50, -40, -40, -30,
        -30, -40, -40, -50, -50, -40, -40, -30,   -30, -40, -40, -50, -50, -40, -40, -30,
        -20, -30, -30, -40, -40, -30, -30, -20,   -10, -20, -20, -24, -24, -20, -20, -10,
        18, 20, -4, -10, -10, -4, 20, 18,   20, 30, 12, -6, 0, 6, 32, 20 },
    { /* pawn, endgame */
        0, 0, 0, 0, 0, 0, 0, 0,   80, 80, 80, 80, 80, 80, 80, 80,
        50, 50, 50, 50, 50, 50, 50, 50,   30, 30, 30, 30, 30, 30, 30, 30,
        18, 18, 18, 18, 18, 18, 18, 18,   10, 10, 10, 10, 10, 10, 10, 10,
        8, 8, 8, 8, 8, 8, 8, 8,   0, 0, 0, 0, 0, 0, 0, 0 },
    { /* king, endgame */
        -50, -36, -26, -20, -20, -26, -36, -50,   -30, -14, -6, 0, 0, -6, -14, -30,
        -26, -6, 18, 26, 26, 18, -6, -26,   -22, 0, 26, 36, 36, 26, 0, -22,
        -22, 0, 26, 36, 36, 26, 0, -22,   -26, -6, 18, 26, 26, 18, -6, -26,
        -30, -20, -4, 0, 0, -4, -20, -30,   -50, -32, -28, -24, -24, -28, -32, -50 },
};

/* ------------------------------------------------------ placing pieces */

/* Index into a piece-square table for a piece of colour c on sq: the tables are
 * written from white's side with a8 first, so white's ranks are mirrored. */
static inline int pst_index(int sq, int c)
{
    return c ? RK(sq) * 8 + FL(sq) : (7 - RK(sq)) * 8 + FL(sq);
}

/* Put piece pc on the (empty) square sq, updating hash and evaluation terms. */
static void put(int sq, int pc)
{
    int c = PCOL(pc), t = PT(pc);
    int i = pst_index(sq, c);
    E->board[sq] = (uint8_t)pc;
    E->hash ^= E->zob[pc][S64(sq)];
    E->mg[c] += chess_pval[t] + chess_pst[t - 1][i];
    E->eg[c] += chess_pval[t] + chess_pst[t == PAWN ? PST_PAWN_EG : t == KING ? PST_KING_EG : t - 1][i];
    E->phase += chess_pphase[t];
    E->cnt[c][t]++;
}

/* Remove the piece standing on sq, updating hash and evaluation terms. */
static void rem(int sq)
{
    int pc = E->board[sq], c = PCOL(pc), t = PT(pc);
    int i = pst_index(sq, c);
    E->board[sq] = EMPTY;
    E->hash ^= E->zob[pc][S64(sq)];
    E->mg[c] -= chess_pval[t] + chess_pst[t - 1][i];
    E->eg[c] -= chess_pval[t] + chess_pst[t == PAWN ? PST_PAWN_EG : t == KING ? PST_KING_EG : t - 1][i];
    E->phase -= chess_pphase[t];
    E->cnt[c][t]--;
}

/* ------------------------------------------------------- playing moves */

/* Castling rights that survive a move touching sq (as origin or target): a move
 * from or to a king's or rook's home square ends the rights that depend on it. */
static int cmask(int sq)
{
    switch (sq) {
    case SQ_E1: return CASTLE_ALL & ~CASTLE_WHITE;
    case SQ_H1: return CASTLE_ALL & ~CASTLE_WK;
    case SQ_A1: return CASTLE_ALL & ~CASTLE_WQ;
    case SQ_E8: return CASTLE_ALL & ~CASTLE_BLACK;
    case SQ_H8: return CASTLE_ALL & ~CASTLE_BK;
    case SQ_A8: return CASTLE_ALL & ~CASTLE_BQ;
    }
    return CASTLE_ALL;
}

/* Play the pseudo-legal move m for the side to move and push an undo record.
 * The caller checks with chess_illegal() whether the mover's king was left in check. */
void chess_make(move_t m)
{
    undo_t *u = &E->undo[E->nu++];
    int from = MFROM(m), to = MTO(m), pc = E->board[from], t = PT(pc), c = E->side;

    u->hash = E->hash;
    u->m = m;
    u->castle = (uint8_t)E->castle;
    u->ep = (int8_t)E->ep;
    u->half = (uint8_t)E->half;
    u->cap = E->board[to];
    u->promo = 0;

    E->half++;
    if (u->cap) {
        rem(to);
        E->half = 0;
    }
    rem(from);

    int ep = -1;                             /* en passant square created by this move */
    if (t == PAWN) {
        int fwd = c ? -16 : 16;              /* one rank forward for the mover */
        E->half = 0;
        if (to == E->ep) {
            rem(to - fwd);                   /* en passant: the pawn taken is behind the target */
        } else if (to - from == 2 * fwd) {   /* ep square only if it can be used */
            int e = PC(c ^ 1, PAWN);
            if ((!OFF(to - 1) && E->board[to - 1] == e) || (!OFF(to + 1) && E->board[to + 1] == e))
                ep = from + fwd;
        }
        if (RK(to) == (c ? 0 : 7)) {         /* promotion: another piece lands on the square */
            pc = PC(c, MPROMO(m));
            u->promo = 1;
        }
    } else if (t == KING) {
        E->ksq[c] = to;
        if (to - from == 2) {                /* king side castling: rook h -> f */
            rem(to + 1);
            put(to - 1, PC(c, ROOK));
        } else if (from - to == 2) {         /* queen side castling: rook a -> d */
            rem(to - 2);
            put(to + 1, PC(c, ROOK));
        }
    }
    put(to, pc);

    E->hash ^= E->zcastle[E->castle];
    E->castle &= cmask(from) & cmask(to);
    E->hash ^= E->zcastle[E->castle];
    if (E->ep >= 0)
        E->hash ^= E->zep[FL(E->ep)];
    E->ep = ep;
    if (ep >= 0)
        E->hash ^= E->zep[FL(ep)];
    E->side ^= 1;
    E->hash ^= E->zside;
}

/* Take back the last move played with chess_make(). */
void chess_unmake(void)
{
    undo_t *u = &E->undo[--E->nu];
    int from = MFROM(u->m), to = MTO(u->m), c = E->side ^ 1, pc = E->board[to], fwd = c ? -16 : 16;

    E->side = c;
    rem(to);
    if (PT(pc) == KING) {
        E->ksq[c] = from;
        if (to - from == 2) {                /* king side castling: rook f -> h */
            rem(to - 1);
            put(to + 1, PC(c, ROOK));
        } else if (from - to == 2) {         /* queen side castling: rook d -> a */
            rem(to + 1);
            put(to - 2, PC(c, ROOK));
        }
    } else if (u->promo) {
        pc = PC(c, PAWN);                    /* the promoted piece turns back into a pawn */
    } else if (PT(pc) == PAWN && u->ep >= 0 && to == u->ep) {
        put(to - fwd, PC(c ^ 1, PAWN));      /* en passant: the taken pawn comes back */
    }
    put(from, pc);
    if (u->cap)
        put(to, u->cap);
    E->castle = u->castle;
    E->ep = u->ep;
    E->half = u->half;
    E->hash = u->hash;                       /* put/rem above scrambled it: restore the saved one */
}

/* Pass the turn without moving (null-move pruning in the search). */
void chess_make_null(void)
{
    undo_t *u = &E->undo[E->nu++];
    u->hash = E->hash;
    u->m = 0;
    u->ep = (int8_t)E->ep;
    u->half = (uint8_t)E->half;
    if (E->ep >= 0)
        E->hash ^= E->zep[FL(E->ep)];
    E->ep = -1;
    E->half = 0;                             /* also keeps repetition checks from looking past it */
    E->side ^= 1;
    E->hash ^= E->zside;
}

/* Take back chess_make_null(). */
void chess_unmake_null(void)
{
    undo_t *u = &E->undo[--E->nu];
    E->side ^= 1;
    E->ep = u->ep;
    E->half = u->half;
    E->hash = u->hash;
}

/* ------------------------------------------------------ engine context */

/* xorshift64 step: next pseudo-random 64-bit number, state in *s. */
static uint64_t rnd64(uint64_t *s)
{
    uint64_t x = *s;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return *s = x;
}

/* Allocate the engine context and fill the Zobrist keys (always the same ones,
 * from a fixed seed). The transposition table is optional: its size is halved
 * until the allocation fits and the engine does without if even the smallest
 * fails. Returns false if the context itself cannot be allocated. */
bool chess_eng_alloc(void)
{
    E = calloc(1, sizeof *E);
    if (!E)
        return false;
    uint64_t s = 0x9E3779B97F4A7C15ull;
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 64; j++)
            E->zob[i][j] = rnd64(&s);
    for (int i = 0; i < 16; i++)
        E->zcastle[i] = rnd64(&s);
    for (int i = 0; i < 8; i++)
        E->zep[i] = rnd64(&s);
    E->zside = rnd64(&s);
    /* 1.5 MB down to 48 KB, or none */
    for (uint32_t n = TT_ENTRIES; n >= TT_MIN_ENTRIES && !E->tt; n >>= 1) {
        E->tt = calloc(n, sizeof(tt_t));
        E->ttmask = n - 1;
    }
    return true;
}

/* Release the engine context; harmless if there is none. */
void chess_eng_free(void)
{
    if (!E)
        return;
    free(E->tt);
    free(E);
    E = NULL;
}

/* Set the position from a FEN string (first four fields: pieces, side to move,
 * castling rights, en passant square) and forget the game history and the
 * transposition table. Tolerant: unknown characters are skipped, and castling
 * rights are dropped when king or rook are not on their home squares. */
void chess_set_position(const char *fen)
{
    static const char pcs[] = " pnbrqk";     /* piece letter -> piece type */

    memset(E->board, 0, sizeof E->board);
    memset(E->cnt, 0, sizeof E->cnt);
    E->mg[0] = E->mg[1] = E->eg[0] = E->eg[1] = E->phase = 0;
    E->hash = 0;
    E->nu = 0;
    E->nms = 0;
    E->half = 0;
    E->castle = 0;
    E->ep = -1;
    E->side = WHITE;
    E->ksq[0] = E->ksq[1] = 0;

    /* field 1: pieces, rank 8 first */
    int f = 0, r = 7;
    for (; *fen && *fen != ' '; fen++) {
        if (*fen == '/') {
            f = 0;
            r--;
            continue;
        }
        if (*fen >= '1' && *fen <= '8') {
            f += *fen - '0';
            continue;
        }
        const char *p = strchr(pcs + 1, tolower((unsigned char)*fen));
        if (!p || f > 7 || r < 0)
            continue;
        int c = islower((unsigned char)*fen) ? BLACK : WHITE, t = (int)(p - pcs);
        put(SQ(f, r), PC(c, t));
        if (t == KING)
            E->ksq[c] = SQ(f, r);
        f++;
    }

    /* field 2: side to move */
    while (*fen == ' ')
        fen++;
    if (*fen == 'b')
        E->side = BLACK;
    if (*fen)
        fen++;

    /* field 3: castling rights */
    while (*fen == ' ')
        fen++;
    for (; *fen && *fen != ' '; fen++) {
        if (*fen == 'K') E->castle |= CASTLE_WK;
        if (*fen == 'Q') E->castle |= CASTLE_WQ;
        if (*fen == 'k') E->castle |= CASTLE_BK;
        if (*fen == 'q') E->castle |= CASTLE_BQ;
    }
    const uint8_t *b = E->board;
    if (b[SQ_E1] != PC(WHITE, KING)) E->castle &= ~CASTLE_WHITE;
    if (b[SQ_H1] != PC(WHITE, ROOK)) E->castle &= ~CASTLE_WK;
    if (b[SQ_A1] != PC(WHITE, ROOK)) E->castle &= ~CASTLE_WQ;
    if (b[SQ_E8] != PC(BLACK, KING)) E->castle &= ~CASTLE_BLACK;
    if (b[SQ_H8] != PC(BLACK, ROOK)) E->castle &= ~CASTLE_BK;
    if (b[SQ_A8] != PC(BLACK, ROOK)) E->castle &= ~CASTLE_BQ;

    /* field 4: en passant square (always on rank 3 or 6) */
    while (*fen == ' ')
        fen++;
    if (fen[0] >= 'a' && fen[0] <= 'h' && (fen[1] == '3' || fen[1] == '6'))
        E->ep = SQ(fen[0] - 'a', fen[1] - '1');

    /* put() hashed the pieces; add the rest of the position */
    if (E->side)
        E->hash ^= E->zside;
    E->hash ^= E->zcastle[E->castle];
    if (E->ep >= 0)
        E->hash ^= E->zep[FL(E->ep)];
    if (E->tt)
        memset(E->tt, 0, (E->ttmask + 1) * sizeof(tt_t));
}
