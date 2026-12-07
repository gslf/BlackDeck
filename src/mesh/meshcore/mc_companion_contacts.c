/* BlackDeck - MeshCore module, phone app link: the contact list.
 *
 * The app's contacts are the nodes of the core's node table whose public key
 * we know (everything that sent an advert), with the route kept in the peer
 * table. Nothing is stored twice:
 *
 *   contact field           where it lives
 *   public key, name        mesh_node_t.key, .name
 *   type                    mesh_node_t.kind (chat, repeater, room server, sensor)
 *   flags bit 0 (favourite) mesh_node_t.fav (a saved contact on the device)
 *   out path                mc_peer_t.path_len / .path, 0xFF = unknown (flood)
 *   last advert             mesh_node_t.proto[0] (the node's own clock)
 *   position                mesh_node_t.lat_e7 / lon_e7 (frames carry degrees * 1e6)
 *   last modified           when the node was last heard, by our clock
 *
 * A contact removed by the app is deleted from the node table (its chat stays on
 * the device); when the node advertises again it is a new node and the app is
 * told about a new contact - the behaviour of a stock companion radio with
 * automatic adding of contacts. A node deleted on the device is reported to the
 * app as a deleted contact.
 *
 * CONTACT frame (MyMesh::writeContactRespFrame / updateContactFromFrame):
 *   code pub[32] type flags out_path_len out_path[64] name[32] last_advert[4] lat[4] lon[4] lastmod[4]
 */
#include "mesh/meshcore/mc_companion_i.h"

#define MC_COMP_ITER_BURST  16               /* contacts sent per tick at most */
#define MC_POS_E7_PER_E6    10               /* node table: degrees * 1e7, frames: degrees * 1e6 */
#define MC_LAT_LIMIT_E6     90000000
#define MC_LON_LIMIT_E6     180000000

/* offsets in a CONTACT frame */
enum {
    CF_KEY = 1,
    CF_TYPE = CF_KEY + MC_PUB_LEN,
    CF_FLAGS,
    CF_PATH_LEN,
    CF_PATH,
    CF_NAME = CF_PATH + MC_MAX_PATH,
    CF_ADVERT = CF_NAME + MC_COMP_NAME,
    CF_LAT = CF_ADVERT + 4,
    CF_LON = CF_LAT + 4,
    CF_LASTMOD = CF_LON + 4
};

/* True if the node is a contact for the app: its public key is known. */
bool mc_comp_listed(const mesh_node_t *nd)
{
    return nd && nd->has_key;
}

/* The contact whose public key starts with the n bytes at key, NULL if none. */
mesh_node_t *mc_comp_contact(const uint8_t *key, int n)
{
    int cnt = mesh_node_count();
    for (int i = 0; i < cnt; i++) {
        mesh_node_t *nd = mesh_node_at(i);
        if (mc_comp_listed(nd) && !memcmp(nd->key, key, (size_t)n))
            return nd;
    }
    return NULL;
}

/* "Last modified" of a contact, unix time by our clock: when it was last heard.
 * Without any clock, the timestamp of its last advert. */
static uint32_t mc_comp_lastmod(const mesh_node_t *nd)
{
    uint32_t now = mc_time(), age = (hal_ms() - nd->heard_ms) / 1000;
    if (!now)
        return nd->proto[0];
    return now > age ? now - age : 1;
}

/* Build the CONTACT frame of a node at f (MC_COMP_CONTACT_LEN bytes) with the
 * given frame code. Returns its "last modified" time. */
static uint32_t mc_comp_contact_frame(uint8_t code, const mesh_node_t *nd, uint8_t *f)
{
    static const uint8_t type_of[] = { MC_ADV_TYPE_CHAT, MC_ADV_TYPE_REPEATER, MC_ADV_TYPE_ROOM,
                                       MC_ADV_TYPE_SENSOR };     /* indexed by NODE_* */
    uint32_t lastmod = mc_comp_lastmod(nd);
    memset(f, 0, MC_COMP_CONTACT_LEN);
    f[0] = code;
    memcpy(f + CF_KEY, nd->key, MC_PUB_LEN);
    f[CF_TYPE] = nd->kind < sizeof type_of ? type_of[nd->kind] : MC_ADV_TYPE_CHAT;
    f[CF_FLAGS] = nd->fav ? MC_COMP_FLAG_FAV : 0;
    f[CF_PATH_LEN] = MC_COMP_NO_PATH;
    const mc_peer_t *p = mc_peer_peek(nd->key);              /* listing a contact is not a use */
    if (p && p->path_len != MC_PATH_UNKNOWN) {
        f[CF_PATH_LEN] = p->path_len;
        memcpy(f + CF_PATH, p->path, (size_t)mc_path_bytes(p->path_len));
    }
    memcpy(f + CF_NAME, nd->name, MIN(strlen(nd->name), (size_t)MC_COMP_NAME - 1));
    mc_wr32le(f + CF_ADVERT, nd->proto[0]);
    if (nd->has_pos) {
        mc_wr32le(f + CF_LAT, (uint32_t)(nd->lat_e7 / MC_POS_E7_PER_E6));
        mc_wr32le(f + CF_LON, (uint32_t)(nd->lon_e7 / MC_POS_E7_PER_E6));
    }
    mc_wr32le(f + CF_LASTMOD, lastmod);
    return lastmod;
}

/* ------------------------------------------------------------ list sync */

/* GET_CONTACTS [since]: answer with the number of contacts and start sending
 * them (those modified after `since`) from the tick. */
void mc_comp_cmd_get_contacts(const uint8_t *cmd, int len)
{
    uint8_t f[5] = { MC_RESP_CONTACTS_START };
    uint32_t count = 0;
    if (mc_comp.iter_on) {
        mc_comp_err(MC_ERR_BAD_STATE);
        return;
    }
    for (int i = 0; i < mesh_node_count(); i++) {
        if (mc_comp_listed(mesh_node_at(i)))
            count++;
    }
    mc_wr32le(f + 1, count);                 /* all of them, not only the ones after `since` */
    mc_comp_out(f, sizeof f);
    mc_comp.iter_on = 1;
    mc_comp.iter_pos = 0;
    mc_comp.iter_since = len >= 5 ? mc_rd32le(cmd + 1) : 0;
    mc_comp.iter_lastmod = 0;
}

/* Continue a running contact list: send contacts while the link takes them
 * (never behind queued frames, so the queue stays free for answers), then the
 * END_OF_CONTACTS frame with the newest modification time, which the app
 * passes as `since` the next time. */
void mc_comp_contacts_step(void)
{
    uint8_t f[MC_COMP_CONTACT_LEN];
    for (int n = 0; n < MC_COMP_ITER_BURST && mc_comp.iter_on && !mc_comp.out_n; n++) {
        if (mc_comp.iter_pos >= mesh_node_count()) {
            f[0] = MC_RESP_END_OF_CONTACTS;
            mc_wr32le(f + 1, mc_comp.iter_lastmod);
            mc_comp_out(f, 5);
            mc_comp.iter_on = 0;
            return;
        }
        const mesh_node_t *nd = mesh_node_at(mc_comp.iter_pos++);
        if (!mc_comp_listed(nd))
            continue;
        uint32_t lastmod = mc_comp_contact_frame(MC_RESP_CONTACT, nd, f);
        if (lastmod <= mc_comp.iter_since)
            continue;
        mc_comp.iter_lastmod = MAX(mc_comp.iter_lastmod, lastmod);
        mc_comp_out(f, sizeof f);
    }
}

/* GET_CONTACT_BY_KEY pub[32]: one contact. */
void mc_comp_cmd_get_contact(const uint8_t *cmd, int len)
{
    uint8_t f[MC_COMP_CONTACT_LEN];
    const mesh_node_t *nd = mc_comp_contact(cmd + 1, MC_PUB_LEN);
    (void)len;
    if (!nd) {
        mc_comp_err(MC_ERR_NOT_FOUND);
        return;
    }
    mc_comp_contact_frame(MC_RESP_CONTACT, nd, f);
    mc_comp_out(f, sizeof f);
}

/* An advert was accepted from nd (called by mc_advert.c). The app gets the
 * whole contact when it does not have it yet, else just the key: it then
 * fetches the changes itself. */
void mc_comp_advert(mesh_node_t *nd, bool is_new)
{
    uint8_t f[MC_COMP_CONTACT_LEN];
    if (!mc_comp.up || !mc_comp.started)
        return;
    if (!is_new) {
        mc_comp_push_key(MC_PUSH_ADVERT, nd->key);
        return;
    }
    mc_comp_contact_frame(MC_PUSH_NEW_ADVERT, nd, f);
    mc_comp_out(f, sizeof f);
}

/* The route to the node with this key changed (called by mc_direct.c). */
void mc_comp_path(const uint8_t key[32])
{
    mc_comp_push_key(MC_PUSH_PATH_UPDATED, key);
}

/* ------------------------------------------------------- changes by the app */

/* ADD_UPDATE_CONTACT: the app adds a contact (e.g. scanned from a QR code) or
 * changes one: name, type, favourite flag, position, route. The node id is
 * the first four key bytes, so a key that collides with another node's id, or
 * our own key, cannot be stored. */
void mc_comp_cmd_add_contact(const uint8_t *cmd, int len)
{
    const uint8_t *key = cmd + CF_KEY;
    uint32_t id = mc_rd32be(key);
    if (id == 0 || id == MESH_BROADCAST || !memcmp(key, mesh_self.ed_pub, MC_PUB_LEN)) {
        mc_comp_err(MC_ERR_ILLEGAL_ARG);
        return;
    }
    mesh_node_t *nd = mesh_node_find(id);
    if (nd && nd->has_key && memcmp(nd->key, key, MC_PUB_LEN)) {
        mc_comp_err(MC_ERR_TABLE_FULL);
        return;
    }
    bool fresh = !nd || !nd->has_key;
    if (!nd)
        nd = mesh_node_get(id);
    memcpy(nd->key, key, MC_PUB_LEN);
    nd->has_key = 1;
    if (fresh) {
        static const char hex[] = "0123456789ABCDEF";
        nd->proto[0] = mc_rd32le(cmd + CF_ADVERT);              /* older adverts of the node are replays */
        nd->tag[0] = hex[key[0] >> 4];       /* short tag: the first two key bytes, as for an advert */
        nd->tag[1] = hex[key[0] & 15];
        nd->tag[2] = hex[key[1] >> 4];
        nd->tag[3] = hex[key[1] & 15];
        nd->tag[4] = 0;
    }
    if (cmd[CF_NAME])
        mc_copy_text(nd->name, sizeof nd->name, (const char *)cmd + CF_NAME, MC_COMP_NAME - 1);
    switch (cmd[CF_TYPE]) {
    case MC_ADV_TYPE_REPEATER:
        nd->kind = NODE_REPEATER;
        break;
    case MC_ADV_TYPE_ROOM:
        nd->kind = NODE_ROOM;
        break;
    case MC_ADV_TYPE_SENSOR:
        nd->kind = NODE_SENSOR;
        break;
    default:
        nd->kind = NODE_CHAT;
        break;
    }
    if (len >= CF_LON + 4) {                 /* optional position; 0, 0 = none */
        int32_t lat = (int32_t)mc_rd32le(cmd + CF_LAT), lon = (int32_t)mc_rd32le(cmd + CF_LON);
        bool valid = lat >= -MC_LAT_LIMIT_E6 && lat <= MC_LAT_LIMIT_E6 && lon >= -MC_LON_LIMIT_E6 &&
                     lon <= MC_LON_LIMIT_E6;
        if ((lat || lon) && valid) {
            nd->lat_e7 = lat * MC_POS_E7_PER_E6;
            nd->lon_e7 = lon * MC_POS_E7_PER_E6;
            nd->has_pos = 1;
        }
    }
    /* a route given by the app replaces ours; "unknown" leaves what we learned alone (RESET_PATH forgets) */
    uint8_t pl = cmd[CF_PATH_LEN];
    if (pl != MC_COMP_NO_PATH && mc_path_len_ok(pl)) {
        mc_peer_t *p = mc_peer_get(key);
        if (p) {
            p->path_len = pl;
            memcpy(p->path, cmd + CF_PATH, (size_t)mc_path_bytes(pl));
        }
    }
    mesh_node_set_fav(nd, (cmd[CF_FLAGS] & MC_COMP_FLAG_FAV) != 0);
    mc_comp_ok();
}

/* REMOVE_CONTACT pub[32]: delete the node from the node table (the core calls
 * back through mc_comp_node_removed, which stays silent: the app knows). */
void mc_comp_cmd_remove_contact(const uint8_t *cmd, int len)
{
    const mesh_node_t *nd = mc_comp_contact(cmd + 1, MC_PUB_LEN);
    (void)len;
    if (!nd) {
        mc_comp_err(MC_ERR_NOT_FOUND);
        return;
    }
    mc_comp.removing = 1;
    bool ok = mesh_node_delete(nd->id);
    mc_comp.removing = 0;
    if (ok)
        mc_comp_ok();
    else
        mc_comp_err(MC_ERR_NOT_FOUND);
}

/* Node nd is about to leave the node table (called from mc.c, whoever deletes
 * it). The entries after it move down one place, so a contact list being sent
 * steps back with them; a deletion made on the device is pushed to the app. */
void mc_comp_node_removed(const mesh_node_t *nd)
{
    for (int i = 0; mc_comp.iter_on && i < mc_comp.iter_pos; i++) {
        if (mesh_node_at(i) == nd) {
            mc_comp.iter_pos--;
            break;
        }
    }
    if (!mc_comp.removing)
        mc_comp_push_key(MC_PUSH_CONTACT_DELETED, nd->key);
}

/* RESET_PATH pub[32]: forget the route to a contact; the next message floods. */
void mc_comp_cmd_reset_path(const uint8_t *cmd, int len)
{
    const mesh_node_t *nd = mc_comp_contact(cmd + 1, MC_PUB_LEN);
    (void)len;
    if (!nd) {
        mc_comp_err(MC_ERR_NOT_FOUND);
        return;
    }
    mc_peer_t *p = mc_peer_peek(nd->key);
    if (p)
        p->path_len = MC_PATH_UNKNOWN;
    mc_comp_ok();
}
