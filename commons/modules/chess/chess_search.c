/* BlackDeck - chess engine: evaluation and search.
 *
 * chess_think() runs an iterative-deepening principal variation search from the
 * current game position: alpha-beta with a transposition table, null-move
 * pruning, late move reductions, killer and history move ordering, and a
 * quiescence search of captures at the leaves. While it runs it polls the
 * keyboard every 100 ms so the user can leave or open the menu, and stops when
 * the time limit of the level is reached. */
#include "modules/chess/chess_i.h"

/* Evaluation terms, in centipawns. */
#define PHASE_MAX        24      /* game phase with all the pieces on the board */
#define BISHOP_PAIR      30      /* bonus for owning both bishops */
#define MOPUP_PHASE      10      /* at or below this phase a winning side hunts the king */
#define MOPUP_MARGIN     350     /* ... if it is ahead by more than this */
#define TEMPO            8       /* bonus for having the move */

/* Search parameters. */
#define POLL_NODES       2048    /* look at the clock once every this many nodes (power of two) */
#define POLL_KEYS_MS     100     /* poll the keyboard this often */
#define DELTA_MARGIN     200     /* quiescence: a capture must come this close to alpha */
#define NULL_MIN_DEPTH   3       /* null move: only from this depth on */
#define NULL_REDUCTION   3       /* ... searched this much shallower (the move itself included) */
#define LMR_MIN_DEPTH    3       /* late move reductions: from this depth on */
#define LMR_MIN_MOVES    4       /* ... after this many moves have been searched in full */
#define LMR_DEEP_MOVES   12      /* reduce by two plies after this many moves */
#define LMR_DEEP_DEPTH   6       /* ... when at least this deep */
#define HIST_MAX         8000    /* history counters are halved when one passes this */

/* Move ordering scores: hash move, captures (most valuable victim first, least
 * valuable attacker first), queen promotions, the two killers, then history. */
#define ORD_HASH         30000
#define ORD_CAPTURE      10000
#define ORD_PROMO_QUEEN  9500
#define ORD_KILLER1      9000
#define ORD_KILLER2      8900
#define ORD_UNDERPROMO   100
#define ORD_VICTIM       16      /* weight of the captured piece's type over the attacker's */
#define ORD_Q_PROMO      64      /* quiescence: bonus for a queen promotion */

/* Static evaluation of the position from the side to move's point of view:
 * material and piece-square tables interpolated between middlegame and endgame
 * by the game phase, the bishop pair, and a "mop-up" term that pushes the losing
 * king to the edge and the winning king towards it. */
static int eval(void)
{
    int ph = MIN(E->phase, PHASE_MAX);
    int s = ((E->mg[0] - E->mg[1]) * ph + (E->eg[0] - E->eg[1]) * (PHASE_MAX - ph)) / PHASE_MAX;
    if (E->cnt[0][BISHOP] >= 2)
        s += BISHOP_PAIR;
    if (E->cnt[1][BISHOP] >= 2)
        s -= BISHOP_PAIR;
    if (ph <= MOPUP_PHASE && (s > MOPUP_MARGIN || s < -MOPUP_MARGIN)) {
        /* winning endgame: drive the king to the edge */
        int w = s > 0 ? 0 : 1;               /* the winning colour */
        int lk = E->ksq[w ^ 1], wk = E->ksq[w];
        int fd = FL(lk) * 2 - 7, rd = RK(lk) * 2 - 7;
        int cd = (abs(fd) + abs(rd)) / 2;                       /* 1..7 from the centre */
        int kd = abs(FL(lk) - FL(wk)) + abs(RK(lk) - RK(wk));   /* 1..14 */
        int bonus = cd * 10 + (14 - kd) * 4;
        s += w ? -bonus : bonus;
    }
    return (E->side ? -s : s) + TEMPO;
}

/* Called every POLL_NODES nodes: keeps the system alive, lets the user interrupt
 * the search and enforces the time limit. Sets E->abort when the search must stop. */
static void search_poll(void)
{
    uint32_t now = hal_ms();
    if (now - E->tpoll >= POLL_KEYS_MS) {    /* keep the system alive */
        E->tpoll = now;
        in_activity();
        int k = in_get(0);
        if (IS_BACK(k))
            E->abort = AB_LEAVE;
        else if (k == 'm' || k == CHORD('m'))
            E->abort = AB_MENU;
    }
    if (!E->abort && E->tlimit && now - E->t0 >= E->tlimit)
        E->abort = AB_TIME;
}

/* Count a node; returns non-zero when the search has to unwind. */
static inline int tick(void)
{
    if ((++E->nodes & (POLL_NODES - 1)) == 0)
        search_poll();
    return E->abort;
}

/* Selection sort step: move the best scored entry of ms[i..end) to position i
 * and return its move. */
static move_t pick(int i, int end)
{
    sm_t *ms = E->ms;
    int b = i;
    for (int j = i + 1; j < end; j++) {
        if (ms[j].s > ms[b].s)
            b = j;
    }
    sm_t t = ms[i];
    ms[i] = ms[b];
    ms[b] = t;
    return ms[i].m;
}

/* Is m (not yet played) a capture or a promotion? */
int chess_is_tactical(move_t m)
{
    int from = MFROM(m), to = MTO(m);
    if (E->board[to])
        return 1;
    return PT(E->board[from]) == PAWN && (to == E->ep || RK(to) == 0 || RK(to) == 7);
}

/* Quiescence search: only captures and queen promotions, until the position is
 * quiet enough for the static evaluation to be trusted. */
static int qsearch(int alpha, int beta, int ply)
{
    if (tick())
        return 0;
    int st = eval();                         /* "stand pat": the side to move may decline to capture */
    if (st >= beta || ply >= MAXPLY - 1 || E->nms > MSTACK - MSTACK_MARGIN)
        return st;
    if (st > alpha)
        alpha = st;

    int base = E->nms;
    chess_gen(1);
    int end = E->nms;
    for (int i = base; i < end; i++) {
        move_t m = E->ms[i].m;
        int v = PT(E->board[MTO(m)]), a = PT(E->board[MFROM(m)]);
        E->ms[i].s = (int16_t)(v * ORD_VICTIM - a +
                               (a == PAWN && MPROMO_BITS(m) == PROMO_QUEEN ? ORD_Q_PROMO : 0));
    }
    for (int i = base; i < end; i++) {
        move_t m = pick(i, end);
        int a = PT(E->board[MFROM(m)]);
        int promo = a == PAWN && (RK(MTO(m)) == 0 || RK(MTO(m)) == 7);
        if (promo && MPROMO_BITS(m) != PROMO_QUEEN)
            continue;                        /* queen promotions only */
        if (!promo && st + chess_pval[PT(E->board[MTO(m)])] + DELTA_MARGIN < alpha)
            continue;                        /* hopeless */
        chess_make(m);
        if (chess_illegal()) {
            chess_unmake();
            continue;
        }
        int v = -qsearch(-beta, -alpha, ply + 1);
        chess_unmake();
        if (E->abort)
            break;
        if (v > alpha) {
            alpha = v;
            if (v >= beta)
                break;
        }
    }
    E->nms = base;
    return alpha;
}

/* Alpha-beta search of the current position.
 *   depth        remaining depth in plies
 *   alpha, beta  search window; beta - alpha > 1 marks a principal variation node
 *   ply          distance from the root (for mate scores and the killer table)
 *   nullok       a null move may be tried here (not right after another one)
 * Returns the score for the side to move; the value is meaningless (0) when
 * E->abort is set. */
static int search(int depth, int alpha, int beta, int ply, int nullok)
{
    if (tick())
        return 0;
    if (E->half >= DRAW50_PLIES || chess_repetitions(1) || chess_insufficient())
        return 0;
    int incheck = chess_in_check();
    if (incheck)
        depth++;                             /* check extension */
    if (depth <= 0)
        return qsearch(alpha, beta, ply);
    if (ply >= MAXPLY - 1 || E->nms > MSTACK - MSTACK_MARGIN)
        return eval();

    /* transposition table: take the stored move for ordering, and the stored
     * score if it was searched deep enough and its bound settles this window */
    move_t ttm = 0;
    tt_t *te = E->tt ? &E->tt[E->hash & E->ttmask] : NULL;
    int pv = beta - alpha > 1;
    if (te && te->flag && te->key == (uint32_t)(E->hash >> 32)) {
        ttm = te->m;
        if (te->depth >= depth && !pv) {
            int v = te->score;
            if (v > MATE_BOUND)              /* mate scores are stored relative to the node */
                v -= ply;
            else if (v < -MATE_BOUND)
                v += ply;
            if (te->flag == TT_EXACT || (te->flag == TT_LOWER && v >= beta) ||
                (te->flag == TT_UPPER && v <= alpha))
                return v;
        }
    }

    /* null move: if passing still beats beta, the position is good enough to cut.
     * Not in check, not in pawn endings (zugzwang), not twice in a row. */
    int c = E->side;
    if (nullok && !incheck && !pv && depth >= NULL_MIN_DEPTH &&
        E->cnt[c][KNIGHT] + E->cnt[c][BISHOP] + E->cnt[c][ROOK] + E->cnt[c][QUEEN] > 0 && eval() >= beta) {
        chess_make_null();
        int v = -search(depth - NULL_REDUCTION, -beta, -beta + 1, ply + 1, 0);
        chess_unmake_null();
        if (E->abort)
            return 0;
        if (v >= beta)
            return beta;
    }

    /* generate and score the moves */
    int base = E->nms;
    chess_gen(0);
    int end = E->nms;
    for (int i = base; i < end; i++) {
        move_t m = E->ms[i].m;
        int from = MFROM(m), to = MTO(m), a = E->board[from], v = PT(E->board[to]), s;
        if (m == ttm)
            s = ORD_HASH;
        else if (v || (PT(a) == PAWN && to == E->ep))
            s = ORD_CAPTURE + (v ? v : PAWN) * ORD_VICTIM - PT(a);
        else if (PT(a) == PAWN && (RK(to) == 0 || RK(to) == 7))
            s = MPROMO_BITS(m) == PROMO_QUEEN ? ORD_PROMO_QUEEN : ORD_UNDERPROMO;
        else if (m == E->killer[ply][0])
            s = ORD_KILLER1;
        else if (m == E->killer[ply][1])
            s = ORD_KILLER2;
        else
            s = E->hist[a][to];
        E->ms[i].s = (int16_t)s;
    }

    int best = -INF, legal = 0, flag = TT_UPPER;
    move_t bm = 0;
    for (int i = base; i < end; i++) {
        move_t m = pick(i, end);
        int quiet = !chess_is_tactical(m), v;
        chess_make(m);
        if (chess_illegal()) {
            chess_unmake();
            continue;
        }
        legal++;
        if (legal == 1) {
            v = -search(depth - 1, -beta, -alpha, ply + 1, 1);
        } else {
            /* later moves: zero-width window, quiet late ones at reduced depth;
             * re-search in full whenever the cheaper search beats alpha */
            int r = 0;
            if (depth >= LMR_MIN_DEPTH && legal > LMR_MIN_MOVES && quiet && !incheck)
                r = legal > LMR_DEEP_MOVES && depth >= LMR_DEEP_DEPTH ? 2 : 1;
            v = -search(depth - 1 - r, -alpha - 1, -alpha, ply + 1, 1);
            if (r && v > alpha && !E->abort)
                v = -search(depth - 1, -alpha - 1, -alpha, ply + 1, 1);
            if (v > alpha && v < beta && !E->abort)
                v = -search(depth - 1, -beta, -alpha, ply + 1, 1);
        }
        chess_unmake();
        if (E->abort) {
            E->nms = base;
            return 0;
        }
        if (v > best) {
            best = v;
            bm = m;
            if (v > alpha) {
                alpha = v;
                flag = TT_EXACT;
                if (v >= beta) {             /* cutoff: remember a quiet move that caused it */
                    flag = TT_LOWER;
                    if (quiet) {
                        if (E->killer[ply][0] != m) {
                            E->killer[ply][1] = E->killer[ply][0];
                            E->killer[ply][0] = m;
                        }
                        int16_t *h = &E->hist[E->board[MFROM(m)]][MTO(m)];
                        *h = (int16_t)(*h + depth * depth);
                        if (*h > HIST_MAX) {
                            for (int a = 0; a < 16; a++)
                                for (int b = 0; b < 128; b++)
                                    E->hist[a][b] /= 2;
                        }
                    }
                    break;
                }
            }
        }
    }
    E->nms = base;
    if (!legal)
        return incheck ? -MATE + ply : 0;    /* checkmate or stalemate */

    if (te) {
        int v = best;
        if (v > MATE_BOUND)
            v += ply;
        else if (v < -MATE_BOUND)
            v -= ply;
        te->key = (uint32_t)(E->hash >> 32);
        te->m = bm;
        te->score = (int16_t)v;
        te->depth = (int8_t)MIN(depth, 127);
        te->flag = (uint8_t)flag;
    }
    return best;
}

/* Iterative deepening from the current game position (E->legal must be fresh).
 *   maxd      deepest iteration
 *   ms        time limit in ms, 0: none. No new iteration is started once half
 *             of it is used up.
 *   noise     > 0: add up to `noise` centipawns of randomness to every root move
 *             (weak levels)
 *   progress  called after each completed iteration, may be NULL
 * Returns the best move found so far, even if aborted (see E->abort); 0 if there
 * is no legal move. E->depth and E->score describe the result. */
move_t chess_think(int maxd, uint32_t ms, int noise, void (*progress)(void))
{
    sm_t *r = E->root;
    int n = E->nlegal;
    if (n <= 0)
        return 0;
    for (int i = 0; i < n; i++) {
        r[i].m = E->legal[i];
        r[i].s = 0;
    }
    E->nodes = 0;
    E->abort = AB_NONE;
    E->depth = 0;
    E->score = 0;
    E->nms = 0;
    E->t0 = E->tpoll = hal_ms();
    E->tlimit = ms;
    memset(E->killer, 0, sizeof E->killer);
    memset(E->hist, 0, sizeof E->hist);
    move_t best = r[0].m;
    if (n == 1)
        return best;                         /* forced move: nothing to think about */

    for (int d = 1; d <= maxd; d++) {
        int alpha = -INF, bi = -1;           /* best score and its index in r[] */
        for (int i = 0; i < n; i++) {
            int v;
            chess_make(r[i].m);
            if (noise) {                     /* every move needs an exact score to add noise to */
                v = -search(d - 1, -INF, INF, 1, 1);
                if (!IS_MATE(v))
                    v += (int)(bd_rand() % (uint32_t)noise);
            } else if (i == 0) {
                v = -search(d - 1, -INF, INF, 1, 1);
            } else {
                v = -search(d - 1, -alpha - 1, -alpha, 1, 1);
                if (v > alpha && !E->abort)
                    v = -search(d - 1, -INF, -alpha, 1, 1);
            }
            chess_unmake();
            if (E->abort)
                break;
            if (v > alpha) {
                alpha = v;
                bi = i;
            }
        }
        if (bi >= 0) {                       /* move the best root move to the front */
            sm_t t = r[bi];
            memmove(r + 1, r, (size_t)bi * sizeof *r);
            r[0] = t;
            best = t.m;
            E->score = alpha;
        }
        if (E->abort)
            break;
        E->depth = d;
        if (progress)
            progress();
        if (IS_MATE(alpha))
            break;
        if (ms && hal_ms() - E->t0 > ms / 2)
            break;
    }
    E->nms = 0;
    return best;
}
