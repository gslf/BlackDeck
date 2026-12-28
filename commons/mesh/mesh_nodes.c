/* BlackDeck - mesh core: the node table.
 *
 * Every node heard on the current network, in the order it was first heard.
 * The protocol modules create and update the entries; the MESH app lists them.
 * The table is saved to /int/mesh/<mt|mc>.nodes as a raw array of mesh_node_t,
 * a couple of minutes after the last change and whenever the mesh is stopped. */
#include "mesh/mesh_i.h"

/* Unsaved changes are written out this long after the previous save. */
#define NODES_SAVE_EVERY_MS 120000u

/* A node loaded from the file is shown as last heard this long ago. */
#define NODES_LOADED_AGE_MS (24u * 3600u * 1000u)

/* Limits of the radio figures stored for a node. */
enum {
    RSSI_MIN = -200, RSSI_MAX = 20,          /* dBm */
    SNR_MIN  = -40,  SNR_MAX  = 40,          /* dB */
    NODE_HOPS_MAX = 15
};

static mesh_node_t nodes[MESH_NODES_MAX];
static int n_nodes;
static bool nodes_dirty;                     /* the table differs from the file */
static uint32_t nodes_saved_ms;              /* hal_ms() of the last save */

/* Number of nodes in the table. */
int mesh_node_count(void)
{
    return n_nodes;
}

/* Node by index (0 = first heard), NULL when out of range. */
mesh_node_t *mesh_node_at(int i)
{
    return i >= 0 && i < n_nodes ? &nodes[i] : NULL;
}

/* Node by id, NULL when it is not in the table. */
mesh_node_t *mesh_node_find(uint32_t id)
{
    for (int i = 0; i < n_nodes; i++) {
        if (nodes[i].id == id)
            return &nodes[i];
    }
    return NULL;
}

/* Node by id, created when it is not in the table yet; never NULL. A new entry
 * is blank (telemetry unknown) and stamped as heard now. When the table is full
 * the entry not heard for the longest time is reused. */
mesh_node_t *mesh_node_get(uint32_t id)
{
    mesh_node_t *n = mesh_node_find(id);
    if (n)
        return n;

    if (n_nodes < MESH_NODES_MAX) {
        n = &nodes[n_nodes++];
    } else {                                 /* full: recycle the one not heard for the longest time */
        uint32_t now = hal_ms();
        uint32_t worst = 0;
        n = NULL;
        /* first pass skips the saved contacts: they are recycled only if nothing else is left */
        for (int pass = 0; pass < 2 && !n; pass++) {
            for (int i = 0; i < n_nodes; i++) {
                uint32_t age = now - nodes[i].heard_ms;
                if ((pass || !nodes[i].fav) && age >= worst) {
                    worst = age;
                    n = &nodes[i];
                }
            }
        }
    }

    memset(n, 0, sizeof *n);
    n->batt_pct = n->chan_util = n->air_util = n->humidity = MESH_NA;
    n->temp_c10 = INT16_MIN;                 /* "unknown" for the temperature */
    n->id = id;
    n->heard_ms = hal_ms();
    nodes_dirty = true;
    return n;
}

/* Save (`fav` true) or unsave a node as a contact. */
void mesh_node_set_fav(mesh_node_t *n, bool fav)
{
    if (!n || n->fav == fav)
        return;
    n->fav = fav;
    nodes_dirty = true;
}

/* A packet from this node was just received: record signal strength (dBm),
 * signal to noise ratio (dB) and the number of hops it travelled, and stamp
 * the time. */
void mesh_node_heard(mesh_node_t *n, int rssi, int snr_db, int hops)
{
    if (!n)
        return;
    n->rssi = (int16_t)CLAMP(rssi, RSSI_MIN, RSSI_MAX);
    n->snr = (int8_t)CLAMP(snr_db, SNR_MIN, SNR_MAX);
    n->hops = (uint8_t)CLAMP(hops, 0, NODE_HOPS_MAX);
    n->heard_ms = hal_ms();
    nodes_dirty = true;
}

/* Take the node at index i out of the table: tell the protocol module while
 * the entry is still there, then close the gap so the rest keeps its order. */
static void node_remove_at(int i)
{
    const mesh_proto_t *proto = mesh_proto();

    if (proto && proto->node_removed)
        proto->node_removed(nodes[i].id);
    memmove(&nodes[i], &nodes[i + 1], (size_t)(n_nodes - 1 - i) * sizeof nodes[0]);
    n_nodes--;
    nodes_dirty = true;
}

/* Delete node `id` on the user's request and save the table at once. False
 * when it is not in the table. Pointers into the table and indexes obtained
 * before the call are stale afterwards. */
bool mesh_node_delete(uint32_t id)
{
    mesh_node_t *n = mesh_node_find(id);

    if (!n)
        return false;
    node_remove_at((int)(n - nodes));
    mesh_nodes_save();
    return true;
}

/* Delete every node, or with `keep_contacts` every node that is not a saved
 * contact, and save the table. Returns how many were deleted. */
int mesh_nodes_delete_all(bool keep_contacts)
{
    int deleted = 0;

    for (int i = n_nodes - 1; i >= 0; i--) { /* backwards: removing leaves the ones still to visit in place */
        if (keep_contacts && nodes[i].fav)
            continue;
        node_remove_at(i);
        deleted++;
    }
    mesh_nodes_save();
    return deleted;
}

/* Forget every node in memory. */
void mesh_nodes_clear(void)
{
    n_nodes = 0;
}

/* Write the table to the current network's file, if a network is running and
 * something changed since the last save. */
void mesh_nodes_save(void)
{
    char path[MESH_PATH_MAX];

    if (!mesh_proto() || !nodes_dirty)
        return;
    fs_mkdir(MESH_DIR);
    fs_write_all(mesh_file_path("nodes", path, sizeof path), nodes, (size_t)n_nodes * sizeof nodes[0]);
    nodes_dirty = false;
    nodes_saved_ms = hal_ms();
}

/* Save the table when it has unsaved changes and the last save is old enough. */
void mesh_nodes_autosave(uint32_t now_ms)
{
    if (nodes_dirty && now_ms - nodes_saved_ms > NODES_SAVE_EVERY_MS)
        mesh_nodes_save();
}

/* Replace the table with the content of the current network's file. A file
 * whose size is not a whole number of entries is ignored. */
void mesh_nodes_load(void)
{
    char path[MESH_PATH_MAX];
    size_t len = 0;

    n_nodes = 0;
    char *data = fs_read_all(mesh_file_path("nodes", path, sizeof path), &len, sizeof nodes);
    if (data && len % sizeof nodes[0] == 0) {
        n_nodes = (int)(len / sizeof nodes[0]);
        memcpy(nodes, data, len);
        /* a stored node was last heard "long ago", and nothing in it is trusted blindly */
        for (int i = 0; i < n_nodes; i++) {
            nodes[i].name[sizeof nodes[i].name - 1] = 0;
            nodes[i].tag[sizeof nodes[i].tag - 1] = 0;
            nodes[i].heard_ms = hal_ms() - NODES_LOADED_AGE_MS;
            nodes[i].proto[0] = nodes[i].proto[1] = 0;   /* protocol scratch does not survive a restart */
            nodes[i].fav = nodes[i].fav == 1;
        }
    }
    free(data);
    nodes_dirty = false;
}
