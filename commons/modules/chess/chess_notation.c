/* BlackDeck - chess engine: move notation.
 *
 * Turns moves into text (coordinates "e2e4", standard algebraic "Nf3") and works
 * out which legal move a typed text means. Typed input is forgiving: capture and
 * check marks are optional, piece letters may be lower case, and both notations
 * are accepted at any time. Everything refers to the current game position and
 * its legal move list (E->legal). */
#include "modules/chess/chess_i.h"

#define FORM_LEN  8                          /* buffer for one spelling of a move */
#define MAX_FORMS 6                          /* spellings chess_san_forms() can produce */

static const char piece_letter[] = " PNBRQK";   /* by piece type */
static const char promo_letter[] = "nbrq";      /* by promotion field of a move */

/* Coordinate notation of m: "e2e4", "e7e8q". out needs 6 bytes. */
void chess_coord(move_t m, char *out)
{
    int from = MFROM(m), to = MTO(m);
    out[0] = (char)('a' + FL(from));
    out[1] = (char)('1' + RK(from));
    out[2] = (char)('a' + FL(to));
    out[3] = (char)('1' + RK(to));
    out[4] = chess_is_promo(m) ? promo_letter[MPROMO_BITS(m)] : 0;
    out[5] = 0;
}

/* Standard algebraic notation of m, to be called before the move is made; the
 * check suffix is not included. out needs 8 bytes. */
void chess_san_of(move_t m, char *out)
{
    int from = MFROM(m), to = MTO(m), pc = E->board[from], t = PT(pc);
    char *p = out;

    if (t == KING && (to - from == 2 || from - to == 2)) {
        strcpy(out, to > from ? "O-O" : "O-O-O");
        return;
    }
    int cap = E->board[to] || (t == PAWN && FL(from) != FL(to));
    if (t != PAWN) {
        /* another piece of the same kind that can go to the same square? Then
         * add the file, or the rank if the file is the same, or both. */
        int amb = 0, samef = 0, samer = 0;
        *p++ = piece_letter[t];
        for (int i = 0; i < E->nlegal; i++) {
            int f2 = MFROM(E->legal[i]);
            if (MTO(E->legal[i]) != to || f2 == from || E->board[f2] != pc)
                continue;
            amb = 1;
            if (FL(f2) == FL(from))
                samef = 1;
            if (RK(f2) == RK(from))
                samer = 1;
        }
        if (amb && (!samef || samer))
            *p++ = (char)('a' + FL(from));
        if (amb && samef)
            *p++ = (char)('1' + RK(from));
    } else if (cap) {
        *p++ = (char)('a' + FL(from));       /* pawn captures name the file they come from */
    }
    if (cap)
        *p++ = 'x';
    *p++ = (char)('a' + FL(to));
    *p++ = (char)('1' + RK(to));
    if (chess_is_promo(m)) {
        *p++ = '=';
        *p++ = piece_letter[MPROMO(m)];
    }
    *p = 0;
}

/* ------------------------------------------------------------ typed moves */

/* One typed character against one character of a spelling. Piece letters may be typed in
 * lower case (n r q k o), except the bishop: "b" is the b-file unless nothing else fits.
 *   t        typed character
 *   f        character of the spelling
 *   lenient  also accept b for B and upper case file letters */
static bool san_ch(char t, char f, bool lenient)
{
    if (f == 'B')
        return t == 'B' || (lenient && t == 'b');
    if (f == 'b')
        return t == 'b' || (lenient && t == 'B');
    if (f >= 'A' && f <= 'Z')
        return toupper((unsigned char)t) == f;
    if (f >= 'a' && f <= 'h')
        return t == f || (lenient && tolower((unsigned char)t) == f);
    return t == f;
}

/* Compare the typed text t with the spelling f.
 * Returns 0: no match, 1: the spelling starts with the text, 2: the same. */
static int san_cmp(const char *t, const char *f, bool lenient)
{
    for (; *t; t++, f++) {
        if (!*f || !san_ch(*t, *f, lenient))
            return 0;
    }
    return *f ? 1 : 2;
}

/* Every way to write a legal move, without the decorations (x + # = -): coordinates "e2e4",
 * standard algebraic "e4" "Nf3" "ed5" "OO" "e8Q", and the longer forms "Nbd2" "N1d2" "Nb1d2" "Nd2".
 * Fills f[] and returns how many spellings there are. */
static int san_forms(move_t m, char f[MAX_FORMS][FORM_LEN])
{
    int from = MFROM(m), to = MTO(m), t = PT(E->board[from]), n = 0;
    char san[12], *o;
    const char pl = piece_letter[t];
    const char ff = (char)('a' + FL(from)), fr = (char)('1' + RK(from));   /* from: file, rank */
    const char tf = (char)('a' + FL(to)), tr = (char)('1' + RK(to));       /* to: file, rank */

    /* coordinates, with the promotion piece in upper case */
    chess_coord(m, f[n]);
    if (f[n][4])
        f[n][4] = (char)toupper((unsigned char)f[n][4]);
    n++;

    /* standard notation without decorations */
    chess_san_of(m, san);
    o = f[n++];
    for (const char *p = san; *p; p++) {
        if (!strchr("x+#=-", *p))
            *o++ = *p;
    }
    *o = 0;

    /* piece moves other than castling: with and without the origin spelled out */
    if (t != PAWN && !(t == KING && abs(FL(to) - FL(from)) == 2)) {
        snprintf(f[n++], FORM_LEN, "%c%c%c", pl, tf, tr);
        snprintf(f[n++], FORM_LEN, "%c%c%c%c", pl, ff, tf, tr);
        snprintf(f[n++], FORM_LEN, "%c%c%c%c", pl, fr, tf, tr);
        snprintf(f[n++], FORM_LEN, "%c%c%c%c%c", pl, ff, fr, tf, tr);
    }
    return n;
}

/* What does the typed text mean among the legal moves? Returns how many different moves it
 * spells in full (*exact = one of them), *more = other moves could still follow from it,
 * *promo = the queen promotion when only the piece letter is missing (0 otherwise).
 * A strict pass comes first; the lenient one (see san_ch) only runs if it finds nothing. */
int chess_san_lookup(const char *typed, move_t *exact, bool *more, move_t *promo)
{
    char t[12], f[MAX_FORMS][FORM_LEN];
    int n = 0, found = 0;
    bool castle = true;

    /* strip the decorations; castling may be typed with 0, o or O */
    for (const char *p = typed; *p && n < 11; p++) {
        if (!strchr("x+#=-: ", *p))
            t[n++] = *p;
    }
    t[n] = 0;
    for (const char *p = t; *p; p++) {
        if (!strchr("0oO", *p))
            castle = false;
    }
    if (castle) {
        for (char *p = t; *p; p++)
            *p = 'O';
    }

    *exact = 0;
    *more = false;
    *promo = 0;
    if (!n)
        return 0;
    for (int lenient = 0; lenient < 2 && !found && !*more && !*promo; lenient++) {
        for (int i = 0; i < E->nlegal; i++) {
            move_t m = E->legal[i];
            int nf = san_forms(m, f), best = 0;
            for (int k = 0; k < nf; k++) {
                int c = san_cmp(t, f[k], lenient);
                /* a promotion lacking only its piece letter is not a prefix like the
                 * others: remember the queen and let enter play it */
                if (c == 1 && chess_is_promo(m) && strlen(f[k]) == (size_t)n + 1) {
                    if (MPROMO(m) == QUEEN)
                        *promo = m;
                    c = 0;
                }
                best = MAX(best, c);
            }
            if (best == 2) {
                if (!found || m != *exact)
                    found++;
                *exact = m;
            } else if (best == 1) {
                *more = true;
            }
        }
    }
    return found;
}
