/* BlackDeck - MESH app internals.
 *
 * The MESH app is the user interface of the LoRa mesh (Meshtastic or MeshCore,
 * whichever is selected in SETUP > Mesh radio). It is split by screen:
 *
 *   mesh_app.c       home screen: status banner and the list of conversations
 *   mesh_chat.c      one conversation (a channel or a direct chat)
 *   mesh_contacts.c  address book: the nodes a direct message can be sent to
 *   mesh_nodes.c     every node heard, with the per-node menu, info and trace route
 *   mesh_mapview.c   the nodes drawn on the shared vector map
 *   mesh_util.c      small helpers shared by the screens (labels, ages, distances, signal bars)
 *
 * This header declares what those files share. Everything here is private to
 * the app; the public entry point is app_mesh() (core/bd.h, mesh/mesh.h). */
#ifndef MESH_APP_I_H
#define MESH_APP_I_H

#include "apps/apps.h"
#include "hal/hal.h"
#include "mesh/mesh.h"
#include "apps/map/map.h"
#include "core/sys_i.h"

#define MESHUI_DEG2RAD 0.017453292f          /* pi / 180 */

/* Size of the buffer to pass to meshui_node_label(): "!%08x" plus the terminator fits with room to spare. */
#define MESHUI_LABEL_BUF 16

/* A conversation: either a direct chat with one node or a broadcast channel. */
typedef struct {
    bool     dm;                             /* true: direct messages with `peer`; false: channel `chan` */
    uint32_t peer;                           /* node id (direct chats only) */
    int      chan;                           /* channel index (channel conversations only) */
} meshui_conv_t;

/* ---- mesh_util.c ---- */
const char *meshui_node_label(uint32_t id, char *buf, size_t n);
void        meshui_age_text(uint32_t heard_ms, char *buf, size_t n);
bool        meshui_my_pos(float *lat, float *lon);
float       meshui_geo_dist(float la1, float lo1, float la2, float lo2, float *bearing);
void        meshui_dist_text(float km, char *buf, size_t n);
const char *meshui_kind_glyph(int kind);
int         meshui_signal_bars(const mesh_node_t *n);
void        meshui_bars_draw(int col, int row, int bars, color_t on, color_t off);
bool        meshui_in_conv(const mesh_msg_t *m, const meshui_conv_t *c);
bool        meshui_conv_delete(const meshui_conv_t *c);       /* asks first; true if deleted */
bool        meshui_node_delete(uint32_t id);                  /* asks first; true if deleted */

/* ---- the screens; each runs until the user goes back ---- */
void meshui_chat(meshui_conv_t c);           /* mesh_chat.c */
void meshui_contacts_view(void);             /* mesh_contacts.c */
void meshui_nodes_view(void);                /* mesh_nodes.c */
void meshui_map_view(uint32_t focus);        /* mesh_mapview.c; focus = node to centre on, 0 = our position */

#endif
