/* BlackDeck - chess: internal declarations shared by the files of the CHESS app.
 *
 * The module is split in two layers:
 *
 *   engine (no drawing, usable on a PC: see tools/chess/)
 *     chess_board.c     context allocation, piece placement, make/unmake, FEN setup
 *     chess_movegen.c   attack test, pseudo-legal move generation, draw detection
 *     chess_search.c    evaluation, quiescence + alpha-beta search, iterative deepening
 *     chess_game.c      game state on top of the engine: legal list, result, levels
 *     chess_notation.c  move <-> text: coordinates, standard algebraic, typed input
 *
 *   user interface
 *     chess.c           app_chess(): main loop, move entry, menus
 *     chess_play.c      game actions: play a move, CPU turn, hint, undo, new game
 *     chess_draw.c      board, pieces and side panel
 *     chess_sprites.c   piece bitmaps
 *     chess_save.c      saved game file
 *
 * Engine in short: 0x88 board, pseudo-legal generation + legality by make/unmake,
 * iterative-deepening PVS with null move, LMR, quiescence, killers/history and an
 * optional transposition table. Everything bigger than a few hundred bytes lives in
 * one malloc'ed context (PSRAM on the device); recursion frames stay tiny because
 * moves go on a shared stack. */
#ifndef CHESS_I_H
#define CHESS_I_H

#include <ctype.h>
#include "core/bd.h"
#include "hal/hal.h"

/* ============================================================== pieces */

/* Piece types. A piece on the board is colour << 3 | type, 0 = empty square. */
enum { EMPTY, PAWN, KNIGHT, BISHOP, ROOK, QUEEN, KING };
enum { WHITE, BLACK };
#define PC(c, t)  (((c) << 3) | (t))     /* piece of colour c and type t */
#define PT(p)     ((p) & 7)              /* type of a piece */
#define PCOL(p)   ((p) >> 3)             /* colour of a piece */

/* ============================================================= squares */

/* 0x88 board: square = rank * 16 + file, so a1 = 0x00, h1 = 0x07, a8 = 0x70.
 * Any index with bit 0x08 or 0x80 set is off the board, which makes the
 * "did this step leave the board?" test a single AND. */
#define OFF(s)    ((s) & 0x88)           /* non-zero: s is not a square */
#define SQ(f, r)  ((r) * 16 + (f))       /* square from file 0-7 and rank 0-7 */
#define FL(s)     ((s) & 7)              /* file 0-7 (a-h) */
#define RK(s)     ((s) >> 4)             /* rank 0-7 (1-8) */
#define S64(s)    (RK(s) * 8 + FL(s))    /* dense index 0-63, a1 first */
#define BOARD_END 120                    /* one past h8 (0x77), for board scans */

/* Home squares of kings and rooks, for castling. */
enum {
    SQ_A1 = 0x00, SQ_E1 = 0x04, SQ_H1 = 0x07,
    SQ_A8 = 0x70, SQ_E8 = 0x74, SQ_H8 = 0x77
};

/* Castling rights, one bit each (eng_t.castle). */
enum {
    CASTLE_WK = 1,                       /* white, king side */
    CASTLE_WQ = 2,                       /* white, queen side */
    CASTLE_BK = 4,                       /* black, king side */
    CASTLE_BQ = 8,                       /* black, queen side */
    CASTLE_WHITE = CASTLE_WK | CASTLE_WQ,
    CASTLE_BLACK = CASTLE_BK | CASTLE_BQ,
    CASTLE_ALL = CASTLE_WHITE | CASTLE_BLACK
};

/* =============================================================== moves */

/* move: from(7) | to(7) << 7 | promo(2) << 14, promo = piece - KNIGHT (0 if none).
 * The promotion bits only mean something when a pawn reaches the last rank.
 * 0 is never a real move (a1a1) and stands for "no move". */
typedef uint16_t move_t;
#define MV(f, t, p) ((move_t)((f) | ((t) << 7) | ((p) << 14)))
#define MFROM(m)    ((m) & 127)
#define MTO(m)      (((m) >> 7) & 127)
#define MPROMO(m)   (KNIGHT + ((m) >> 14))   /* piece type promoted to */
#define MPROMO_BITS(m) ((m) >> 14)           /* raw promotion field, 0-3 = N B R Q */
#define PROMO_QUEEN 3                        /* value of the promotion field for a queen */

/* ============================================================== limits */

#define MAXGAME 1000                 /* plies; longer games are called a draw */
#define MAXPLY  48                   /* deepest search line */
#define MAXUNDO (MAXGAME + MAXPLY + 8)
#define MSTACK  6144                 /* entries of the shared move stack */
#define MSTACK_MARGIN 256            /* the search stops going deeper this close to the top */
#ifndef TT_ENTRIES
#define TT_ENTRIES 131072            /* 12 bytes each; halves until the allocation fits */
#endif
#define TT_MIN_ENTRIES 4096          /* below this the engine runs without a table */

/* Scores are centipawns from the side to move's point of view. */
#define MATE    30000                /* mate in n plies scores MATE - n */
#define INF     32000                /* wider than any score */
#define MATE_BOUND (MATE - 200)      /* beyond this a score is a forced mate */
#define IS_MATE(v) ((v) > MATE_BOUND || (v) < -MATE_BOUND)
#define DRAW50_PLIES 100             /* fifty-move rule, in half moves */

/* =============================================================== types */

/* A move with its ordering score, as stored on the move stack. */
typedef struct {
    move_t  m;
    int16_t s;
} sm_t;

/* What chess_make() needs to take a move back. */
typedef struct {
    uint64_t hash;                   /* position hash before the move */
    move_t   m;                      /* the move (0 for a null move) */
    uint8_t  cap;                    /* piece captured on the target square, or 0 */
    uint8_t  castle;                 /* castling rights before the move */
    uint8_t  half;                   /* fifty-move counter before the move */
    uint8_t  promo;                  /* 1: the move was a promotion */
    int8_t   ep;                     /* en passant square before the move, or -1 */
} undo_t;

/* Transposition table entry. */
typedef struct {
    uint32_t key;                    /* upper half of the position hash */
    move_t   m;                      /* best move found there */
    int16_t  score;                  /* mate scores are stored relative to the node */
    int8_t   depth;                  /* remaining depth the score was searched to */
    uint8_t  flag;                   /* TT_* : kind of bound, TT_NONE = empty slot */
} tt_t;
enum { TT_NONE, TT_EXACT, TT_LOWER, TT_UPPER };

/* Why a search stopped early (eng_t.abort). */
enum {
    AB_NONE,                         /* it ran to the end */
    AB_TIME,                         /* time limit reached */
    AB_LEAVE,                        /* the user pressed back: leave the app */
    AB_MENU                          /* the user asked for the menu */
};

/* Game result (eng_t.state). */
enum {
    ST_PLAY,                         /* game in progress */
    ST_MATE,                         /* side to move is checkmated */
    ST_STALE,                        /* stalemate */
    ST_DRAW50,                       /* fifty-move rule */
    ST_DRAWREP,                      /* threefold repetition */
    ST_DRAWMAT,                      /* insufficient material */
    ST_DRAWLEN                       /* MAXGAME plies played */
};

/* The whole engine + game context. */
typedef struct {
    /* position */
    uint8_t  board[128];             /* 0x88 board of pieces */
    int      side;                   /* side to move */
    int      castle;                 /* CASTLE_* bits still available */
    int      ep;                     /* en passant target square, or -1 */
    int      half;                   /* half moves since a capture or pawn move */
    int      nu;                     /* entries in undo[] = plies played + searched */
    int      ksq[2];                 /* king square per colour */
    uint64_t hash;                   /* Zobrist hash of the position */
    /* incremental evaluation, kept up to date by every piece placed or removed */
    int      mg[2], eg[2];           /* material + piece-square sum per colour: middlegame, endgame */
    int      phase;                  /* game phase: 24 with all pieces, 0 with none */
    uint8_t  cnt[2][7];              /* piece count per colour and type */
    /* Zobrist keys: piece on square, side to move, castling rights, en passant file */
    uint64_t zob[16][64], zside, zcastle[16], zep[8];
    undo_t   undo[MAXUNDO];          /* game moves first, then the search line */
    sm_t     ms[MSTACK];             /* shared move stack */
    int      nms;                    /* entries in use on the move stack */
    int16_t  hist[16][128];          /* history heuristic: [piece][target square] */
    move_t   killer[MAXPLY][2];      /* two killer moves per ply */
    sm_t     root[256];              /* root moves, best first */
    /* search control */
    uint32_t nodes;                  /* nodes visited by the current search */
    uint32_t t0;                     /* hal_ms() when the search started */
    uint32_t tpoll;                  /* hal_ms() of the last keyboard poll */
    uint32_t tlimit;                 /* time limit in ms, 0 = none */
    int      abort;                  /* AB_* */
    int      depth;                  /* last depth completed */
    int      score;                  /* score of the best move so far */
    tt_t    *tt;                     /* transposition table, NULL if it did not fit */
    uint32_t ttmask;                 /* table size - 1 (a power of two) */
    /* game */
    move_t   legal[256];             /* legal moves in the current game position */
    int      nlegal;                 /* how many */
    int      incheck;                /* side to move is in check */
    int      state;                  /* ST_* */
    char     san[MAXGAME][8];        /* notation of every move played, for the move list */
} eng_t;

/* The one engine context, NULL while the app is not running. Every engine function
 * works on it; `E` is the short name used throughout the module. */
extern eng_t *chess_eng;
#define E chess_eng

/* One playing strength. */
typedef struct {
    uint8_t     depth;               /* depth cap */
    uint16_t    ms;                  /* time cap in ms (0 = none) */
    uint8_t     noise;               /* root noise in centipawns (0 = none) */
    const char *name;                /* menu label */
} level_t;
#define N_LEVELS 10

/* ====================================================== chess_board.c */

extern const char     chess_start_fen[];     /* the initial position */
extern const int16_t  chess_pval[7];         /* piece value in centipawns, by type */
extern const uint8_t  chess_pphase[7];       /* weight of a piece in the game phase, by type */
extern const int8_t   chess_pst[8][64];      /* piece-square tables, see chess_board.c */

bool chess_eng_alloc(void);
void chess_eng_free(void);
void chess_set_position(const char *fen);
void chess_make(move_t m);
void chess_unmake(void);
void chess_make_null(void);
void chess_unmake_null(void);

/* ==================================================== chess_movegen.c */

int  chess_attacked(int sq, int by);
void chess_gen(int caps);
int  chess_legal_moves(move_t *out);
int  chess_insufficient(void);
int  chess_repetitions(int stop_at);

/* Is the side to move in check? */
static inline int chess_in_check(void)
{
    return chess_attacked(E->ksq[E->side], E->side ^ 1);
}

/* After chess_make(): did the mover leave its own king en prise? */
static inline int chess_illegal(void)
{
    return chess_attacked(E->ksq[E->side ^ 1], E->side);
}

/* ===================================================== chess_search.c */

int    chess_is_tactical(move_t m);
move_t chess_think(int maxd, uint32_t ms, int noise, void (*progress)(void));

/* ======================================================= chess_game.c */

extern const level_t chess_levels[N_LEVELS];

void   chess_game_refresh(void);
void   chess_game_new(void);
int    chess_is_promo(move_t m);
move_t chess_find_move(int from, int to, int promo);
void   chess_game_play(move_t m);
void   chess_game_undo(void);

/* =================================================== chess_notation.c */

void chess_coord(move_t m, char *out);
void chess_san_of(move_t m, char *out);
int  chess_san_lookup(const char *typed, move_t *exact, bool *more, move_t *promo);

/* ====================================================== user interface */

#define SQP 24                               /* square size in pixels */
#define BOARD_PX (8 * SQP)

enum { MODE_WHITE, MODE_BLACK, MODE_TWO };   /* human plays white / black / both */

/* State of the screen and of the move being entered. */
typedef struct {
    int      mode;                   /* MODE_* */
    int      flip;                   /* board shown from black's side */
    int      cf, cr;                 /* cursor file / rank */
    int      sel;                    /* picked square, or -1 */
    char     typed[12];              /* move text typed so far */
    bool     want_promo;             /* only the promotion piece is missing */
    int      ntyped;                 /* characters in typed[] */
    char     msg[24];                /* status message shown for a while */
    uint32_t msg_until;              /* hal_ms() when it expires, 0 = no message */
    move_t   hint;                   /* hinted move to highlight, or 0 */
    int      thinking;               /* a search is running */
    int      bx, by;                 /* top left pixel of the board */
    int      pcol, pw;               /* side panel: first text column, width in columns */
    color_t  light, dark;            /* square colours */
    color_t  pl, pd;                 /* piece colours: light and dark */
    uint16_t sig[64];                /* what is on screen, per square */
} chess_ui_t;

extern chess_ui_t chess_ui;
#define U chess_ui

/* chess_sprites.c: 24x24 one-bit sprites per piece type (P N B R Q K), three layers each */
#define SPRITE_BYTES (SQP * SQP / 8)
extern const uint8_t chess_sprites[6][3][SPRITE_BYTES];

/* chess_draw.c */
void chess_setup_look(void);
void chess_draw_panel(void);
void chess_draw(bool full);

/* chess_play.c */
void chess_flash(const char *s);
bool chess_cpu_turn(void);
void chess_play(move_t m, bool cpu);
int  chess_cpu_move(void);
void chess_hint(void);
void chess_undo(void);
void chess_new_game(int mode);

/* chess_save.c */
void chess_save_game(void);
void chess_load_game(void);

#endif /* CHESS_I_H */
