/* BlackDeck - chess engine: the game being played.
 *
 * Sits between the user interface and the raw position: keeps the list of legal
 * moves, the check flag and the result (ST_*) up to date after every move,
 * records the notation of the moves played, and defines the playing levels. */
#include "modules/chess/chess_i.h"

/* Ten levels: depth cap, time cap in ms (0 = none), root noise in centipawns.
 * The Elo in the names is measured (tools/chess/match.py): the engine at the
 * T-Deck's estimated 70k nodes/s against Stockfish with UCI_Elo, 1 s per move. */
const level_t chess_levels[N_LEVELS] = {
    {  1,     0, 150, "1  ~1000 Elo" },
    {  2,     0,  80, "2  ~1350" },
    {  3,     0,  30, "3  ~1550" },
    {  4,   300,   0, "4  ~1700" },
    {  5,   700,   0, "5  ~1800" },
    {  6,  1500,   0, "6  ~1900" },
    {  8,  2500,   0, "7  ~2000" },
    { 10,  4000,   0, "8  ~2100" },
    { 30,  6000,   0, "9  ~2200  6 s" },
    { 30, 10000,   0, "10 ~2250 10 s" },
};

/* Recompute what depends on the position: legal moves, check, game result.
 * Call it after anything that changes the position outside the search. */
void chess_game_refresh(void)
{
    E->nlegal = chess_legal_moves(E->legal);
    E->incheck = chess_in_check();
    if (!E->nlegal)
        E->state = E->incheck ? ST_MATE : ST_STALE;
    else if (E->half >= DRAW50_PLIES)
        E->state = ST_DRAW50;
    else if (chess_repetitions(2) >= 2)      /* two earlier occurrences: threefold */
        E->state = ST_DRAWREP;
    else if (chess_insufficient())
        E->state = ST_DRAWMAT;
    else if (E->nu >= MAXGAME)
        E->state = ST_DRAWLEN;
    else
        E->state = ST_PLAY;
}

/* Start a new game from the initial position. */
void chess_game_new(void)
{
    chess_set_position(chess_start_fen);
    chess_game_refresh();
}

/* Is m (not yet played) a pawn move to the last rank? */
int chess_is_promo(move_t m)
{
    return PT(E->board[MFROM(m)]) == PAWN && (RK(MTO(m)) == 0 || RK(MTO(m)) == 7);
}

/* Legal move from -> to, or 0 if there is none.
 * promo = piece type wanted for a promotion (0: first match, i.e. queen). */
move_t chess_find_move(int from, int to, int promo)
{
    for (int i = 0; i < E->nlegal; i++) {
        move_t m = E->legal[i];
        if (MFROM(m) != from || MTO(m) != to)
            continue;
        if (!promo || !chess_is_promo(m) || MPROMO(m) == promo)
            return m;
    }
    return 0;
}

/* Play m in the game and record its notation (with "+" or "#" when it gives
 * check or mate). m must be legal and the game running. */
void chess_game_play(move_t m)
{
    char s[12];
    int idx = E->nu;
    if (idx >= MAXGAME)
        return;
    chess_san_of(m, s);
    chess_make(m);
    chess_game_refresh();
    if (E->incheck && strlen(s) < 7)
        strcat(s, E->nlegal ? "+" : "#");
    memcpy(E->san[idx], s, 8);
    E->san[idx][7] = 0;
}

/* Take back the last move of the game, if any. */
void chess_game_undo(void)
{
    if (E->nu > 0)
        chess_unmake();
    chess_game_refresh();
}
