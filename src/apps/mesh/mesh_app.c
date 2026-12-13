/* BlackDeck - MESH: chats, nodes and a vector map for the LoRa mesh
 * (Meshtastic or MeshCore, whichever is selected in MESH > s).
 *
 * This file is the home screen of the app: a status banner (network, radio
 * state, frequency, packet counters) above the list of conversations - the
 * channels of the network, then every direct chat, then a "new message" row
 * that opens the contacts. From here the other screens are one key away:
 * contacts, nodes, map and the mesh settings page; d deletes the selected
 * conversation. */
#include "apps/mesh/mesh_app_i.h"

#define HOME_POLL_MS  1000                   /* redraw period: counters, status, new messages */
#define BANNER_ROWS   3                      /* two status lines and a separator above the list */

/* Direct chats listed although their node is not in the node table any more (deleted or recycled). */
#define HOME_ORPHANS_MAX 32

/* The conversations listed on the home screen (kept out of the stack). */
static meshui_conv_t convs[MESH_CHANS + MESH_NODES_MAX + HOME_ORPHANS_MAX];

/* Draw the status banner on screen rows `row` .. `row + 2`: the network name
 * and its state, then region, frequency, packet counters and airtime (or a
 * hint to open the settings when the mesh is not running), then a separator. */
static void banner(int row)
{
    const mesh_proto_t *p = mesh_proto();
    char line[80], freq[24] = "";
    uint32_t air_ms = mesh_stat(3);          /* our airtime in the last hour */
    const char *name;

    tui_textn(0, row, COLS, "", A_NORM);
    if (p)
        name = p->name;
    else if (mcfg.mode == MESH_MC)           /* selected but not running (e.g. no region set) */
        name = "MeshCore";
    else if (mcfg.mode == MESH_MT)
        name = "Meshtastic";
    else
        name = "Mesh";
    tui_text(1, row, name, A_HI);
    tui_printf(13, row, p ? A_NORM : A_HI, "%s", mesh_status());
    if (p) {
        hal_lora_cfg_t c;

        if (p->radio(&c)) {
            snprintf(freq, sizeof freq, "%u.%03u MHz SF%d", (unsigned)(c.freq_hz / 1000000u),
                     (unsigned)(c.freq_hz / 1000u % 1000u), c.sf);
        }
        snprintf(line, sizeof line, "%s  %s  rx %u tx %u  air %u.%us", mesh_regions[mcfg.region].name, freq,
                 (unsigned)mesh_stat(0), (unsigned)mesh_stat(1), (unsigned)(air_ms / 1000),
                 (unsigned)(air_ms / 100 % 10));
        tui_textn(1, row + 1, COLS - 2, line, A_DIM);
        if (p == &mesh_mt && mcfg.mqtt_on)
            tui_printf(COLS - 18, row, mesh_mqtt_up() ? A_HI : A_DIM, "MQTT %.12s", mesh_mqtt_status());
    } else {
        const char *hint = mcfg.mode == MESH_OFF ? "press s to choose a network and a region"
                                                 : "press s to open the mesh settings";

        tui_textn(1, row + 1, COLS - 2, hint, A_DIM);
    }
    tui_fill(0, row + 2, COLS, 1, CH_HLINE, A_DIM);
}

/* Fill convs[] with the conversations of network p: its channels, then a
 * direct chat for every node we exchanged a message with (or that has unread
 * messages), then the direct chats left behind by nodes that are no longer in
 * the node table. Returns how many there are. */
static int home_collect(const mesh_proto_t *p)
{
    uint32_t orphans[HOME_ORPHANS_MAX];
    int n_orphans;
    int n = 0;

    for (int i = 0; i < p->chan_count() && i < MESH_CHANS; i++) {
        if (p->chan_name(i)[0])              /* the phone can leave gaps between channel slots */
            convs[n++] = (meshui_conv_t){ false, 0, i };
    }
    for (int i = 0; i < mesh_node_count(); i++) {
        const mesh_node_t *nd = mesh_node_at(i);

        if (nd->unread || mesh_conv_count(nd->id, 0))
            convs[n++] = (meshui_conv_t){ true, nd->id, 0 };
    }
    n_orphans = mesh_dm_peers(orphans, HOME_ORPHANS_MAX);
    for (int i = 0; i < n_orphans; i++) {
        if (!mesh_node_find(orphans[i]))
            convs[n++] = (meshui_conv_t){ true, orphans[i], 0 };
    }
    return n;
}

/* Draw conversation c on screen row r: "#" and the channel name or "@" and the
 * node name, the text of its latest message and the unread count. p is the
 * running network; `sel` highlights the row. */
static void home_draw_conv(const mesh_proto_t *p, const meshui_conv_t *c, int r, bool sel)
{
    int at = sel ? A_INV : A_NORM;
    int unread;
    char label[MESHUI_LABEL_BUF], last[80] = "";
    const mesh_msg_t *newest = mesh_conv_last(c->dm ? c->peer : MESH_BROADCAST, c->chan);

    if (newest)
        bd_strlcpy(last, newest->text, sizeof last);
    if (c->dm) {
        const mesh_node_t *nd = mesh_node_find(c->peer);
        unread = nd ? nd->unread : 0;
        tui_text(1, r, "@", sel ? A_INV : A_HI);
        tui_textn(3, r, 14, meshui_node_label(c->peer, label, sizeof label), at);
    } else {
        unread = mesh_chan_unread(c->chan);
        const char *name = p->chan_name(c->chan);
        tui_text(1, r, "#", sel ? A_INV : A_HI);
        tui_textn(3, r, 14, name[0] == '#' ? name + 1 : name, at);
    }
    tui_textn(18, r, COLS - 23, last, sel ? A_INV : A_DIM);
    if (unread)
        tui_printf(COLS - 4, r, sel ? A_INV : A_HI, "%3d", unread);
}

/* The MESH app: run the home screen until the user goes back.
 * Keys: enter open the selected conversation, c contacts, n nodes, m map,
 * s mesh settings, a announce ourselves now, d delete the selected
 * conversation; a tap opens a row. */
void app_mesh(void)
{
    ui_list_t l = { 0, 0, 0 };

    for (;;) {
        const mesh_proto_t *p = mesh_proto();          /* NULL while the mesh is off */
        int rows = ui_tall_rows(BODY_ROWS - BANNER_ROWS);
        int n = p ? home_collect(p) : 0;
        int n_conv = n;                      /* the row after the conversations starts a new direct message */
        int k;

        if (p)
            n++;
        l.n = n;
        ui_list_fix(&l, rows);

        ui_frame("MESH", "enter:chat c:contacts n:nodes m:map s:setup d:del");
        banner(BODY_ROW);
        tui_tall(BODY_ROW + BANNER_ROWS);
        for (int i = 0; i < rows && l.top + i < n; i++) {
            bool sel = l.top + i == l.sel;
            int r = BODY_ROW + BANNER_ROWS + i;

            tui_textn(0, r, COLS, "", sel ? A_INV : A_NORM);
            if (l.top + i == n_conv) {
                tui_text(1, r, "+", sel ? A_INV : A_HI);
                tui_textn(3, r, COLS - 4, "New message...  (contacts)", sel ? A_INV : A_DIM);
                continue;
            }
            home_draw_conv(p, &convs[l.top + i], r, sel);
        }
        if (p && n < rows - 1) {             /* room left under the list: say how many nodes are around */
            tui_printf(1, BODY_ROW + BANNER_ROWS + n + 1, A_DIM, "%d node%s heard", mesh_node_count(),
                       mesh_node_count() == 1 ? "" : "s");
        }
        ui_scrollbar(BODY_ROW + BANNER_ROWS, rows, n, l.top);
        tui_tall(-1);

        k = in_get(HOME_POLL_MS);
        if (k == K_NONE)
            continue;
        if (IS_BACK(k) || k == K_BKSP)
            return;
        if (ui_list_key(&l, k, rows))
            continue;
        if (k == K_TOUCH) {                  /* a tap on a row acts like Enter on it */
            int row = ui_tall_hit(BODY_ROW + BANNER_ROWS, in_ty);
            if (row < 0 || row >= rows || l.top + row >= n)
                continue;
            l.sel = l.top + row;
            k = K_ENTER;
        }
        if ((k == K_ENTER || k == K_OK) && n) {
            if (l.sel == n_conv)
                meshui_contacts_view();
            else
                meshui_chat(convs[l.sel]);
        } else if (k == 'c') {
            meshui_contacts_view();
        } else if (k == 'n') {
            meshui_nodes_view();
        } else if (k == 'm') {
            meshui_map_view(0);
        } else if (k == 's') {
            settings_mesh();
            if (mesh_proto() != p)
                l = (ui_list_t){ 0 };        /* start at the new network's first channel */
        } else if (k == 'd') {
            if (l.sel < n_conv)
                meshui_conv_delete(&convs[l.sel]);
        } else if (k == 'a') {
            if (p) {
                p->announce();
                ui_toast("announce queued");
            } else {
                ui_toast("mesh is %s", mesh_status());
            }
        }
    }
}
