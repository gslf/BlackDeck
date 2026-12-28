/* BlackDeck - chess: a complete game against a small alpha-beta engine.
 *
 * This file is the app itself: the main loop of app_chess(), the two ways of
 * entering a move (cursor + OK / touch, or typing it in notation) and the menu.
 * The engine, the game actions, the drawing code and the save file live in the
 * other chess_*.c files; chess_i.h has the overview.
 *
 * The engine can be tested on a PC: see tools/chess/selftest.c and tools/chess/uci.c. */
#include "modules/ui.h"
#include "modules/chess/chess_i.h"

chess_ui_t chess_ui;

/* Characters accepted when typing a move. */
#define MOVE_CHARS "abcdefgh12345678NBRQKnrqkOo0x+#=-"

/* Can the piece on sq move at all? */
static bool has_moves(int sq)
{
    for (int i = 0; i < E->nlegal; i++) {
        if (MFROM(E->legal[i]) == sq)
            return true;
    }
    return false;
}

/* Forget the move being entered: typed text, promotion prompt, picked square. */
static void typed_clear(void)
{
    U.ntyped = 0;
    U.want_promo = false;
    U.sel = -1;
}

/* ------------------------------------------------------------------ menus */

/* The app menu. Returns true if the user chose to leave the app. */
static bool menu(void)
{
    enum { M_NEW_WHITE, M_NEW_BLACK, M_NEW_TWO, M_UNDO, M_LEVEL, M_FLIP, M_HINT, M_QUIT };
    const char *lv[N_LEVELS];
    for (int i = 0; i < N_LEVELS; i++)
        lv[i] = chess_levels[i].name;
    char lvl[16];
    const char *items[] = { "New game: white", "New game: black", "New game: 2 players", "Undo",
                            lvl, "Flip board", "Hint", "Quit" };
    snprintf(lvl, sizeof lvl, "Level: %d", cfg.chess_level);
    int r = ui_menu("CHESS", items, ARRAY_N(items), 0);
    switch (r) {
    case M_NEW_WHITE:
    case M_NEW_BLACK:
    case M_NEW_TWO:
        chess_new_game(r);                         /* the first three entries are in MODE_* order */
        break;
    case M_UNDO:
        chess_undo();
        break;
    case M_LEVEL:
        r = ui_menu("LEVEL", lv, N_LEVELS, cfg.chess_level - 1);
        if (r >= 0 && r + 1 != cfg.chess_level) {
            cfg.chess_level = (uint8_t)(r + 1);
            cfg_save();
        }
        break;
    case M_FLIP:
        U.flip = !U.flip;
        break;
    case M_HINT:
        chess_hint();
        break;
    case M_QUIT:
        return true;
    }
    return false;
}

/* Ask which piece a pawn promotes to. Returns the piece type, or -1 if cancelled. */
static int ask_promo(void)
{
    static const char *const items[] = { "Queen", "Rook", "Bishop", "Knight" };
    static const uint8_t type[] = { QUEEN, ROOK, BISHOP, KNIGHT };
    int r = ui_menu("PROMOTE", items, 4, 0);
    return r < 0 ? -1 : type[r];
}

/* ------------------------------------------------------------ move entry */

/* OK (or a touch) on the cursor square: pick the piece there, or drop the
 * picked piece on it. */
static void on_ok(void)
{
    int sq = SQ(U.cf, U.cr);
    U.ntyped = 0;
    if (E->state != ST_PLAY) {
        chess_flash("game over");
        return;
    }
    if (U.sel >= 0 && sq != U.sel) {         /* a piece is picked: try to move it here */
        move_t m = chess_find_move(U.sel, sq, 0);
        if (m) {
            if (chess_is_promo(m)) {
                int p = ask_promo();
                if (p < 0)
                    return;
                m = chess_find_move(U.sel, sq, p);
            }
            if (m)
                chess_play(m, false);
            return;
        }
    }
    if (sq == U.sel) {                       /* same square again: put the piece back */
        U.sel = -1;
    } else if (has_moves(sq)) {
        U.sel = sq;
    } else {
        int pc = E->board[sq];
        if (U.sel >= 0)
            chess_flash("illegal");
        else if (pc && PCOL(pc) == E->side)
            chess_flash("no moves");
        U.sel = -1;
    }
}

/* Play a move entered as text and leave the cursor on its target square. */
static void typed_play(move_t m)
{
    U.cf = FL(MTO(m));
    U.cr = RK(MTO(m));
    typed_clear();
    chess_play(m, false);
}

/* Type-first move entry: coordinates (e2e4, e7e8q) or standard notation (e4, Nf3, exd5, Bxc6+, O-O, e8=Q).
 * The move is played as soon as the text can only mean one thing; enter settles the rest. */
static void on_char(int ch)
{
    move_t m, promo;
    bool more;
    if (E->state != ST_PLAY) {
        chess_flash("game over");
        return;
    }
    if (U.ntyped >= (int)sizeof U.typed - 1 || !strchr(MOVE_CHARS, ch)) {
        sys_beep(200, 20);
        return;
    }
    U.typed[U.ntyped++] = (char)ch;
    U.typed[U.ntyped] = 0;
    int n = chess_san_lookup(U.typed, &m, &more, &promo);
    U.want_promo = promo != 0;
    U.sel = -1;
    if (n == 1 && !more && !promo) {         /* unambiguous and nothing longer possible */
        typed_play(m);
        return;
    }
    if (!n && !more && !promo) {             /* a dead end */
        chess_flash("no such move");
        sys_beep(200, 40);
        typed_clear();
        return;
    }
    if (U.ntyped == 2 && U.typed[0] >= 'a' && U.typed[0] <= 'h' && U.typed[1] >= '1' && U.typed[1] <= '8') {
        int sq = SQ(U.typed[0] - 'a', U.typed[1] - '1');          /* a square of ours: show where it can go */
        if (has_moves(sq)) {
            U.sel = sq;
            U.cf = FL(sq);
            U.cr = RK(sq);
        }
    }
}

/* Enter with text typed: play it if it names a move, otherwise say why not. */
static void on_enter(void)
{
    move_t m, promo;
    bool more;
    U.typed[U.ntyped] = 0;
    int n = chess_san_lookup(U.typed, &m, &more, &promo);
    if (n == 1) {
        typed_play(m);
    } else if (promo) {
        typed_play(promo);                   /* no piece named: a queen */
    } else if (n > 1) {
        chess_flash("which one? add file");
        sys_beep(200, 40);
    } else {
        chess_flash("not a move yet");
        sys_beep(200, 40);
    }
}

/* ------------------------------------------------------------------- app */

/* The CHESS app: restores the saved game and runs until the user leaves. */
void chess_run(void)
{
    if (!chess_eng_alloc()) {
        ui_msg("CHESS", "Not enough memory.");
        return;
    }
    memset(&U, 0, sizeof U);
    chess_setup_look();
    cfg.chess_level = (uint8_t)CLAMP(cfg.chess_level, 1, N_LEVELS);
    if (cfg.chess_side > MODE_TWO)
        cfg.chess_side = MODE_WHITE;
    U.mode = cfg.chess_side;
    U.flip = U.mode == MODE_BLACK;
    U.sel = -1;
    chess_game_new();
    chess_load_game();
    U.cf = 4;
    U.cr = U.flip ? 6 : 1;

    bool full = true;                        /* repaint the whole screen */
    int shown_flip = U.flip;                 /* orientation currently on screen */
    for (;;) {
        if (sys_pending())
            break;
        if (U.flip != shown_flip) {
            shown_flip = U.flip;
            full = true;
        }
        chess_draw(full);
        full = false;
        if (E->state == ST_PLAY && chess_cpu_turn()) {
            int r = chess_cpu_move();
            if (r == AB_LEAVE || (r == AB_MENU && menu()))
                break;
            continue;
        }
        int wait = -1;                       /* block, unless a status message has to expire */
        if (U.msg_until)
            wait = MAX(1, (int)(int32_t)(U.msg_until - hal_ms()));
        int k = in_get(wait);
        if (k == K_NONE)
            continue;
        if (IS_BACK(k))
            break;
        U.hint = 0;
        switch (k) {
        case K_UP:
            U.cr = CLAMP(U.cr + (U.flip ? -1 : 1), 0, 7);
            U.ntyped = 0;
            break;
        case K_DOWN:
            U.cr = CLAMP(U.cr + (U.flip ? 1 : -1), 0, 7);
            U.ntyped = 0;
            break;
        case K_LEFT:
            U.cf = CLAMP(U.cf + (U.flip ? 1 : -1), 0, 7);
            U.ntyped = 0;
            break;
        case K_RIGHT:
            U.cf = CLAMP(U.cf + (U.flip ? -1 : 1), 0, 7);
            U.ntyped = 0;
            break;
        case K_OK:
            on_ok();
            break;
        case K_ENTER:
            if (U.ntyped)
                on_enter();
            else
                on_ok();
            break;
        case K_BKSP:
            if (U.ntyped) {
                U.typed[--U.ntyped] = 0;
                U.want_promo = false;
            }
            U.sel = -1;
            break;
        case K_TOUCH:
            if (in_tx >= U.bx && in_tx < U.bx + BOARD_PX && in_ty >= U.by && in_ty < U.by + BOARD_PX) {
                /* on the board: same as OK on that square */
                int col = (in_tx - U.bx) / SQP, row = (in_ty - U.by) / SQP;
                U.cf = U.flip ? 7 - col : col;
                U.cr = U.flip ? row : 7 - row;
                on_ok();
            } else if (in_tx >= OX + U.pcol * FW && in_ty >= FH && in_ty < LCD_H - FH) {
                /* on the panel: the menu */
                if (menu())
                    goto out;
            }
            break;
        case CHORD('m'):
            if (menu())
                goto out;
            break;
        default:
            /* printable: m and u are commands unless a move is being typed */
            if (k > 0x20 && k < 0x7F) {
                if (!U.ntyped && (k == 'm' || k == 'M')) {
                    if (menu())
                        goto out;
                } else if (!U.ntyped && (k == 'u' || k == 'U')) {
                    chess_undo();
                } else {
                    on_char(k);
                }
            }
        }
    }
out:
    chess_save_game();
    chess_eng_free();
}

#ifdef BD_QEMU
/* Fixed-depth searches for tools/qemu: same node counts on every machine. */
void chess_bench(void)
{
    static const char *const fen[2] = {
        chess_start_fen,
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1"
    };
    static const int depth[2] = { 7, 6 };
    if (!chess_eng_alloc())
        return;
    for (int i = 0; i < 2; i++) {
        chess_set_position(fen[i]);
        chess_game_refresh();
        chess_think(depth[i], 0, 0, NULL);
        printf("\n#BENCH pos=%d depth=%d nodes=%u ms=%u tt=%u\n", i, E->depth, (unsigned)E->nodes,
               (unsigned)(hal_ms() - E->t0), (unsigned)(E->tt ? E->ttmask + 1 : 0));
    }
    chess_eng_free();
}
#endif
