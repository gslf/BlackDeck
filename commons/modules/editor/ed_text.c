/* BlackDeck - text editor: the text itself. A gap buffer (see editor_i.h)
 * that is UTF-8 aware, and the "visual lines" the screen shows: paragraphs
 * soft-wrapped at word boundaries to ED_WRAPW characters. Nothing here draws
 * or touches files. */
#include "modules/editor/editor_i.h"

/* Position of the character that ends at i (i - 1 if the bytes there are not valid UTF-8). */
size_t ed_prev_char(const ed_t *e, size_t i)
{
    if (i == 0)
        return 0;
    size_t j = i - 1;
    /* step back over up to three continuation bytes to the lead byte */
    for (int k = 0; k < 3 && j > 0 && ((uint8_t)ed_at(e, j) & 0xC0) == 0x80; k++)
        j--;
    /* if what starts there does not end exactly at i it is not a valid character: one byte back */
    return (j + ed_clen(e, j) == i) ? j : i - 1;
}

/* Moves the cursor to pos by shifting the text between the old and the new place across the gap. */
void ed_move_gap(ed_t *e, size_t pos)
{
    size_t gap = e->ge - e->gs;
    if (pos < e->gs)
        memmove(e->buf + pos + gap, e->buf + pos, e->gs - pos);
    else if (pos > e->gs)
        memmove(e->buf + e->gs, e->buf + e->ge, pos - e->gs);
    e->gs = pos;
    e->ge = pos + gap;
}

/* Makes room for `need` more bytes of text: the gap becomes at least that large, growing the
 * buffer by a quarter of the text (at least ED_SLACK) when it is not. False if the text
 * would pass ED_MAX or there is no memory. */
bool ed_grow(ed_t *e, size_t need)
{
    size_t gap = e->ge - e->gs, len = ED_LEN(e);
    if (len + need > ED_MAX)
        return false;
    if (gap >= need)
        return true;
    size_t new_cap = MIN(ED_MAX + ED_SLACK, len + need + MAX(ED_SLACK, len / 4));
    char *new_buf = realloc(e->buf, new_cap);
    if (!new_buf)
        return false;
    size_t tail = e->cap - e->ge;                 /* the text after the gap moves to the new end */
    memmove(new_buf + new_cap - tail, new_buf + e->ge, tail);
    e->buf = new_buf;
    e->ge = new_cap - tail;
    e->cap = new_cap;
    return true;
}

/* Replaces the n_del bytes at pos with the n_ins bytes at s (which must not point into the
 * buffer) and leaves the cursor after them. Returns false, with the text untouched and the
 * cursor at pos, if the text cannot grow that much. */
bool ed_replace(ed_t *e, size_t pos, size_t n_del, const char *s, size_t n_ins)
{
    ed_move_gap(e, pos);
    if (n_ins > n_del && !ed_grow(e, n_ins - n_del))
        return false;
    e->ge += n_del;                               /* the gap swallows the old bytes */
    if (n_ins)
        memcpy(e->buf + e->gs, s, n_ins);
    e->gs += n_ins;
    return true;
}

/* ---- visual lines ------------------------------------------------------ */

/* Next visual line start after the one beginning at s; *nl = ended by '\n'.
 * A line breaks after ED_WRAPW characters: at the last space if it has one (the break eats
 * one space), else in the middle of the word. Returns the text length at the end of the text. */
size_t ed_vnext(const ed_t *e, size_t s, bool *nl)
{
    size_t len = ED_LEN(e), i = s, last_space = 0;
    int cells = 0;
    bool has_space = false;
    *nl = false;
    while (i < len) {
        char c = ed_at(e, i);
        if (c == '\n') {
            *nl = true;
            return i + 1;
        }
        if (cells == ED_WRAPW)
            return c == ' ' ? i + 1 : has_space ? last_space + 1 : i;   /* the break eats one space */
        if (c == ' ') {
            has_space = true;
            last_space = i;
        }
        cells++;
        i += ed_clen(e, i);
    }
    return len;
}

/* Start of the paragraph (the text between two line breaks) that holds position i. */
size_t ed_para_start(const ed_t *e, size_t i)
{
    while (i > 0 && ed_at(e, i - 1) != '\n')
        i--;
    return i;
}

/* Wrapping depends on everything before in the paragraph, so the visual lines are walked
 * from the start of the paragraph until the one that holds pos. */
size_t ed_vstart(const ed_t *e, size_t pos)
{
    size_t len = ED_LEN(e), s = ed_para_start(e, pos);
    bool nl;
    for (;;) {
        size_t n = ed_vnext(e, s, &nl);
        if (pos < n || n >= len || n <= s)
            return s;
        s = n;
    }
}

/* Column (in characters) of pos in the visual line that starts at vs. */
int ed_col_of(const ed_t *e, size_t vs, size_t pos)
{
    int c = 0;
    for (size_t i = vs; i < pos; i += ed_clen(e, i))
        c++;
    return c;
}

/* Offset in the visual line starting at vs that is closest to column col: the cursor can
 * go up to the last character of the line (before its line break), or to the very end of the text. */
size_t ed_at_col(const ed_t *e, size_t vs, int col)
{
    size_t len = ED_LEN(e);
    bool nl;
    size_t n = ed_vnext(e, vs, &nl), limit = (n >= len && !nl) ? len : n - 1, i = vs;
    if (n <= vs)
        return vs;
    while (col-- > 0 && i < limit) {
        size_t j = i + ed_clen(e, i);
        if (j > limit)
            break;
        i = j;
    }
    return i;
}
