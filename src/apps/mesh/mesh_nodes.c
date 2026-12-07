/* BlackDeck - MESH app: the nodes screen.
 *
 * Lists every node heard on the mesh, most recently heard first, with its
 * signal, hop count, distance and age. Enter opens a menu for the selected
 * node: message it, show it on the map, show everything known about it, save
 * it as a contact, trace the route to it, delete it or delete all nodes. This
 * file also holds the two views reached from that menu: the node info box and
 * the trace route screen. */
#include "apps/mesh/mesh_app_i.h"

#define E7_TO_DEG_F     1e-7f                /* node positions are stored in degrees * 1e7 */
#define NODES_POLL_MS   2000                 /* redraw period of the list (ages, new nodes) */
#define TRACE_POLL_MS   1000                 /* redraw period of the trace screen (seconds counter) */
#define TRACE_TIMEOUT_S 60                   /* then the trace screen says "no answer" (and keeps waiting) */
#define TRACE_UNKNOWN   0xFFFFFFFFu          /* hop that did not identify itself */
#define BATT_POWERED    101                  /* batt_pct value meaning "on external power" */

/* Node table indexes in display order (kept out of the stack). */
static uint8_t order[MESH_NODES_MAX];

/* qsort() comparison of two node table indexes: most recently heard first. */
static int by_heard(const void *a, const void *b)
{
    const mesh_node_t *x = mesh_node_at(*(const uint8_t *)a);
    const mesh_node_t *y = mesh_node_at(*(const uint8_t *)b);
    uint32_t now = hal_ms();
    uint32_t age_x = now - x->heard_ms;
    uint32_t age_y = now - y->heard_ms;

    return age_x < age_y ? -1 : age_x > age_y;
}

/* Write into buf (size bytes) the telemetry node n broadcast about itself, as
 * extra lines for the info box: battery, channel utilisation, uptime and
 * environment sensors, each only if the node reported it. */
static void node_telemetry_text(const mesh_node_t *n, char *buf, int size)
{
    int p = 0;
    char age[8];

    meshui_age_text(n->telem_ms, age, sizeof age);
    p += snprintf(buf + p, size - p, "\nTelemetry (%s ago):", age);
    if (n->batt_pct == BATT_POWERED)
        p += snprintf(buf + p, size - p, " powered");
    else if (n->batt_pct != MESH_NA)
        p += snprintf(buf + p, size - p, " %d%%", n->batt_pct);
    if (n->batt_mv)
        p += snprintf(buf + p, size - p, " %d.%02dV", n->batt_mv / 1000, n->batt_mv / 10 % 100);
    if (n->chan_util != MESH_NA)
        p += snprintf(buf + p, size - p, " ch %d%%", n->chan_util);
    if (n->uptime_s)
        p += snprintf(buf + p, size - p, " up %uh", (unsigned)(n->uptime_s / 3600));
    if (n->temp_c10 != INT16_MIN)            /* INT16_MIN = no temperature reported */
        p += snprintf(buf + p, size - p, "\n%d.%d\xC2\xB0""C", n->temp_c10 / 10, abs(n->temp_c10) % 10);
    if (n->humidity != MESH_NA)
        p += snprintf(buf + p, size - p, " %d%% RH", n->humidity);
    if (n->press_hpa && p < size)
        snprintf(buf + p, size - p, " %d hPa", n->press_hpa);
}

/* Show a message box with everything known about node n: id, age, hops,
 * signal, position (with distance and bearing from us when we have a fix),
 * whether its key is known and its last telemetry. */
static void node_info(const mesh_node_t *n)
{
    char age[8], pos[48] = "unknown", dist[40] = "", telemetry[120] = "";
    float la, lo;

    meshui_age_text(n->heard_ms, age, sizeof age);
    if (n->has_pos) {
        snprintf(pos, sizeof pos, "%.5f, %.5f  %dm", n->lat_e7 * 1e-7, n->lon_e7 * 1e-7, n->alt_m);
        if (meshui_my_pos(&la, &lo)) {
            char dt[16];
            float bearing;
            float km = meshui_geo_dist(la, lo, n->lat_e7 * E7_TO_DEG_F, n->lon_e7 * E7_TO_DEG_F, &bearing);

            meshui_dist_text(km, dt, sizeof dt);
            snprintf(dist, sizeof dist, "\nDistance: %s at %03d\xC2\xB0", dt, (int)bearing);
        }
    }
    if (n->telem_ms)                         /* telemetry the node broadcast about itself */
        node_telemetry_text(n, telemetry, sizeof telemetry);
    ui_msg(n->name[0] ? n->name : "NODE",
           "Id: !%08x  %s\nHeard: %s ago, %d hop%s\nSignal: %d dBm, SNR %d dB\nPosition: %s%s\nKey: %s%s",
           (unsigned)n->id, n->tag, age, n->hops, n->hops == 1 ? "" : "s", n->rssi, n->snr, pos, dist,
           n->has_key ? "known" : "not yet", telemetry);
}

/* Draw the result of a finished traceroute t starting at screen row `row`:
 * the way out and then the way back, one line per link with the SNR the
 * receiving end measured (quarter dB units, INT8_MIN = unknown). */
static void trace_draw_route(const mesh_trace_t *t, int row)
{
    char label[MESHUI_LABEL_BUF], line[64];

    for (int dir = 0; dir < 2; dir++) {      /* 0 = way out, 1 = way back */
        int n = dir ? t->nb : t->nf;
        const uint32_t *hop = dir ? t->back : t->fwd;
        const int8_t *snr = dir ? t->snr_back : t->snr_fwd;

        if (dir && !t->nb && t->snr_back[0] == INT8_MIN)
            break;                           /* the way back was not recorded */
        tui_text(1, row++, dir ? "way back" : "way out", A_DIM);
        /* n intermediate hops, then the far end: the target on the way out, us on the way back */
        for (int i = 0; i <= n && row < BODY_ROW + BODY_ROWS; i++) {
            const char *who;

            if (i < n)
                who = hop[i] == TRACE_UNKNOWN ? "(unknown)" : meshui_node_label(hop[i], label, sizeof label);
            else
                who = dir ? "me" : meshui_node_label(t->to, label, sizeof label);
            if (snr[i] == INT8_MIN)
                snprintf(line, sizeof line, "\xE2\x86\x92 %.24s", who);
            else
                snprintf(line, sizeof line, "\xE2\x86\x92 %.24s  %d.%d dB", who, snr[i] / 4,
                         abs(snr[i]) % 4 * 25 / 10);
            tui_textn(3, row++, COLS - 4, line, A_NORM);
        }
    }
}

/* Show the last traceroute (mesh_trace) until the user leaves: a waiting
 * message with a seconds counter while the answer is on its way, then one
 * line per link, out and back. */
static void trace_view(void)
{
    for (;;) {
        const mesh_trace_t *t = &mesh_trace;
        char label[MESHUI_LABEL_BUF];
        int row = BODY_ROW + 1;
        int k;

        ui_frame("TRACE ROUTE", "^q:back");
        if (!t->to) {
            tui_text(2, row, "No trace yet: pick a node, then Trace route.", A_DIM);
        } else {
            tui_printf(1, BODY_ROW, A_HI, "to %.30s", meshui_node_label(t->to, label, sizeof label));
            if (!t->done) {
                uint32_t s = (hal_ms() - t->when_ms) / 1000;
                tui_printf(2, row + 1, A_NORM,
                           s < TRACE_TIMEOUT_S ? "waiting for the answer... %us" : "no answer after %us",
                           (unsigned)s);
                tui_text(2, row + 3, "Every node on the way adds itself; far", A_DIM);
                tui_text(2, row + 4, "nodes can take a minute to answer.", A_DIM);
            } else {
                trace_draw_route(t, row);
            }
        }
        k = in_get(TRACE_POLL_MS);
        if (k == K_NONE)
            continue;
        if (IS_BACK(k) || k == K_BKSP || k == K_ENTER || k == K_OK)
            return;
    }
}

/* Draw one row of the nodes list on screen row r: kind glyph, name, signal
 * bars, hops, distance from (la, lo) when have_pos and the node has a
 * position, unread count and age. `sel` highlights the row. */
static void nodes_draw_row(const mesh_node_t *nd, int r, bool sel, bool have_pos, float la, float lo)
{
    int at = sel ? A_INV : A_NORM;
    char label[20], age[8], dist[16] = "";
    color_t fg, bg;

    tui_textn(0, r, COLS, "", at);
    tui_text(1, r, meshui_kind_glyph(nd->kind), sel ? A_INV : A_HI);
    tui_textn(3, r, COLS - 30, meshui_node_label(nd->id, label, sizeof label), at);
    tui_colors(at, &fg, &bg);
    meshui_bars_draw(COLS - 26, r, meshui_signal_bars(nd), sel ? fg : T.hi, map_mix(bg, fg, 2));
    tui_printf(COLS - 20, r, at, "%d", nd->hops);
    if (have_pos && nd->has_pos) {
        float km = meshui_geo_dist(la, lo, nd->lat_e7 * E7_TO_DEG_F, nd->lon_e7 * E7_TO_DEG_F, NULL);
        meshui_dist_text(km, dist, sizeof dist);
    }
    tui_textn(COLS - 17, r, 9, dist, at);
    meshui_age_text(nd->heard_ms, age, sizeof age);
    tui_textn(COLS - 6, r, 5, age, sel ? A_INV : A_DIM);
    if (nd->unread)
        tui_printf(COLS - 9, r, sel ? A_INV : A_HI, "%d", nd->unread);
}

/* Ask which nodes to delete - all of them, or all but the saved contacts when
 * there are any - and, after a confirmation, delete them. */
static void nodes_delete_all(void)
{
    static const char *const items[] = { "All but saved contacts", "All nodes" };
    int total = mesh_node_count();
    int saved = 0;
    bool keep = false;

    for (int i = 0; i < total; i++)
        saved += mesh_node_at(i)->fav;
    if (saved) {
        int choice = ui_menu("DELETE NODES", items, ARRAY_N(items), 0);

        if (choice < 0)
            return;
        keep = choice == 0;
    }
    if (keep ? !ui_confirm("Delete every node that is not a saved contact (%d)?", total - saved)
             : !ui_confirm("Delete every node (%d)%s?", total, saved ? ", saved contacts too" : ""))
        return;
    int deleted = mesh_nodes_delete_all(keep);
    ui_toast("%d node%s deleted", deleted, deleted == 1 ? "" : "s");
}

/* Open the action menu for node nd and carry out the choice. The node is
 * looked up again by id afterwards because the table can change while the
 * menu is open. */
static void node_menu(mesh_node_t *nd)
{
    enum { M_MESSAGE, M_MAP, M_INFO, M_CONTACT, M_TRACE, M_DELETE, M_DELETE_ALL, M_COUNT };
    static const char *const names[M_COUNT] = {
        "Message", "Show on map", "Info", NULL, "Trace route", "Delete node", "Delete all nodes..."
    };
    const char *items[M_COUNT];
    int action[M_COUNT];                     /* what each menu row does: tracing is optional in a network */
    int n = 0;
    uint32_t id = nd->id;
    bool can_trace = mesh_proto() && mesh_proto()->trace;

    for (int a = 0; a < M_COUNT; a++) {
        if (a == M_TRACE && !can_trace)
            continue;
        items[n] = a == M_CONTACT ? (nd->fav ? "Remove from contacts" : "Save in contacts") : names[a];
        action[n++] = a;
    }
    int row = ui_menu(meshui_node_label(id, (char[MESHUI_LABEL_BUF]){ 0 }, MESHUI_LABEL_BUF), items, n, 0);
    int choice = row >= 0 ? action[row] : -1;

    nd = mesh_node_find(id);
    if (!nd)
        return;
    if (choice == M_MESSAGE) {
        if (mesh_proto() && mesh_proto()->can_dm(nd))
            meshui_chat((meshui_conv_t){ true, id, 0 });
        else
            ui_msg("MESSAGE",
                   "No key for this node yet.\nWait for its next announce, or ask it to send one.");
    } else if (choice == M_MAP) {
        meshui_map_view(id);
    } else if (choice == M_INFO) {
        node_info(nd);
    } else if (choice == M_CONTACT) {
        mesh_node_set_fav(nd, !nd->fav);
        ui_toast(nd->fav ? "saved in contacts" : "removed from contacts");
    } else if (choice == M_TRACE) {
        if (mesh_trace_start(id))
            trace_view();
        else
            ui_toast("cannot trace now (%s)",
                     mesh_trace.to && !mesh_trace.done ? "one is running" : mesh_status());
    } else if (choice == M_DELETE) {
        meshui_node_delete(id);
    } else if (choice == M_DELETE_ALL) {
        nodes_delete_all();
    }
}

/* Run the nodes screen until the user goes back.
 * Keys: enter node menu, m map centred on the selected node, t last trace
 * route, a announce ourselves now, d delete the selected node; a tap selects
 * a row. */
void meshui_nodes_view(void)
{
    ui_list_t l = { 0, 0, 0 };

    for (;;) {
        int rows = ui_tall_rows(BODY_ROWS - 1);           /* the first body row is the column header */
        int n = mesh_node_count();
        float la = 0, lo = 0;
        bool have_pos = meshui_my_pos(&la, &lo);
        mesh_node_t *nd;
        int k;

        for (int i = 0; i < n; i++)
            order[i] = (uint8_t)i;
        qsort(order, (size_t)n, 1, by_heard);
        l.n = n;
        ui_list_fix(&l, rows);

        ui_frame("NODES", "enter:menu m:map t:last trace a:announce d:del");
        tui_textn(0, BODY_ROW, COLS, "", A_DIM);
        tui_text(3, BODY_ROW, "name", A_DIM);
        tui_text(COLS - 26, BODY_ROW, "sig  hop", A_DIM);
        tui_text(COLS - 16, BODY_ROW, have_pos ? "dist" : "", A_DIM);
        tui_text(COLS - 6, BODY_ROW, "heard", A_DIM);
        tui_tall(BODY_ROW + 1);
        for (int i = 0; i < rows && l.top + i < n; i++) {
            const mesh_node_t *row_node = mesh_node_at(order[l.top + i]);
            nodes_draw_row(row_node, BODY_ROW + 1 + i, l.top + i == l.sel, have_pos, la, lo);
        }
        if (!n) {
            tui_text(2, BODY_ROW + 2, "No nodes heard yet.", A_HI);
            tui_text(2, BODY_ROW + 3, "They appear as soon as someone transmits.", A_DIM);
        }
        ui_scrollbar(BODY_ROW + 1, rows, n, l.top);
        tui_tall(-1);

        k = in_get(NODES_POLL_MS);
        if (k == K_NONE)
            continue;
        if (IS_BACK(k) || k == K_BKSP)
            return;
        if (ui_list_key(&l, k, rows))
            continue;
        nd = n ? mesh_node_at(order[l.sel]) : NULL;
        if (k == K_TOUCH) {
            int row = ui_tall_hit(BODY_ROW + 1, in_ty);
            if (row >= 0 && row < rows && l.top + row < n)
                l.sel = l.top + row;
            continue;
        }
        if (k == 'm') {
            meshui_map_view(nd ? nd->id : 0);
        } else if (k == 't') {
            trace_view();
        } else if (k == 'a') {
            if (mesh_proto()) {
                mesh_proto()->announce();
                ui_toast("announce queued");
            }
        } else if (k == 'd' && nd) {
            meshui_node_delete(nd->id);
        } else if ((k == K_ENTER || k == K_OK) && nd) {
            node_menu(nd);
        }
    }
}
