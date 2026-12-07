/* BlackDeck - chess: drawing the screen.
 *
 * The board is on the left (pixel graphics), a text panel on the right shows who
 * is to move, a status line, the move list, the captured pieces, the opponent
 * and the move being typed. Squares are only redrawn when what they show has
 * changed: every square has a "signature" (piece + highlight flags) that is
 * compared with the one last drawn. */
#include "apps/chess/chess_i.h"

/* Square signature: the piece in the low 4 bits plus these flags. */
enum {
    F_CUR   = 0x10,                  /* the cursor is here */
    F_HOT   = 0x20,                  /* strong highlight: picked square, hint, king in check */
    F_TGT   = 0x40,                  /* the picked piece can move here */
    F_LAST  = 0x80,                  /* origin or target of the last move */
    F_DRAWN = 0x8000                 /* always set, so a drawn square never has signature 0 */
};
#define SIG_PIECE 15                 /* mask of the piece in a signature */

/* Mix two RGB565 colours: k/8 of b, the rest of a. */
static color_t blend(color_t a, color_t b, int k)
{
    int r = ((a >> 11) * (8 - k) + (b >> 11) * k) / 8;
    int g = (((a >> 5) & 63) * (8 - k) + ((b >> 5) & 63) * k) / 8;
    int bl = ((a & 31) * (8 - k) + (b & 31) * k) / 8;
    return (color_t)((r << 11) | (g << 5) | bl);
}

/* Rough brightness of an RGB565 colour, to tell which of two is the lighter. */
static int lum(color_t c)
{
    return (c >> 11) * 6 + ((c >> 5) & 63) * 6 + (c & 31) * 2;
}

/* Derive the board colours from the current theme and work out where the board
 * and the side panel go on the screen. */
void chess_setup_look(void)
{
    /* the lighter and the darker of foreground and background become the two
     * piece colours; a brighter highlight colour takes the place of the light one */
    color_t l = lum(T.fg) > lum(T.bg) ? T.fg : T.bg;
    color_t d = lum(T.fg) > lum(T.bg) ? T.bg : T.fg;
    if (lum(T.hi) > lum(l))
        l = T.hi;
    U.pl = l;
    U.pd = d;
    U.light = blend(T.dim, l, 4);            /* squares: halfway between dim and the piece colour */
    U.dark = blend(T.dim, d, 4);
    U.bx = OX + FW + 3;                      /* one text column on the left for the rank labels */
    U.by = FH + (LCD_H - 2 * FH - BOARD_PX - FH) / 2;   /* centred, with a text row below for the files */
    U.pcol = (U.bx + BOARD_PX + 4 - OX + FW - 1) / FW;  /* first text column clear of the board */
    U.pw = COLS - U.pcol;
}

/* ------------------------------------------------------------------ board */

/* Draw the square at file f, rank r as described by the signature sig. */
static void draw_square(int f, int r, int sig)
{
    int col = U.flip ? 7 - f : f, row = U.flip ? r : 7 - r;
    int x = U.bx + col * SQP, y = U.by + row * SQP, pc = sig & SIG_PIECE;
    color_t c = ((f + r) & 1) ? U.light : U.dark;

    if (sig & F_HOT)
        c = blend(c, T.hi, 4);
    else if (sig & F_LAST)
        c = blend(c, T.hi, 3);
    gfx_fill(x, y, SQP, SQP, c);

    if (pc) {                                /* three sprite layers: outline, body, detail */
        const uint8_t (*s)[SPRITE_BYTES] = chess_sprites[PT(pc) - 1];
        color_t body = PCOL(pc) ? U.pd : U.pl, edge = PCOL(pc) ? U.pl : U.pd;
        gfx_bitmap(x, y, SQP, SQP, s[0], 1, edge);
        gfx_bitmap(x, y, SQP, SQP, s[1], 1, body);
        gfx_bitmap(x, y, SQP, SQP, s[2], 1, edge);
    }

    if (sig & F_TGT) {
        if (pc) {                            /* capture: corner brackets */
            for (int i = 0; i < 4; i++) {    /* bit 0: right side, bit 1: bottom */
                int cx = i & 1 ? x + SQP - 7 : x, cy = i & 2 ? y + SQP - 7 : y;
                gfx_fill(cx, i & 2 ? y + SQP - 2 : y, 7, 2, T.hi);
                gfx_fill(i & 1 ? x + SQP - 2 : x, cy, 2, 7, T.hi);
            }
        } else {                             /* quiet move: a dot in the middle */
            gfx_fill(x + 8, y + 8, 8, 8, U.pd);
            gfx_fill(x + 9, y + 9, 6, 6, T.hi);
        }
    }

    if (sig & F_CUR) {                       /* cursor: a frame two pixels thick */
        gfx_rect(x, y, SQP, SQP, T.hi);
        gfx_rect(x + 1, y + 1, SQP - 2, SQP - 2, T.hi);
    }
}

/* Redraw the squares whose content or highlighting changed since last time. */
static void draw_board(void)
{
    move_t last = E->nu ? E->undo[E->nu - 1].m : 0;
    for (int r = 0; r < 8; r++) {
        for (int f = 0; f < 8; f++) {
            int sq = SQ(f, r), sig = E->board[sq] | F_DRAWN;
            if (f == U.cf && r == U.cr && !U.thinking)
                sig |= F_CUR;
            if (sq == U.sel)
                sig |= F_HOT;
            if (U.hint && (sq == MFROM(U.hint) || sq == MTO(U.hint)))
                sig |= F_HOT;
            if (E->incheck && sq == E->ksq[E->side])
                sig |= F_HOT;
            if (last && (sq == MFROM(last) || sq == MTO(last)))
                sig |= F_LAST;
            if (U.sel >= 0 && chess_find_move(U.sel, sq, 0))
                sig |= F_TGT;
            if (U.sig[r * 8 + f] == sig)
                continue;
            U.sig[r * 8 + f] = (uint16_t)sig;
            draw_square(f, r, sig);
        }
    }
}

/* File letters under the board and rank digits on its left. */
static void draw_labels(void)
{
    for (int i = 0; i < 8; i++) {
        gfx_char(U.bx + i * SQP + (SQP - FW) / 2, U.by + BOARD_PX, 'a' + (U.flip ? 7 - i : i), T.dim, T.bg);
        gfx_char(OX, U.by + i * SQP + (SQP - FH) / 2, '1' + (U.flip ? i : 7 - i), T.dim, T.bg);
    }
}

/* ------------------------------------------------------------------ panel */

/* List the pieces of colour c that left the board, most valuable first, as
 * letters (upper case for white) in out[n]. */
static void gone(int c, char *out, size_t n)
{
    static const uint8_t init[7] = { 0, 8, 2, 2, 2, 1, 0 };   /* pieces at the start, by type */
    static const uint8_t order[5] = { QUEEN, ROOK, BISHOP, KNIGHT, PAWN };
    size_t k = 0;
    int have[7];

    for (int t = 0; t < 7; t++)
        have[t] = E->cnt[c][t];
    for (int i = c; i < E->nu; i += 2) {     /* a promoted pawn still counts as a pawn */
        if (E->undo[i].promo) {
            have[PAWN]++;
            have[MPROMO(E->undo[i].m)]--;
        }
    }
    for (int i = 0; i < 5; i++) {
        for (int j = have[order[i]]; j < init[order[i]] && k + 1 < n; j++)
            out[k++] = (c ? " pnbrq" : " PNBRQ")[order[i]];
    }
    out[k] = 0;
}

/* Draw the text panel right of the board. Rows, top to bottom: side to move or
 * result, status line, move list, captured pieces of each side, opponent, and
 * the input line. */
void chess_draw_panel(void)
{
    static const char *const sname[] = { "", "checkmate", "stalemate", "50-move rule", "repetition",
                                         "no material", "move limit" };   /* by ST_* */
    static const int8_t worth[7] = { 0, 1, 3, 3, 5, 9, 0 };              /* pawns, by piece type */
    char b[48], g[20];
    int c0 = U.pcol, w = U.pw, r = BODY_ROW, rows = BODY_ROWS, attr = A_NORM;

    /* who is to move, or the result */
    if (E->state == ST_PLAY)
        snprintf(b, sizeof b, "%s to move", E->side ? "Black" : "White");
    else if (E->state == ST_MATE)
        snprintf(b, sizeof b, "%s wins", E->side ? "White" : "Black");
    else
        snprintf(b, sizeof b, "Draw");
    tui_textn(c0, r, w, b, A_HI);

    /* status line: the most pressing thing to say */
    b[0] = 0;
    if (U.thinking) {
        attr = A_HI;
        if (E->depth)
            snprintf(b, sizeof b, "thinking d%d", E->depth);
        else
            snprintf(b, sizeof b, "thinking\xE2\x80\xA6");    /* U+2026, ellipsis */
    } else if (U.msg_until) {
        attr = A_HI;
        bd_strlcpy(b, U.msg, sizeof b);
    } else if (E->state != ST_PLAY) {
        attr = A_HI;
        bd_strlcpy(b, sname[E->state], sizeof b);
    } else if (U.ntyped && U.want_promo) {
        bd_strlcpy(b, "promo: q r b n", sizeof b);
    } else if (E->incheck) {
        attr = A_HI;
        bd_strlcpy(b, "check!", sizeof b);
    }
    tui_textn(c0, r + 1, w, b, attr);

    /* move list: one row per full move, the latest ones if they do not all fit */
    int mrows = rows - 6, total = (E->nu + 1) / 2, top = MAX(0, total - mrows);
    for (int i = 0; i < mrows; i++) {
        int n = top + i;
        b[0] = 0;
        if (n < total) {
            snprintf(b, sizeof b, "%d.%s %s", n + 1, E->san[n * 2],
                     n * 2 + 1 < E->nu ? E->san[n * 2 + 1] : "");
        }
        tui_textn(c0, r + 2 + i, w, b, n == total - 1 ? A_NORM : A_DIM);
    }

    /* material: what each side has taken, with the lead of the side ahead */
    int diff = 0;
    for (int t = PAWN; t <= QUEEN; t++)
        diff += worth[t] * (E->cnt[0][t] - E->cnt[1][t]);
    for (int c = 0; c < 2; c++) {
        int adv = c ? -diff : diff;
        gone(c ^ 1, g, sizeof g);
        if (adv > 0)
            snprintf(b, sizeof b, "%c+%d %s", c ? 'B' : 'W', adv, g);
        else
            snprintf(b, sizeof b, "%c %s", c ? 'B' : 'W', g);
        tui_textn(c0, r + rows - 4 + c, w, b, A_DIM);
    }

    /* opponent */
    if (U.mode == MODE_TWO)
        snprintf(b, sizeof b, "two players");
    else
        snprintf(b, sizeof b, "CPU L%d (%s)", cfg.chess_level, U.mode == MODE_WHITE ? "black" : "white");
    tui_textn(c0, r + rows - 2, w, b, A_DIM);

    /* input line with the typed text and a block cursor */
    tui_textn(c0, r + rows - 1, w, "> ", A_HI);
    for (int i = 0; i < U.ntyped; i++)
        tui_char(c0 + 2 + i, r + rows - 1, U.typed[i], A_NORM);
    if (!U.thinking && E->state == ST_PLAY)
        tui_char(c0 + 2 + U.ntyped, r + rows - 1, ' ', A_HINV);
}

/* Draw the screen. full: repaint everything (frame, labels, every square);
 * otherwise only what changed. Also expires the status message. */
void chess_draw(bool full)
{
    if (U.msg_until && (int32_t)(hal_ms() - U.msg_until) >= 0)
        U.msg_until = 0;
    if (full) {
        ui_frame("CHESS", "type e4 Nf3 exd5 O-O  m:menu  u:undo");
        memset(U.sig, 0, sizeof U.sig);
        draw_labels();
    }
    draw_board();
    chess_draw_panel();
}
