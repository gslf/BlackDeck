/* BlackDeck - MESH app: the contacts screen (address book).
 *
 * Lists every node a direct message can be sent to: saved contacts (marked
 * with *) first, then everybody else, by name. Typing filters the list by
 * name, Enter opens the chat with the selected node, Tab saves or unsaves it,
 * ^d deletes it from the node table.
 * Repeaters and sensors are infrastructure, not people, so they are listed
 * only when they were saved on purpose. */
#include <ctype.h>
#include <strings.h>
#include "apps/mesh/mesh_app_i.h"

#define CONTACTS_POLL_MS 2000                /* redraw period of the list (ages, new nodes) */
#define FILTER_MAX       16                  /* size of the name filter buffer */

/* Node table indexes of the listed contacts, in display order (kept out of the stack). */
static uint8_t order[MESH_NODES_MAX];

/* True if node n belongs in the list: it is a person (or was saved) and its
 * name contains `filter` (case-insensitive; an empty filter matches all). */
static bool contact_listed(const mesh_node_t *n, const char *filter)
{
    char label[MESHUI_LABEL_BUF];
    const char *name = meshui_node_label(n->id, label, sizeof label);
    size_t filter_len = strlen(filter);

    if (!n->fav && (n->kind == NODE_REPEATER || n->kind == NODE_SENSOR))
        return false;                        /* infrastructure, not people */
    if (!filter_len)
        return true;
    for (const char *p = name; *p; p++) {    /* case-insensitive substring match */
        size_t i = 0;
        while (i < filter_len && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)filter[i]))
            i++;
        if (i == filter_len)
            return true;
    }
    return false;
}

/* qsort() comparison of two node table indexes: saved contacts first, then
 * alphabetically by name, ignoring case. */
static int by_contact(const void *a, const void *b)
{
    const mesh_node_t *x = mesh_node_at(*(const uint8_t *)a);
    const mesh_node_t *y = mesh_node_at(*(const uint8_t *)b);
    char label_x[MESHUI_LABEL_BUF], label_y[MESHUI_LABEL_BUF];

    if (x->fav != y->fav)
        return y->fav - x->fav;
    return strcasecmp(meshui_node_label(x->id, label_x, sizeof label_x),
                      meshui_node_label(y->id, label_y, sizeof label_y));
}

/* Draw one row of the list on screen row r: the saved mark, name, short tag,
 * "no key" when a direct message is not possible yet (can_dm false) or the
 * number of unread messages, and the age. `sel` highlights the row. */
static void contacts_draw_row(const mesh_node_t *nd, int r, bool sel, bool can_dm)
{
    int at = sel ? A_INV : A_NORM;
    char label[MESHUI_LABEL_BUF], age[8];

    tui_textn(0, r, COLS, "", at);
    tui_text(1, r, nd->fav ? "*" : " ", sel ? A_INV : A_HI);
    tui_textn(3, r, COLS - 24, meshui_node_label(nd->id, label, sizeof label), at);
    tui_textn(COLS - 20, r, 4, nd->tag, sel ? A_INV : A_DIM);
    if (!can_dm)
        tui_text(COLS - 15, r, "no key", sel ? A_INV : A_DIM);
    else if (nd->unread)
        tui_printf(COLS - 15, r, sel ? A_INV : A_HI, "%d new", nd->unread);
    meshui_age_text(nd->heard_ms, age, sizeof age);
    tui_textn(COLS - 6, r, 5, age, sel ? A_INV : A_DIM);
}

/* Run the contacts screen until the user goes back (or an app switch is
 * pending after a chat). Backspace deletes the last filter character, or
 * leaves when the filter is empty; ^d deletes the selected node after a
 * confirmation; a tap opens the chat like Enter. */
void meshui_contacts_view(void)
{
    ui_list_t l = { 0, 0, 0 };
    char filter[FILTER_MAX] = "";

    for (;;) {
        const mesh_proto_t *p = mesh_proto();
        int rows = ui_tall_rows(BODY_ROWS - 1);           /* the first body row is the column header / filter */
        int n = 0;
        int k;
        size_t filter_len;
        mesh_node_t *nd;

        for (int i = 0; i < mesh_node_count(); i++) {
            if (contact_listed(mesh_node_at(i), filter))
                order[n++] = (uint8_t)i;
        }
        qsort(order, (size_t)n, 1, by_contact);
        l.n = n;
        ui_list_fix(&l, rows);

        ui_frame("CONTACTS", "enter:message tab:save type:find ^d:del ^q:back");
        tui_textn(0, BODY_ROW, COLS, "", A_DIM);
        if (filter[0])
            tui_printf(1, BODY_ROW, A_HI, "find: %s", filter);
        else
            tui_text(3, BODY_ROW, "name", A_DIM);
        tui_text(COLS - 6, BODY_ROW, "heard", A_DIM);
        tui_tall(BODY_ROW + 1);
        for (int i = 0; i < rows && l.top + i < n; i++) {
            const mesh_node_t *row_node = mesh_node_at(order[l.top + i]);
            contacts_draw_row(row_node, BODY_ROW + 1 + i, l.top + i == l.sel, p && p->can_dm(row_node));
        }
        if (!n) {
            tui_text(2, BODY_ROW + 2, filter[0] ? "No contact matches." : "No contacts yet.", A_HI);
            if (!filter[0]) {
                tui_text(2, BODY_ROW + 3, "People appear here as soon as their node", A_DIM);
                tui_text(2, BODY_ROW + 4, "announces itself on the mesh.", A_DIM);
            }
        }
        ui_scrollbar(BODY_ROW + 1, rows, n, l.top);
        tui_tall(-1);

        k = in_get(CONTACTS_POLL_MS);
        if (k == K_NONE)
            continue;
        if (IS_BACK(k))
            return;
        if (ui_list_key(&l, k, rows))
            continue;
        filter_len = strlen(filter);
        if (k == K_BKSP) {
            if (!filter_len)
                return;
            filter[filter_len - 1] = 0;
            l.sel = 0;
            continue;
        }
        if (k == K_TOUCH) {                  /* a tap on a row acts like Enter on it */
            int row = ui_tall_hit(BODY_ROW + 1, in_ty);
            if (row < 0 || row >= rows || l.top + row >= n)
                continue;
            l.sel = l.top + row;
            k = K_ENTER;
        }
        nd = n ? mesh_node_at(order[l.sel]) : NULL;
        if (k == CHORD('d') && nd) {
            meshui_node_delete(nd->id);
        } else if (k == K_TAB && nd) {
            mesh_node_set_fav(nd, !nd->fav);
            ui_toast(nd->fav ? "saved in contacts" : "removed from saved contacts");
        } else if ((k == K_ENTER || k == K_OK) && nd) {
            if (p && p->can_dm(nd)) {
                meshui_chat((meshui_conv_t){ true, nd->id, 0 });
                if (sys_pending())
                    return;
            } else {
                ui_msg("MESSAGE",
                       "No key for this node yet.\nWait for its next announce, or ask it to send one.");
            }
        } else if (k > 0x20 && k < 0x7F && filter_len < sizeof filter - 1) {
            /* a printable character other than space: extend the filter */
            filter[filter_len] = (char)k;
            filter[filter_len + 1] = 0;
            l.sel = 0;
        }
    }
}
