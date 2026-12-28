/* BlackDeck chess engine self-test, run on a PC.
 *
 * Build from the repository root (engine files only, no user interface):
 *
 *   gcc -O2 -I. -Icommons -Iflavours/tdeck -o selftest tools/chess/selftest.c commons/modules/chess/chess_board.c \
 *       commons/modules/chess/chess_movegen.c commons/modules/chess/chess_search.c \
 *       commons/modules/chess/chess_game.c commons/modules/chess/chess_notation.c
 *
 * Checks move generation against known perft counts, finds a few mates in two,
 * exercises the typed-move parser, measures the search speed and plays several
 * complete games against itself, verifying the incremental state after every
 * move. Prints "ALL OK" and exits with 0 if everything passed. */
#include <stdio.h>
#include <stdint.h>
#include <time.h>
#include "modules/chess/chess_i.h"

#define KIWIPETE "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq -"

/* ---- the few system functions the engine needs ---- */

/* Real monotonic clock in ms. */
uint32_t hal_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000);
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

/* xorshift32 with a fixed seed, so the self-play games are always the same. */
uint32_t bd_rand(void)
{
    static uint32_t s = 2463534242u;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

/* Number of legal move sequences of length d from the current position. */
static uint64_t perft(int d)
{
    if (!d)
        return 1;
    int base = E->nms;
    uint64_t n = 0;
    chess_gen(0);
    int end = E->nms;
    for (int i = base; i < end; i++) {
        chess_make(E->ms[i].m);
        if (!chess_illegal())
            n += d == 1 ? 1 : perft(d - 1);
        chess_unmake();
    }
    E->nms = base;
    return n;
}

/* Does the incrementally updated state (hash, evaluation sums, phase, piece
 * counts, king squares) equal what a scan of the board gives? Returns 1 if so. */
static int verify(void)
{
    uint64_t h = 0;
    int mg[2] = { 0, 0 }, eg[2] = { 0, 0 }, ph = 0, cnt[2][7] = { { 0 } }, ok = 1;

    for (int sq = 0; sq < BOARD_END; sq++) {
        int pc = E->board[sq];
        if (OFF(sq) || !pc)
            continue;
        int c = PCOL(pc), t = PT(pc), i = c ? RK(sq) * 8 + FL(sq) : (7 - RK(sq)) * 8 + FL(sq);
        if (t < PAWN || t > KING) {
            printf("bad piece %d at %02x\n", pc, sq);
            return 0;
        }
        h ^= E->zob[pc][S64(sq)];
        mg[c] += chess_pval[t] + chess_pst[t - 1][i];
        eg[c] += chess_pval[t] + chess_pst[t == PAWN ? 6 : t == KING ? 7 : t - 1][i];
        ph += chess_pphase[t];
        cnt[c][t]++;
        if (t == KING && E->ksq[c] != sq)
            ok = 0;
        if (t == PAWN && (RK(sq) == 0 || RK(sq) == 7))
            ok = 0;
    }
    if (E->side)
        h ^= E->zside;
    h ^= E->zcastle[E->castle];
    if (E->ep >= 0)
        h ^= E->zep[FL(E->ep)];
    if (h != E->hash || ph != E->phase)
        ok = 0;
    for (int c = 0; c < 2; c++) {
        if (mg[c] != E->mg[c] || eg[c] != E->eg[c] || cnt[c][KING] != 1)
            ok = 0;
        for (int t = 1; t < 7; t++) {
            if (cnt[c][t] != E->cnt[c][t])
                ok = 0;
        }
    }
    if (chess_illegal())                     /* side not to move must not be in check */
        ok = 0;
    return ok;
}

/* Perft positions: name, FEN, depth and the known node count. */
static const struct {
    const char *name, *fen;
    int d;
    uint64_t want;
} perft_cases[] = {
    { "startpos", chess_start_fen, 4, 197281 },
    { "startpos", chess_start_fen, 5, 4865609 },
    { "kiwipete", KIWIPETE, 3, 97862 },
    { "kiwipete", KIWIPETE, 4, 4085603 },
    { "pos3", "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - -", 5, 674624 },
    { "pos4", "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", 4, 422333 },
    { "pos5", "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", 4, 2103487 },
};

/* Move generation: perft counts, and the incremental state afterwards. Returns the failures. */
static int test_perft(void)
{
    int fail = 0;
    for (int i = 0; i < ARRAY_N(perft_cases); i++) {
        chess_set_position(perft_cases[i].fen);
        uint32_t t = hal_ms();
        uint64_t n = perft(perft_cases[i].d);
        t = hal_ms() - t;
        printf("perft %-8s d%d = %llu %s (%u ms)\n", perft_cases[i].name, perft_cases[i].d,
               (unsigned long long)n, n == perft_cases[i].want ? "ok" : "MISMATCH", t);
        if (n != perft_cases[i].want || !verify())
            fail++;
    }
    return fail;
}

/* Search: three mates in two must be found with the right score. Returns the failures. */
static int test_mates(void)
{
    static const struct { const char *fen, *best; } m2[] = {
        { "kbK5/pp6/1P6/8/8/8/8/R7 w - -", "a1a6" },
        { "r2qkb1r/pp2nppp/3p4/2pNN1B1/2BnP3/3P4/PPP2PPP/R2QK2R w KQkq - 1 0", "d5f6" },
        { "r1bq2r1/b4pk1/p1pp1p2/1p2pP2/1P2P1PB/3P4/1PPQ2P1/R3K2R w KQ - 0 1", "d2h6" },
    };
    int fail = 0;
    char buf[8];
    for (int i = 0; i < ARRAY_N(m2); i++) {
        chess_set_position(m2[i].fen);
        chess_game_refresh();
        move_t m = chess_think(8, 0, 0, NULL);
        chess_coord(m, buf);
        int ok = !strcmp(buf, m2[i].best) && E->score == MATE - 3;
        printf("mate-in-2 #%d: %s score %d depth %d nodes %u %s\n", i + 1, buf, E->score, E->depth, E->nodes,
               ok ? "ok" : "FAIL");
        if (!ok)
            fail++;
    }
    return fail;
}

/* Typed moves: standard notation and coordinates. Returns the failures. */
static int test_typed(void)
{
    /* typed text, the move it must mean (coordinates), how many moves it spells in
     * full (n) and whether longer texts could still follow (more) */
    static const char D5[] = "rnbqkbnr/ppp1pppp/8/3p4/4P3/8/PPPP1PPP/RNBQKBNR w KQkq -";
    static const char E5[] = "rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq -";
    static const char BXC3[] = "4k3/8/8/8/8/2n5/1P1B4/4K3 w - -";
    static const char PROMO[] = "8/P7/8/8/8/8/8/k6K w - -";
    static const char KNIGHTS[] = "4k3/8/8/8/8/8/8/1N2KN2 w - -";
    static const char KNIGHTS2[] = "4k3/8/8/8/3N4/8/8/1N2K3 w - -";
    static const struct { const char *fen, *typed, *want; int n, more; } st[] = {
        { chess_start_fen, "e4", "e2e4", 1, 0 },
        { chess_start_fen, "Nf3", "g1f3", 1, 0 },
        { chess_start_fen, "nf3", "g1f3", 1, 0 },
        { chess_start_fen, "e2e4", "e2e4", 1, 0 },
        { chess_start_fen, "e2", "", 0, 1 },
        { chess_start_fen, "N", "", 0, 1 },
        { chess_start_fen, "Ng1f3", "g1f3", 1, 0 },
        { chess_start_fen, "e5", "", 0, 0 },
        { chess_start_fen, "Ke2", "", 0, 0 },
        { D5, "exd5", "e4d5", 1, 0 },
        { D5, "ed5", "e4d5", 1, 0 },
        { D5, "e4d5", "e4d5", 1, 0 },
        { D5, "Bb5+", "f1b5", 1, 0 },
        { BXC3, "bxc3", "b2c3", 1, 0 },
        { BXC3, "Bxc3", "d2c3", 1, 0 },
        /* no b-pawn: a small b can only be the bishop */
        { "4k3/8/8/8/8/2n5/3B4/4K3 w - -", "bxc3", "d2c3", 1, 0 },
        { KIWIPETE, "O-O", "e1g1", 1, 1 },
        { KIWIPETE, "0-0-0", "e1c1", 1, 0 },
        { KIWIPETE, "ooo", "e1c1", 1, 0 },
        { PROMO, "a8=Q", "a7a8q", 1, 0 },
        { PROMO, "a8N", "a7a8n", 1, 0 },
        { PROMO, "a7a8r", "a7a8r", 1, 0 },
        { PROMO, "a8", "a7a8q", 0, 0 },
        { KNIGHTS, "Nbd2", "b1d2", 1, 0 },
        { KNIGHTS, "Nfd2", "f1d2", 1, 0 },
        { KNIGHTS, "Nd2", "", 2, 0 },
        { KNIGHTS, "Nb1d2", "b1d2", 1, 0 },
        { KNIGHTS2, "N1c3", "b1c3", 1, 0 },
        { KNIGHTS2, "N4b3", "d4b3", 1, 0 },
        { E5, "Qh5", "d1h5", 1, 0 },
        { E5, "qh5", "d1h5", 1, 0 },
    };
    int fail = 0;
    for (int i = 0; i < ARRAY_N(st); i++) {
        move_t m, promo;
        bool more;
        char got[8] = "";
        chess_set_position(st[i].fen);
        chess_game_refresh();
        int n = chess_san_lookup(st[i].typed, &m, &more, &promo);
        if (n == 1)
            chess_coord(m, got);
        else if (promo)
            chess_coord(promo, got);
        int ok = n == st[i].n && (int)more == st[i].more && (n == 2 || !strcmp(got, st[i].want));
        if (!ok) {
            printf("typed \"%s\": n=%d more=%d got %s, want n=%d more=%d %s  FAIL\n", st[i].typed, n, more,
                   got, st[i].n, st[i].more, st[i].want);
            fail++;
        }
    }
    printf("typed moves: %d cases checked\n", ARRAY_N(st));

    /* every legal move of a busy position can be typed back in its own standard notation */
    chess_set_position(KIWIPETE);
    chess_game_refresh();
    for (int i = 0; i < E->nlegal; i++) {
        char sn[12];
        move_t m, promo;
        bool more;
        chess_san_of(E->legal[i], sn);
        if (chess_san_lookup(sn, &m, &more, &promo) != 1 || m != E->legal[i]) {
            printf("round trip %s FAIL\n", sn);
            fail++;
        }
    }
    return fail;
}

/* Speed: two seconds of search from a position, reported in thousands of nodes per second. */
static void bench(const char *name, const char *fen)
{
    chess_set_position(fen);
    chess_game_refresh();
    chess_think(30, 2000, 0, NULL);
    uint32_t el = MAX(1, hal_ms() - E->t0);
    printf("%s: depth %d, %u nodes in %u ms, %u knps\n", name, E->depth, E->nodes, el, E->nodes / el);
}

/* Self-play: several complete games (shallow, some with root noise), state
 * verified after every move, then everything taken back. Returns the failures. */
static int test_selfplay(void)
{
    static const char *const st[] = { "?", "mate", "stalemate", "50-move", "repetition", "material",
                                      "length" };   /* by ST_* */
    int fail = 0;
    for (int g = 0; g < 6; g++) {
        chess_game_new();
        uint64_t h0 = E->hash;
        while (E->state == ST_PLAY) {
            move_t m = chess_think(g < 3 ? 2 : 4, 0, g % 3 == 2 ? 0 : 60, NULL);
            if (!m || chess_find_move(MFROM(m), MTO(m), chess_is_promo(m) ? MPROMO(m) : 0) != m) {
                printf("game %d: illegal move at ply %d\n", g, E->nu);
                fail++;
                break;
            }
            chess_game_play(m);
            if (!verify()) {
                printf("game %d: bad state at ply %d\n", g, E->nu);
                fail++;
                break;
            }
        }
        int plies = E->nu;
        printf("self-play %d: %d plies, %s, last %s\n", g, plies, st[E->state],
               plies ? E->san[plies - 1] : "-");
        while (E->nu)
            chess_game_undo();
        if (E->hash != h0 || !verify() || E->nlegal != 20) {
            printf("game %d: undo mismatch\n", g);
            fail++;
        }
    }
    return fail;
}

int main(void)
{
    int fail = 0;
    if (!chess_eng_alloc()) {
        puts("alloc failed");
        return 1;
    }
    printf("context %u bytes, tt %u entries x %u\n", (unsigned)sizeof *E, E->tt ? E->ttmask + 1 : 0,
           (unsigned)sizeof(tt_t));
    fail += test_perft();
    fail += test_mates();
    fail += test_typed();
    bench("startpos", chess_start_fen);
    bench("kiwipete", KIWIPETE);
    fail += test_selfplay();
    chess_eng_free();
    printf(fail ? "FAILED (%d)\n" : "ALL OK\n", fail);
    return fail != 0;
}
