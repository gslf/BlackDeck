/* BlackDeck - mesh core, internal header.
 *
 * Declarations shared between the files of the protocol-independent mesh core
 * (mesh.c and mesh_*.c). Nothing here is meant for the protocol modules or for
 * the applications: their interface is mesh/mesh.h.
 *
 *   mesh.c        lifecycle (init / restart / poll), status, small services, traceroute result
 *   mesh_cfg.c    region table, persistent settings, identity keys, file names
 *   mesh_nodes.c  node table and its file
 *   mesh_msgs.c   message store, unread counters, delivering / sending / deleting messages
 *   mesh_convs.c  index of the conversations in the store (message counts, newest message)
 *   mesh_log.c    message log file: replay at start, append, rewrite
 *   mesh_radio.c  transmit queue (listen-before-talk, duty cycle), airtime and channel statistics
 *   mesh_mqtt.c   MQTT gateway pump on top of mqtt.c
 *   mesh_demo.c   simulator only: a ready-made neighbourhood
 */
#ifndef BD_MESH_I_H
#define BD_MESH_I_H
#include "mesh/mesh.h"

/* Folder on the internal flash that holds every mesh file:
 *   mesh.cfg              settings (raw mesh_cfg_t)
 *   mt.nodes / mc.nodes   node table of each network (raw mesh_node_t array)
 *   mt.log   / mc.log     message log of each network (raw mesh_msg_t records, appended)
 *   mt.new   / mc.new     a message log being rewritten; takes the place of the .log when complete
 *   mc.ts                 MeshCore timestamp reservation (uint32_t) */
#define MESH_DIR "/int/mesh"

/* Room for a path built by mesh_file_path(). */
#define MESH_PATH_MAX 40

/* Values of the `what` argument of mesh_stat(). */
enum {
    MESH_STAT_RX,                            /* packets received */
    MESH_STAT_TX,                            /* packets transmitted */
    MESH_STAT_RX_ERR,                        /* receive errors */
    MESH_STAT_AIRTIME                        /* our airtime in the last hour, ms */
};

/* ---- mesh.c ---- */

/* Set the one-line state shown by the user interface (mesh_status()).
 * `text` must be a string literal or otherwise live forever. */
void mesh_set_status(const char *text);

/* ---- mesh_cfg.c ---- */

/* Read mesh.cfg into mcfg; when it is missing or from another version, create
 * and save the defaults (with a fresh identity seed). Always ends with mesh_cfg_fix(). */
void mesh_cfg_load(void);

/* Force every field of mcfg into its valid range and terminate its strings. */
void mesh_cfg_fix(void);

/* Derive mesh_self (key pairs, MAC, name) from mcfg.seed. */
void mesh_identity_init(void);

/* Build the name of a per-network file, "/int/mesh/<mt|mc>.<what>", in `buf`
 * (size `n`) for the running protocol. Returns `buf`. */
const char *mesh_file_path(const char *what, char *buf, size_t n);

/* ---- mesh_nodes.c ---- */

/* Forget every node in memory (the file is left alone). */
void mesh_nodes_clear(void);

/* Load the node table of the current network from its file. */
void mesh_nodes_load(void);

/* Write the node table to its file, if a network is running and something changed. */
void mesh_nodes_save(void);

/* Called from the periodic tick: save the table when it has unsaved changes
 * and the last save is old enough. */
void mesh_nodes_autosave(uint32_t now_ms);

/* ---- mesh_msgs.c ---- */

/* Allocate the in-memory message store (once). */
void mesh_msgs_init(void);

/* Forget every message in memory and reset the channel unread counters. */
void mesh_msgs_clear(void);

/* Put a message in the store as the newest one, making room first when the store is full
 * (see mesh_msgs.c for which message goes). The log file is not touched. */
void mesh_msgs_add(const mesh_msg_t *m);

/* ---- mesh_convs.c ---- */

/* Allocate the conversation index for a store of `cap` messages. False if there is no memory. */
bool mesh_convs_init(int cap);

/* Forget every conversation. */
void mesh_convs_clear(void);

/* True if messages a and b belong to the same conversation. */
bool mesh_conv_same(const mesh_msg_t *a, const mesh_msg_t *b);

/* Message m was just added to the store as the newest one. */
void mesh_conv_note_add(const mesh_msg_t *m);

/* Message m was just taken out of the store (its record is still readable). */
void mesh_conv_note_del(const mesh_msg_t *m);

/* Number of messages in the conversation that holds the most; 0 when the store is empty. */
int mesh_conv_biggest(void);

/* Number of messages in the conversation stored message m belongs to. */
int mesh_conv_size_of(const mesh_msg_t *m);

/* ---- mesh_log.c ---- */

/* Fill the store from the current network's log file, and shrink the file when it has grown too long. */
void mesh_log_load(void);

/* Append one message to the log file of the running network. */
void mesh_log_append(const mesh_msg_t *m);

/* Replace the log file with exactly the messages in memory (after a deletion, or to shrink it). */
void mesh_log_rewrite(void);

/* ---- mesh_radio.c ---- */

/* Radio settings in use, filled by the protocol module at (re)start.
 * mesh_airtime_ms() is computed from them. */
extern hal_lora_cfg_t mesh_radio;

/* Drop everything that is waiting to be transmitted. */
void mesh_txq_clear(void);

/* Called from the periodic tick: transmit the packet that is due first, if the
 * channel is free and the duty-cycle budget allows it. */
void mesh_tx_pump(uint32_t now_ms);

/* Account for a received packet of `len` bytes (packet counter, channel busy time). */
void mesh_rx_account(int len);

/* ---- mesh_mqtt.c ---- */

/* Keep the MQTT connection in the state the settings ask for and pump it.
 * Called on every mesh_poll(), also while the mesh is off. */
void mesh_mqtt_pump(uint32_t now_ms);

#endif
