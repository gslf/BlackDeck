/* BlackDeck - MESH app: the chat screen.
 *
 * Shows one conversation (a channel or a direct chat with one node) as a list
 * of word-wrapped messages, newest at the bottom, with an input line
 * underneath. The messages live in the mesh core's store (mesh_msg_at()),
 * which can hold thousands of them, so nothing is laid out in advance: every
 * pass walks the conversation backwards from the newest message and stops as
 * soon as the visible rows are filled. Only the height of the whole
 * conversation (for the scrollbar) needs a full pass, and that is redone only
 * when the store changes.
 *
 * Without a selection the view sticks to the newest message. Up / down move a
 * highlight from message to message (left / right by half a screen) and the
 * view follows it; the highlighted message can be deleted. The selection is
 * remembered by the message's serial number (mesh_msg_seq()), so it survives
 * messages arriving and leaving while the screen is open. Typing always goes
 * to the input line. */
#include <time.h>
#include "apps/mesh/mesh_app_i.h"

#define CHAT_POLL_MS  500                    /* redraw period while idle, to show incoming messages */
#define CHAT_ROWS_MAX 64                     /* most message rows on screen, whatever the font */

/* Key hints: while typing, and while a message is highlighted. */
#define HINT_TYPING   "type+enter:send  \xE2\x86\x91:select  ^q:back"
#define HINT_SELECTED "\xE2\x86\x91\xE2\x86\x93:select  ^d:delete  \xE2\x80\xA2:menu  ^q:back"

/* State of the open chat screen. */
typedef struct {
    meshui_conv_t conv;
    int      width, rows;                    /* cells per text row; screen rows for messages */
    uint32_t sel;                            /* serial number of the highlighted message, 0 = none */
    int      scroll;                         /* rows of the conversation below the bottom of the view */
    int      total;                          /* rows of the whole conversation */
    uint32_t total_rev;                      /* store revision and width `total` was measured for */
    int      total_width;
} chat_t;

/* Serial number of the message drawn on each screen row (0 = none), for taps. */
static uint32_t row_seq[CHAT_ROWS_MAX];

/* Find the next display line of s that fits in `width` cells, breaking at a
 * space when the text continues and at a newline always.
 * Returns the number of bytes consumed (the line plus the spaces / newline
 * that end it, at least 1); *len receives the number of bytes to draw. */
static int wrap_line(const char *s, int width, int *len)
{
    const char *end = s + strlen(s);
    const char *p = s;
    const char *brk = NULL;                  /* last space seen: where to break */
    int cells = 0, adv;

    while (p < end && *p != '\n' && cells < width) {
        if (*p == ' ')
            brk = p;
        utf8_dec(p, end, &adv);
        p += adv;
        cells++;
    }
    if (p < end && *p != '\n' && *p != ' ' && brk && brk > s)
        p = brk;                             /* stopped inside a word: go back to the last space */
    *len = (int)(p - s);
    while (p < end && *p == ' ')
        p++;
    if (p < end && *p == '\n')
        p++;
    return (int)(p - s) > 0 ? (int)(p - s) : 1;
}

/* Draw the header row of message m on screen row `row`: the sender ("me" for
 * our own), the local time it was sent if known, and for our own messages the
 * delivery state (check mark = acknowledged, cross = failed, ellipsis = direct
 * message still waiting for its acknowledgement). `sel` draws it highlighted. */
static void chat_draw_header(const mesh_msg_t *m, int row, int width, bool sel)
{
    bool out = m->flags & MSG_OUT;
    char who[28], when[8] = "", line[64], label[MESHUI_LABEL_BUF];
    const char *state;

    if (out)
        bd_strlcpy(who, "me", sizeof who);
    else
        bd_strlcpy(who, m->sender[0] ? m->sender : meshui_node_label(m->from, label, sizeof label),
                   sizeof who);
    if (m->time) {
        time_t t = (time_t)m->time;
        struct tm tmv;
        localtime_r(&t, &tmv);
        snprintf(when, sizeof when, "%02d:%02d", tmv.tm_hour, tmv.tm_min);
    }
    if (!out)
        state = "";
    else if (m->flags & MSG_ACKED)
        state = " \xE2\x9C\x93";             /* check mark */
    else if (m->flags & MSG_FAILED)
        state = " \xC3\x97";                 /* multiplication sign */
    else if (m->flags & MSG_DM)
        state = " \xE2\x80\xA6";             /* ellipsis */
    else
        state = "";
    snprintf(line, sizeof line, "%s %s%s", who, when, state);
    tui_textn(1, row, width, line, sel ? A_INV : out ? A_DIM : A_HI);
}

/* True if the message at store index i is shown in this chat: it belongs to
 * the conversation and has some text. */
static bool chat_shows(const chat_t *ch, int i)
{
    const mesh_msg_t *m = mesh_msg_at(i);

    return m && m->text[0] && meshui_in_conv(m, &ch->conv);
}

/* Number of screen rows message m takes at `width` cells: a header row plus
 * its wrapped text; 0 for a message without text, which is not shown. */
static int msg_rows(const mesh_msg_t *m, int width)
{
    int rows = 1, len;

    if (!m->text[0])
        return 0;
    for (const char *s = m->text; *s; s += wrap_line(s, width, &len))
        rows++;
    return rows;
}

/* Bring ch->total up to date: the height of the whole conversation in rows.
 * This is the only full pass over the store, repeated only after a change. */
static void chat_measure(chat_t *ch)
{
    if (ch->total_rev == mesh_msg_rev() && ch->total_width == ch->width && ch->total >= 0)
        return;
    ch->total = 0;
    for (int i = 0; i < mesh_msg_count(); i++) {
        if (chat_shows(ch, i))
            ch->total += msg_rows(mesh_msg_at(i), ch->width);
    }
    ch->total_rev = mesh_msg_rev();
    ch->total_width = ch->width;
}

/* Set ch->scroll: 0 (newest message at the bottom) without a selection, else
 * moved just enough to have the whole highlighted message on screen. A
 * selection whose message has left the store is dropped. */
static void chat_follow(chat_t *ch)
{
    int idx = ch->sel ? mesh_msg_find(ch->sel) : -1;
    int below = 0;                           /* rows of the conversation under the selected message */

    if (idx < 0 || !chat_shows(ch, idx)) {
        ch->sel = 0;
        ch->scroll = 0;
        return;
    }
    for (int i = mesh_msg_count() - 1; i > idx; i--) {
        if (chat_shows(ch, i))
            below += msg_rows(mesh_msg_at(i), ch->width);
    }
    int height = msg_rows(mesh_msg_at(idx), ch->width);
    ch->scroll = MIN(ch->scroll, below);                         /* its last row is not under the view */
    ch->scroll = MAX(ch->scroll, below + height - ch->rows);     /* its header is not above the view */
    ch->scroll = CLAMP(ch->scroll, 0, MAX(0, ch->total - ch->rows));
}

/* Move the highlight `steps` messages towards older (dir = -1) or newer
 * (dir = +1) ones. The first step up selects the newest message; stepping
 * down from the newest one drops the selection. */
static void chat_step(chat_t *ch, int dir, int steps)
{
    int count = mesh_msg_count();
    int idx = ch->sel ? mesh_msg_find(ch->sel) : -1;

    if (idx < 0) {
        if (dir > 0)
            return;
        idx = count;                         /* "below the newest": the first step lands on it */
    }
    while (steps-- > 0) {
        int j = idx + dir;

        while (j >= 0 && j < count && !chat_shows(ch, j))
            j += dir;
        if (j < 0)
            break;                           /* already on the oldest */
        idx = j;
        if (j >= count)
            break;                           /* past the newest */
    }
    ch->sel = mesh_msg_seq(idx);             /* 0 when idx is past the newest */
}

/* Draw message m, `height` rows tall, with its header on message row `top`
 * (0 = first row under the status bar; rows outside 0 .. ch->rows - 1 are
 * clipped). `seq` is its serial number. */
static void chat_draw_msg(const chat_t *ch, const mesh_msg_t *m, uint32_t seq, int top, int height)
{
    bool sel = seq == ch->sel;
    const char *s = m->text;

    for (int j = 0; j < height; j++) {
        int r = top + j;
        int len = 0;
        const char *piece = s;

        if (j > 0)                           /* row 0 is the header, the others a piece of text each */
            s += wrap_line(s, ch->width, &len);
        if (r < 0 || r >= ch->rows)
            continue;
        if (r < CHAT_ROWS_MAX)
            row_seq[r] = seq;
        if (sel)
            tui_textn(0, BODY_ROW + r, COLS, "", A_INV);
        if (j == 0) {
            chat_draw_header(m, BODY_ROW + r, ch->width, sel);
        } else {
            char seg[MESH_TEXT_MAX + 1];

            memcpy(seg, piece, (size_t)len);
            seg[len] = 0;
            tui_textn(1, BODY_ROW + r, ch->width, seg, sel ? A_INV : A_NORM);
        }
    }
}

/* Draw the visible part of the conversation: walk it from the newest message
 * backwards, skip the ch->scroll rows that are under the view and stop when
 * the top of the view is reached. A conversation shorter than the view sits
 * at its bottom. */
static void chat_draw_msgs(const chat_t *ch)
{
    int below = 0;                           /* rows of the conversation under the current message */

    memset(row_seq, 0, sizeof row_seq);
    for (int i = mesh_msg_count() - 1; i >= 0 && below < ch->scroll + ch->rows; i--) {
        if (!chat_shows(ch, i))
            continue;
        const mesh_msg_t *m = mesh_msg_at(i);
        int height = msg_rows(m, ch->width);

        if (below + height > ch->scroll)     /* its last row is on message row rows - 1 - (below - scroll) */
            chat_draw_msg(ch, m, mesh_msg_seq(i), ch->rows - (below - ch->scroll) - height, height);
        below += height;
    }
}

/* Draw the separator and the input line under the conversation. When the text
 * is wider than the screen only its tail is shown; a block marks the cursor. */
static void chat_draw_input(const char *input, int rows)
{
    int row = BODY_ROW + rows + 1;
    int cells = utf8_len(input);
    int show = MAX(0, cells - (COLS - 4));   /* first character shown */

    tui_fill(0, BODY_ROW + rows, COLS, 1, CH_HLINE, A_DIM);
    tui_text(0, row, ">", A_HI);
    tui_textn(2, row, COLS - 3, input + show, A_NORM);
    tui_char(2 + cells - show, row, CH_FULL, A_HI);
}

/* Ask, then delete the highlighted message. The highlight moves to the next
 * older message (the next newer one when there is none). */
static void chat_delete_msg(chat_t *ch)
{
    const mesh_msg_t *m = mesh_msg_at(mesh_msg_find(ch->sel));
    uint32_t doomed = ch->sel;

    if (!m) {
        ui_toast("select a message first (\xE2\x86\x91)");
        return;
    }
    if (!ui_confirm("Delete this message?\n\n%.80s", m->text))
        return;
    if (mesh_msg_find(doomed) < 0)           /* it left the store while the question was up */
        return;
    chat_step(ch, -1, 1);
    if (ch->sel == doomed)
        chat_step(ch, +1, 1);
    mesh_msg_delete(doomed);
    ui_toast("message deleted");
}

/* Menu of the highlighted message. Returns true if the whole conversation was deleted. */
static bool chat_msg_menu(chat_t *ch)
{
    static const char *const items[] = { "Delete message", "Delete whole conversation" };
    int choice = ui_menu("MESSAGE", items, ARRAY_N(items), 0);

    if (choice == 0)
        chat_delete_msg(ch);
    else if (choice == 1)
        return meshui_conv_delete(&ch->conv);
    return false;
}

/* Run the chat screen for conversation c until the user goes back.
 * Typing edits the input line, Enter sends it, backspace on an empty line
 * leaves. Up / down (left / right: half a screen) move the highlight through
 * the messages; ^d deletes the highlighted message, a trackball click, Enter
 * on an empty line or a second tap open its menu. Opening a conversation
 * marks it as read. */
void meshui_chat(meshui_conv_t c)
{
    char input[MESH_TEXT_MAX + 1] = "", title[40], label[MESHUI_LABEL_BUF];
    chat_t ch = { .conv = c, .total = -1 };
    const mesh_proto_t *p = mesh_proto();

    if (!p)
        return;
    if (c.dm)
        snprintf(title, sizeof title, "@ %.30s", meshui_node_label(c.peer, label, sizeof label));
    else {
        const char *name = p->chan_name(c.chan);
        snprintf(title, sizeof title, "# %.30s", name[0] == '#' ? name + 1 : name);
    }

    for (;;) {
        int k;
        bool menu = false;
        size_t len;

        ch.width = COLS - 2;
        ch.rows = BODY_ROWS - 2;             /* the last two body rows are the separator and the input line */
        if (c.dm) {                                    /* being on screen counts as reading */
            mesh_node_t *nd = mesh_node_find(c.peer);
            if (nd)
                nd->unread = 0;
        } else {
            mesh_chan_read(c.chan);
        }
        chat_measure(&ch);
        chat_follow(&ch);

        /* the hints use U+2191 / U+2193 arrows and U+2022, the bullet that stands for the trackball */
        ui_frame(title, ch.sel ? HINT_SELECTED : HINT_TYPING);
        chat_draw_msgs(&ch);
        if (!ch.total)
            tui_text(1, BODY_ROW + 1,
                     c.dm ? "No messages yet. Say hello." : "Nothing heard on this channel yet.", A_DIM);
        ui_scrollbar(BODY_ROW, ch.rows, ch.total, MAX(0, ch.total - ch.rows - ch.scroll));
        chat_draw_input(input, ch.rows);

        k = in_get(CHAT_POLL_MS);
        if (k == K_NONE)
            continue;
        if (k == K_QUIT || k == K_ESC || k == CHORD('q'))
            return;
        len = strlen(input);
        if (k == K_UP || k == K_DOWN) {
            chat_step(&ch, k == K_UP ? -1 : +1, 1);
        } else if (k == K_LEFT || k == K_RIGHT) {
            chat_step(&ch, k == K_LEFT ? -1 : +1, MAX(1, ch.rows / 2));
        } else if (k == K_TOUCH) {                     /* tap: highlight; tap again: its menu */
            int row = in_ty / FH - BODY_ROW;
            uint32_t seq = row >= 0 && row < ch.rows && row < CHAT_ROWS_MAX ? row_seq[row] : 0;

            menu = seq && seq == ch.sel;
            if (seq)
                ch.sel = seq;
        } else if (k == CHORD('d')) {
            chat_delete_msg(&ch);
        } else if (k == K_BKSP) {
            if (len)
                input[len - 1] = 0;
            else
                return;
        } else if (k == K_ENTER || k == K_OK) {
            if (ch.sel && (k == K_OK || !len)) {
                menu = true;
            } else if (!len) {
                continue;
            } else if (mesh_send(c.dm ? c.peer : MESH_BROADCAST, c.chan, input)) {
                input[0] = 0;
                ch.sel = 0;                            /* back to the newest message: the one just sent */
            } else {
                ui_toast("not sent: %s", mesh_status());
            }
        } else if (k >= 0x20 && k < 0x7F && len < MESH_TEXT_MAX) {     /* printable ASCII */
            input[len] = (char)k;
            input[len + 1] = 0;
        }
        if (menu && chat_msg_menu(&ch) && c.dm)
            return;                                    /* a deleted direct chat has nothing left to show */
    }
}
