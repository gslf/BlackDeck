/* BlackDeck - mesh networking: the public interface.
 *
 * One LoRa radio, one network at a time: Meshtastic (src/mesh/meshtastic) or
 * MeshCore (src/mesh/meshcore). The mesh core (mesh.c and mesh_*.c in this
 * folder) owns the radio, the node list, the message store and the transmit
 * queue; a protocol module only turns packets into calls on this header and
 * back. Everything here is portable and runs in the main task (mesh_poll() is
 * called from the input loop).
 *
 * The header has three audiences:
 *   - the protocol modules: they implement mesh_proto_t and use the node table
 *     and the "services for the protocol modules";
 *   - the applications (MESH app, SETUP > Mesh page, map): they read the
 *     settings, the nodes and the messages and use the "for the rest of the
 *     firmware" calls;
 *   - the firmware core: mesh_init() at boot, mesh_poll() from the input loop.
 *
 * mesh_cfg_t and mesh_node_t are written to flash as raw structs: changing
 * their layout changes the file format (see CFG_MAGIC in mesh_cfg.c). */
#ifndef BD_MESH_H
#define BD_MESH_H
#include "core/bd.h"
#include "hal/hal.h"

#define MESH_BROADCAST 0xFFFFFFFFu           /* destination of a channel message */
#define MESH_TEXT_MAX  200                   /* longest message text, bytes (without the terminator) */
#define MESH_PKT_MAX   255                   /* longest LoRa packet */
#define MESH_NODES_MAX 96                    /* size of the node table */
#define MESH_CHANS     4                     /* channels per network */

/* Which network is selected (mesh_cfg_t.mode): none, Meshtastic, MeshCore. */
enum { MESH_OFF, MESH_MT, MESH_MC };

/* ---- regions (legal band, duty cycle, power) ---- */
typedef struct {
    const char *name;                        /* shown in SETUP */
    uint32_t f_lo, f_hi;                     /* band limits, Hz */
    uint8_t duty_pct;                        /* percent of an hour we may transmit; 100 = no limit */
    int8_t max_dbm;                          /* highest legal power */
} mesh_region_t;
extern const mesh_region_t mesh_regions[];   /* [0] = "UNSET": never transmit */
extern const int mesh_n_regions;             /* number of entries in mesh_regions */

/* ---- persistent settings (/int/mesh/mesh.cfg) ---- */
typedef struct {
    uint32_t magic;                          /* file format marker */
    uint8_t  mode;                           /* MESH_* */
    uint8_t  region;                         /* index in mesh_regions */
    int8_t   power_dbm;                      /* requested; clamped to region and radio (22) */
    uint8_t  share_pos;                      /* send our GPS position */
    uint8_t  hop_limit;                      /* 1..7 */
    uint8_t  mt_preset;                      /* Meshtastic modem preset index */
    uint8_t  mt_nchan, mc_nchan;             /* channels in use on each network, 1..MESH_CHANS */
    uint8_t  seed[32];                       /* identity seed (random, generated once) */
    struct {
        char name[12];
        uint8_t psk[32];                     /* channel key */
        uint8_t psk_len;                     /* 0 (none), 1 (shorthand for the default key), 16 or 32 */
    } mt_chan[MESH_CHANS];                   /* Meshtastic channels; [0] = primary */
    struct {
        char name[24];
        uint8_t key[16];                     /* channel secret */
    } mc_chan[MESH_CHANS];                   /* MeshCore channels; [0] = Public */
    uint32_t mc_freq_hz, mc_bw_hz;           /* MeshCore radio settings */
    uint8_t  mc_sf, mc_cr;                   /* cr = 5..8 */
    char     short_name[5];                  /* Meshtastic short name */
    uint8_t  telemetry;                      /* broadcast our battery / airtime figures */
    uint8_t  mqtt_on;                        /* Meshtastic MQTT gateway over WiFi */
    uint8_t  mqtt_up, mqtt_down;             /* radio -> broker; broker -> radio (rebroadcast on LoRa) */
    char     mqtt_host[48];                  /* host[:port], default mqtt.meshtastic.org */
    char     mqtt_user[24], mqtt_pass[24];   /* broker login */
    char     mqtt_root[16];                  /* topic root, default "msh" */
} mesh_cfg_t;
/* the settings in use; edit, then mesh_cfg_save() + mesh_restart() */
extern mesh_cfg_t mcfg;
void mesh_cfg_save(void);                    /* write mcfg to flash */

/* ---- our identity (derived from mcfg.seed at start) ---- */
typedef struct {
    uint8_t ed_pub[32], ed_prv[64];          /* Ed25519 (MeshCore identity) */
    uint8_t x_pub[32], x_prv[32];            /* X25519 (Meshtastic PKI) */
    uint8_t mac[6];                          /* device MAC */
    const char *name;                        /* cfg.devname */
} mesh_self_t;
extern mesh_self_t mesh_self;

/* ---- nodes ---- */

/* What a node is (mesh_node_t.kind). */
enum { NODE_CHAT, NODE_REPEATER, NODE_ROOM, NODE_SENSOR };

/* One entry of the node table; stored in /int/mesh/<mt|mc>.nodes. */
typedef struct {
    /* MT: node number. MC: first 4 bytes of the public key, big-endian */
    uint32_t id;
    char     name[32], tag[5];               /* long name, short tag */
    uint8_t  key[32];                        /* public key (MC Ed25519 / MT X25519) */
    uint8_t  has_key, has_pos, kind, hops;   /* key / position known; NODE_*; hops away when last heard */
    /* saved contact: listed first, never recycled when the table is full */
    uint8_t  fav;
    int32_t  lat_e7, lon_e7;                 /* degrees * 1e7 */
    int16_t  alt_m, rssi;                    /* altitude, m; signal strength when last heard, dBm */
    int8_t   snr;                            /* dB */
    uint8_t  unread;                         /* unread direct messages from this node */
    uint32_t heard_ms;                       /* hal_ms() when last heard */
    /* scratch for the protocol module (e.g. path/route state index) */
    uint32_t proto[2];

    /* telemetry heard from the node; MESH_NA where unknown */
    uint8_t  batt_pct;                       /* 0..100, 101 = powered */
    uint8_t  chan_util, air_util;            /* percent */
    uint8_t  humidity;                       /* percent */
    uint16_t batt_mv;
    int16_t  temp_c10;                       /* 0.1 degree C; INT16_MIN where unknown */
    uint16_t press_hpa;
    uint32_t uptime_s;
    uint32_t telem_ms;                       /* hal_ms() of the last telemetry, 0 = never */
} mesh_node_t;
#define MESH_NA 0xFF                         /* "unknown" in the uint8_t telemetry fields */

int          mesh_node_count(void);          /* nodes in the table */
mesh_node_t *mesh_node_at(int i);            /* by index, in order of first contact; NULL when out of range */
mesh_node_t *mesh_node_find(uint32_t id);    /* by id; NULL when unknown */
mesh_node_t *mesh_node_get(uint32_t id);     /* find or create (evicts the stalest when full); never NULL */
void         mesh_node_heard(mesh_node_t *n, int rssi, int snr_db, int hops);   /* stamps heard_ms */
void         mesh_node_set_fav(mesh_node_t *n, bool fav);   /* save / unsave as a contact (persisted) */
/* Remove a node from the table and save the table at once; false when the id is unknown. The entries
 * after it move down one place, so every mesh_node_t pointer and index obtained earlier is stale.
 * The protocol module is told through mesh_proto_t.node_removed. The node's direct chat is kept. */
bool         mesh_node_delete(uint32_t id);
/* Remove every node (with keep_contacts: every node that is not a saved contact) the same way.
 * Returns how many were removed. */
int          mesh_nodes_delete_all(bool keep_contacts);

/* ---- messages ---- */

/* Bits of mesh_msg_t.flags: sent by us; delivery confirmed; delivery failed; direct message. */
enum { MSG_OUT = 1, MSG_ACKED = 2, MSG_FAILED = 4, MSG_DM = 8 };

/* Messages kept in memory (and shown by the MESH app), all conversations together. When the store
 * is full the oldest message of the conversation that holds the most messages makes room. */
#define MESH_MSGS_MAX 1500

/* A text message; appended to /int/mesh/<mt|mc>.log as it is. */
typedef struct {
    uint32_t id;                             /* protocol packet id (0 if none) */
    uint32_t from, to;                       /* to = MESH_BROADCAST for channel messages */
    uint32_t time;                           /* unix time, 0 if unknown */
    uint8_t  chan, flags;                    /* channel index; MSG_* */
    /* display name when `from` is not a known node (MC channel messages) */
    char     sender[24];
    char     text[MESH_TEXT_MAX + 1];        /* UTF-8 */
} mesh_msg_t;
void mesh_deliver(const mesh_msg_t *m);      /* a text arrived: store, count unread, notify */
void mesh_acked(uint32_t msg_id, bool ok);   /* an outgoing message was confirmed / gave up */

/* ---- services for the protocol modules ---- */
/* queue for transmission after delay (+ listen-before-talk) */
bool     mesh_tx(const uint8_t *pkt, int len, int delay_ms);
uint32_t mesh_now(void);                     /* unix time, 0 if the clock is not set */
bool     mesh_my_pos(int32_t *lat_e7, int32_t *lon_e7, int *alt_m);   /* GPS fix and sharing enabled */
void     mesh_random(uint8_t *buf, size_t n);                  /* n random bytes */
uint32_t mesh_airtime_ms(int len);           /* time on air of a packet with the current radio settings */
int      mesh_batt_pct(void);                /* our battery 0..100, -1 unknown */
int      mesh_batt_mv(void);                 /* our battery voltage, mV */
int      mesh_chan_util(void);               /* percent of the last minute with the channel busy (rx + tx) */
int      mesh_air_util(void);                /* percent of the last hour we spent transmitting */
/* traceroute finished: nodes between us and `to` on the way out and back, SNR in quarter dB
 * (INT8_MIN unknown) */
void     mesh_trace_done(uint32_t to, const uint32_t *fwd, const int8_t *snr_fwd, int nf,
                         const uint32_t *back, const int8_t *snr_back, int nb);
bool     mesh_mqtt_up(void);                 /* connected to the broker */
/* false if not connected or not sent */
bool     mesh_mqtt_pub(const char *topic, const uint8_t *payload, int len);

/* ---- protocol module interface ---- */
typedef struct {
    const char *name;                        /* "Meshtastic" / "MeshCore" */
    /* radio settings from mcfg; false if the region does not allow them */
    bool (*radio)(hal_lora_cfg_t *c);
    /* identity ready, radio listening: reset state, schedule the first announce */
    void (*start)(void);
    void (*rx)(const uint8_t *pkt, int len, int rssi, int snr_db);   /* a packet was received */
    void (*tick)(uint32_t now_ms);           /* ~10 times a second: retries, periodic announces */
    /* channel message (to = MESH_BROADCAST) or direct; returns the id, 0 on failure */
    uint32_t (*send)(uint32_t to, int chan, const char *text);
    void (*announce)(void);                  /* send node info / advert (and position) now */
    int  (*chan_count)(void);                /* channels configured */
    const char *(*chan_name)(int i);         /* display name of channel i */
    bool (*can_dm)(const mesh_node_t *n);    /* direct messages possible with this node */

    /* ---- optional (NULL when the network has no such thing) ---- */

    /* start a traceroute; the answer arrives through mesh_trace_done() */
    bool (*trace)(uint32_t to);
    /* topics to subscribe to; called after each connect */
    int  (*mqtt_subs)(char (*topics)[80], int max);
    /* a publish arrived from the broker */
    void (*mqtt_rx)(const char *topic, const uint8_t *payload, int len);
    void (*telemetry)(void);                 /* send our telemetry now */
    /* the user is deleting node `id`: forget what is kept about it outside the node table (routes,
     * cached keys, messages waiting for it). Called just before the node leaves the table, so
     * mesh_node_find(id) still returns it; must not create or delete nodes. Not called when
     * mesh_node_get() recycles an entry of a full table. */
    void (*node_removed)(uint32_t id);
} mesh_proto_t;
extern const mesh_proto_t mesh_mt, mesh_mc;  /* the Meshtastic and MeshCore modules */

/* ---- for the rest of the firmware ---- */

/* lifecycle */
void mesh_init(void);                        /* load settings; start if a mode is selected */
void mesh_restart(void);                     /* apply mcfg (mode, region, radio) */
void mesh_poll(void);                        /* pump radio + protocol; cheap, call often */
const mesh_proto_t *mesh_proto(void);        /* NULL when off */
const char *mesh_status(void);               /* "off", "no radio", "choose a region", "listening", ... */

/* messages */
int  mesh_unread(void);                      /* unread messages, all channels and direct conversations */
/* send and store a text; returns its id, 0 on failure */
uint32_t mesh_send(uint32_t to, int chan, const char *text);
int  mesh_msg_count(void);                   /* messages in memory, at most MESH_MSGS_MAX */
const mesh_msg_t *mesh_msg_at(int i);        /* oldest first; NULL when out of range */
/* Changes every time the store does (a message added, removed or its delivery state updated):
 * a screen compares it with the value it saw last to know that indexes and counts are stale. */
uint32_t mesh_msg_rev(void);
/* Serial number of message i: never 0, unique among the messages in memory, larger for newer
 * ones, and it stays with the message while indexes shift. 0 when i is out of range. Not saved:
 * the numbers start again when the mesh restarts. */
uint32_t mesh_msg_seq(int i);
int  mesh_msg_find(uint32_t seq);            /* index of the message with that serial number, -1 if gone */
/* Delete one message, from memory and from the log file; false if it is not there any more. */
bool mesh_msg_delete(uint32_t seq);

/* conversations: a channel (peer = MESH_BROADCAST, chan = its index) or the direct chat with one
 * node (peer = its id, chan ignored). These are answered from an index, without reading every message. */
int  mesh_conv_count(uint32_t peer, int chan);               /* messages in the conversation */
const mesh_msg_t *mesh_conv_last(uint32_t peer, int chan);   /* its newest message, NULL when empty */
/* Ids of the nodes with a direct chat, oldest chat first (they need not be in the node table any
 * more). Writes at most `max` ids, returns how many. */
int  mesh_dm_peers(uint32_t *ids, int max);
/* Delete every message of a conversation, from memory and from the log file, and clear its
 * unread counter. Returns how many messages were deleted. */
int  mesh_conv_delete(uint32_t peer, int chan);
/* 0 rx packets, 1 tx packets, 2 rx errors, 3 airtime ms last hour */
uint32_t mesh_stat(int what);
int  mesh_chan_unread(int chan);             /* unread messages on a channel */
void mesh_chan_read(int chan);               /* mark a channel as read */

/* user interface entry points (src/apps) */
void app_mesh(void);                         /* the MESH app */
void settings_mesh(void);                    /* SETUP > Mesh page */
void mesh_demo(void);                        /* simulator only */

/* last traceroute, for the UI */
typedef struct {
    uint32_t to, when_ms;                    /* destination; hal_ms() when it was started */
    uint8_t nf, nb, done;                    /* nodes crossed out / back; 1 when the answer arrived */
    uint32_t fwd[8], back[8];                /* the nodes crossed, in order */
    int8_t snr_fwd[9], snr_back[9];          /* SNR of each link, quarter dB; INT8_MIN where unknown */
} mesh_trace_t;
extern mesh_trace_t mesh_trace;
/* false if the network cannot trace or the request was not sent */
bool mesh_trace_start(uint32_t to);
const char *mesh_mqtt_status(void);          /* gateway state: "off", "waiting for WiFi", "connected", ... */

#endif
