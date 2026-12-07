/* BlackDeck - UI: dialog boxes drawn over the current screen.
 *
 * ui_msg() (scrollable message), ui_confirm() (yes/no), ui_input() (one-line
 * text prompt) and ui_busy() ("please wait"). The first three are modal: they
 * save the screen, run their own key loop and restore the screen before
 * returning. ui_busy() only draws; whoever calls it redraws afterwards. */
#include <stdarg.h>
#include "core/bd.h"

#define WRAP_MAX 48                          /* most lines a wrapped text is split into */

/* ---------------------------------------------------------- word wrapping */

/* Split a UTF-8 text into lines of at most `width` cells, breaking at spaces
 * where possible and at every '\n'. The lines are not copied: st[i] points
 * into s and len[i] is the line's length in bytes. Returns the number of
 * lines; text beyond WRAP_MAX lines is dropped. */
static int wrap(const char *s, int width, const char **st, int *len)
{
    int n = 0;
    while (*s && n < WRAP_MAX) {
        const char *p = s, *brk = NULL;       /* scan position; last space seen on this line */
        int cells = 0, adv;
        const char *e = s + strlen(s);
        while (p < e && *p != '\n' && cells < width) {
            if (*p == ' ')
                brk = p;
            utf8_dec(p, e, &adv);
            p += adv;
            cells++;
        }
        if (p < e && *p != '\n' && *p != ' ' && brk && brk > s)
            p = brk;                          /* word wrap */
        st[n] = s;
        len[n] = (int)(p - s);
        n++;
        s = p;
        if (*s == '\n')                       /* skip the line break, or the spaces we wrapped at */
            s++;
        else
            while (*s == ' ')
                s++;
    }
    return n;
}

/* Draw `rows` lines produced by wrap(), starting with line `from`, in a block
 * w cells wide whose top left cell is (c0,r0). */
static void draw_wrapped(int c0, int r0, int w, const char **st, int *len, int from, int rows)
{
    char line[160];
    for (int i = 0; i < rows; i++) {
        int l = MIN(len[from + i], (int)sizeof line - 1);
        memcpy(line, st[from + i], l);
        line[l] = 0;
        tui_textn(c0, r0 + i, w, line, A_NORM);
    }
}

/* ----------------------------------------------------------------- boxes */

/* Message box: printf-style text (up to 511 bytes), word-wrapped. Up/down
 * scroll when it does not fit; any other key or a tap closes it. */
void ui_msg(const char *title, const char *fmt, ...)
{
    char buf[512];
    const char *st[WRAP_MAX];
    int len[WRAP_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    uint16_t *snap = gfx_save();
    if (!snap)
        return;
    int w = COLS - 4, n = wrap(buf, w - 4, st, len);
    int vis = MIN(n, ROWS - 4), h = vis + 2, c0 = 2, r0 = (ROWS - h) / 2, top = 0;
    for (;;) {
        tui_box(c0, r0, w, h, title, A_DIM);
        draw_wrapped(c0 + 2, r0 + 1, w - 4, st, len, top, vis);
        if (top + vis < n)                    /* more text below */
            tui_char(c0 + w - 1, r0 + h - 2, CH_TRI_D, A_HI);
        int k = in_get(-1);
        if (k == K_DOWN && top + vis < n)
            top++;
        else if (k == K_UP && top > 0)
            top--;
        else if (k != K_UP && k != K_DOWN && k != K_LEFT && k != K_RIGHT && k != K_NONE)
            break;                            /* stray trackball movement must not close the box */
    }
    gfx_restore(snap);
}

/* Columns of the two answers within the "[y] yes   [n] no" line, for taps */
#define YES_COL0 0
#define YES_COL1 8
#define NO_COL0  9
#define NO_COL1  17

/* Yes/no box with a printf-style question (up to 199 bytes). Returns true for
 * 'y' or a tap on "yes"; false for 'n', a tap on "no", any back key, or if
 * there was no memory to save the screen. */
bool ui_confirm(const char *fmt, ...)
{
    char buf[200];
    const char *st[WRAP_MAX];
    int len[WRAP_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    uint16_t *snap = gfx_save();
    if (!snap)
        return false;
    int w = COLS - 6, n = wrap(buf, w - 4, st, len);
    n = MIN(n, ROWS - 7);
    int h = n + 4, c0 = 3, r0 = (ROWS - h) / 2;
    int answer_row = r0 + n + 2;
    bool res = false;
    tui_box(c0, r0, w, h, "CONFIRM", A_DIM);
    draw_wrapped(c0 + 2, r0 + 1, w - 4, st, len, 0, n);
    tui_text(c0 + 2, answer_row, "[y] yes   [n] no", A_HI);
    for (;;) {
        int k = in_get(-1);
        if (k == 'y' || k == 'Y') {
            res = true;
            break;
        }
        if (k == 'n' || k == 'N' || IS_BACK(k) || k == K_BKSP)
            break;
        if (k == K_TOUCH && in_ty / FH == answer_row) {
            int col = (in_tx - OX) / FW - (c0 + 2);
            if (col >= YES_COL0 && col < YES_COL1) {
                res = true;
                break;
            }
            if (col >= NO_COL0 && col < NO_COL1)
                break;
        }
    }
    gfx_restore(snap);
    return res;
}

/* Draw a small centred box with a message and send it to the panel at once,
 * for use just before an operation that blocks for a while. */
void ui_busy(const char *msg)
{
    int w = MIN(utf8_len(msg) + 6, COLS - 2), c0 = (COLS - w) / 2, r0 = ROWS / 2 - 1;
    tui_box(c0, r0, w, 3, NULL, A_DIM);
    tui_textn(c0 + 3, r0 + 1, w - 6, msg, A_HI);
    gfx_flush();
}

/* ------------------------------------------------------------ text input */

/* True for a UTF-8 continuation byte (10xxxxxx), i.e. not the start of a character. */
static bool is_cont(char c)
{
    return ((uint8_t)c & 0xC0) == 0x80;
}

/* One-line text prompt. buf holds the initial text and is edited in place;
 * `size` is its capacity including the NUL. Keys: left/right move the cursor,
 * up/down jump to the start/end, backspace deletes, printable ASCII is
 * inserted. Returns true on enter or click, false on a back key (buf keeps
 * whatever was typed) or if the box could not be opened. */
bool ui_input(const char *title, char *buf, int size)
{
    uint16_t *snap = gfx_save();
    if (!snap || size < 2) {
        gfx_restore(snap);
        return false;
    }
    int w = COLS - 4, c0 = 2, r0 = ROWS / 2 - 2, fw = w - 4;      /* fw: width of the text field */
    /* byte offsets into buf: length of the text, cursor position, first byte shown */
    int len = (int)strlen(buf), pos = len, off = 0;
    bool res = false;
    tui_box(c0, r0, w, 4, title, A_DIM);
    tui_textn(c0 + 2, r0 + 2, fw, "enter:ok  hold" "\xE2\x80\xA2" ":cancel", A_DIM);   /* bullet = trackball */
    for (;;) {
        /* horizontal scroll in bytes; fine for the mostly-ASCII names typed here */
        if (pos < off)
            off = pos;
        if (pos > off + fw - 1)
            off = pos - fw + 1;
        while (off > 0 && is_cont(buf[off]))  /* never start in the middle of a character */
            off--;

        /* draw the field; the cursor is the highlighted cell (one past the text when at the end) */
        const char *p = buf + off, *e = buf + len;
        for (int i = 0; i < fw; i++) {
            int ch = ' ', adv = 1;
            bool cur = (p == buf + pos);
            if (p < e) {
                ch = utf8_dec(p, e, &adv);
                p += adv;
            } else if (p == e) {
                p++;                          /* step past the end so the cursor is drawn only once */
            }
            tui_char(c0 + 2 + i, r0 + 1, ch, cur ? A_HINV : A_NORM);
        }

        int k = in_get(-1);
        if (k == K_ENTER || k == K_OK) {
            res = true;
            break;
        }
        if (IS_BACK(k))
            break;
        if (k == K_LEFT && pos > 0) {         /* one whole character back */
            do
                pos--;
            while (pos > 0 && is_cont(buf[pos]));
        } else if (k == K_RIGHT && pos < len) {
            do
                pos++;
            while (pos < len && is_cont(buf[pos]));
        } else if (k == K_UP) {
            pos = 0;
        } else if (k == K_DOWN) {
            pos = len;
        } else if (k == K_BKSP && pos > 0) {  /* delete the character before the cursor */
            int s = pos;
            do
                s--;
            while (s > 0 && is_cont(buf[s]));
            memmove(buf + s, buf + pos, len - pos + 1);
            len -= pos - s;
            pos = s;
        } else if (k >= 0x20 && k < 0x7F && len < size - 1) {
            memmove(buf + pos + 1, buf + pos, len - pos + 1);
            buf[pos++] = (char)k;
            len++;
        }
    }
    gfx_restore(snap);
    return res;
}
