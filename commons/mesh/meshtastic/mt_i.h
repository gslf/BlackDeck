/* BlackDeck - Meshtastic protocol module, internal header (on-air compatible with stock 2.5+/2.6+).
 *
 * Shared by the files of commons/mesh/meshtastic/ only; the rest of the firmware sees the module through
 * `mesh_mt` (mesh/mesh.h) and the two preset functions declared at the end of this header.
 *
 * Files of the module
 *   mt.c            module state, start, periodic tick, the mesh_proto_t interface table
 *   mt_radio.c      modem presets, band plans, LoRa settings
 *   mt_util.c       random numbers, hashes, text sanitising
 *   mt_pb.c         protobuf reader / writer (the subset we need)
 *   mt_channel.c    channel names, keys and hashes; AES-CTR channel crypto; PKI key agreement
 *   mt_packet.c     radio header, Data message, decryption of a received packet, hop arithmetic
 *   mt_queue.c      timing and airtime rules, packet history, transmit queue, reliable delivery
 *   mt_send.c       building and queueing our own packets, ACKs, rebroadcasting
 *   mt_rx.c         everything that happens to a received packet
 *   mt_node.c       node info and position (sending, receiving, periodic broadcasts)
 *   mt_telemetry.c  device telemetry
 *   mt_trace.c      traceroute
 *   mt_mqtt.c       MQTT gateway (uplink, downlink, topics)
 *   mt_phone.c      phone app link: the client API session (handshake, ToRadio, FromRadio queue)
 *   mt_phone_pkt.c  phone app link: packets to and from the app, queueStatus, local ACK / NAK
 *   mt_phone_cfg.c  phone app link: the messages that describe us (nodes, channels, Config, ModuleConfig)
 *   mt_phone_admin.c phone app link: AdminMessage requests from the app (read and change settings)
 *   mt_phone_i.h    phone app link: its declarations (included by this header)
 *
 * Written from the reference sources, read on 2026-11-30:
 *   meshtastic/firmware  master 6d41e279f1f51bd59f687b9d441c1bf47b1594fc (2026-08-20)
 *   meshtastic/protobufs master f647fb02bb8a9a8f7155f4cb268070d6316490c1 (2026-11-29)
 * and, for the phone app link, read on 2026-12-06:
 *   meshtastic/protobufs master 51ad7a88c296dc62c4b80fbeb84c07d68cd30478 (2026-12-06)
 *
 * Constants taken from them
 *   RadioLibInterface.h   sync word 0x2B
 *   RadioInterface.h/.cpp preamble 16 symbols, CWmin 3, CWmax 8, PROCESSING_TIME 4500 ms,
 *                         slot = 2.5 symbols + 7.6 ms (28 ms for LongFast)
 *   MeshRadio.h           preset -> BW/SF/CR (table mt_presets in mt_radio.c; 2.4 GHz "wide" values not used)
 *   RadioInterface.cpp    regions; numChannels = floor(span / bw); slot = djb2(primary channel name) % numChannels;
 *                         freq = start + bw/2 + slot * bw
 *   RadioInterface.h      16-byte header, little-endian: to[4] from[4] id[4] flags[1] channel_hash[1] next_hop[1]
 *                         relay_node[1]; flags = hop_limit(0..2) | want_ack(3) | via_mqtt(4) | hop_start(5..7)
 *   Channels.cpp/.h       default PSK d4f1bb3a20290759f0bcffabcf4e6901 (1-byte key n: last byte += n-1, 0 = no
 *                         crypto); short keys zero-padded to 16/32; empty name = modem preset display name;
 *                         hash = xor(name) ^ xor(expanded key)
 *   CryptoEngine.cpp      AES-CTR nonce = id as u64 LE | from u32 LE | 4-byte block counter (BE, from 0)
 *                         PKI: key = SHA-256(X25519(our private, their public)); AES-256-CCM, M = 8, L = 2, no AAD,
 *                         nonce = id[4] | extraNonce[4] | from[4] | 0; wire = ciphertext | tag[8] | extraNonce[4]
 *                         (MESHTASTIC_PKC_OVERHEAD 12), header channel byte = 0
 *   Router.cpp            PKI for everything we originate to a single node except TRACEROUTE, NODEINFO, ROUTING,
 *                         POSITION. Without the destination's key this firmware version refuses to send
 *                         (PKI_SEND_FAIL_PUBLIC_KEY) and rejects a channel-encrypted TEXT DM addressed to it
 *                         ("legacy DM") unless it runs in licensed (ham) mode, where every DM is channel-encrypted;
 *                         see "Deliberately different" below for what we do.
 *                         Router::sendLocal(): a packet for one node with channel 0 goes on the channel that node
 *                         was last heard on (NodeInfoLite.channel), and the header carries that channel's hash.
 *                         Data.bitfield always present on our packets (bit 0 ok_to_mqtt, bit 1 want_response).
 *                         Packet id = 10-bit counter | random << 10. Duty cycle: no send above the region limit.
 *   FloodingRouter / NextHopRouter / ReliableRouter / PacketHistory
 *                         dedupe on (from, id); rebroadcast when not to us, hop_limit > 0, id != 0 and next_hop is
 *                         0 or our last byte, with hop_limit - 1 and relay_node = our last byte (0 -> 0xFF);
 *                         a duplicate cancels our queued rebroadcast, a duplicate with more hops left upgrades it;
 *                         3 transmissions for want_ack packets (NUM_RELIABLE_RETX), hearing our own packet relayed
 *                         is an implicit ACK; ACK = ROUTING_APP { error_reason = NONE } with request_id;
 *                         text DMs are ACKed with want_ack set, and such an ACK is answered with a 0-hop ACK.
 *   RadioInterface.cpp    own packets: delay = random(0, 2^CWmin) * slot; rebroadcast (CLIENT): 2 * CWmax * slot +
 *                         random(0, 2^CW(snr)) * slot, CW = map(snr, -20, 10, CWmin, CWmax); retransmission after
 *                         2 * airtime + (2^CW + 2 * CWmax + 2^((CWmin + CWmax) / 2)) * slot + 4500 ms
 *   NodeDB.cpp            node number = MAC bytes 2..5 big-endian; user id "!%08x"
 *   NodeInfoModule.cpp    first broadcast 30 s after start (want_response), then every 3 h; replies only when no
 *                         node info went out in the last 10 min and at most once per 12 h per asking node
 *   PositionModule.cpp    broadcast every 60 min, or after 100 m when the last one is 5 min old; replies at most
 *                         every 3 min; 13 bits of precision on the default (public key) channel
 *   mesh.proto            HardwareModel T_DECK = 50, role CLIENT = 0, ports TEXT 1, POSITION 3, NODEINFO 4, ROUTING 5
 *
 *   DeviceTelemetry.cpp   Telemetry { time, device_metrics } broadcast on the primary channel every 60 min (first one
 *                         60 s after start) while channel utilisation < 25 % and airtime < half the duty cycle;
 *                         requests answered unless they are multi-hop broadcasts; battery 101 = powered
 *   TraceRouteModule.cpp  request = empty RouteDiscovery, want_response, want_ack, channel-encrypted (never PKI);
 *                         every node that reads it pads route / snr with 0xFFFFFFFF / INT8_MIN up to the hops
 *                         taken, appends the SNR it heard (dB * 4) and, unless it is the addressee, its own number
 *                         - to route/snr_towards for a request, route_back/snr_back for a reply (request_id set);
 *                         the destination answers with the altered request as payload; at most 8 entries per list
 *   mqtt/MQTT.cpp         topic <root>/2/e/<channel or "PKI">/!<gateway id>; payload ServiceEnvelope { MeshPacket
 *                         with the encrypted bytes as on air, channel_id, gateway_id }. The region in the topic is
 *                         part of the configured root in the firmware ("msh/EU_868"); we add it ourselves.
 *                         Uplink (onSend): not what came from MQTT; of other nodes' packets on a non-private server
 *                         only those with Data.bitfield bit 0 (ok_to_mqtt); never RANGE_TEST / DETECTION_SENSOR on
 *                         the default server; PKI DMs go to the "PKI" channel id.
 *                         Downlink (onReceiveProto): channel_id must be "PKI" or one of ours; gateway_id == ours and
 *                         from == us are dropped; hop_limit / hop_start > 7 dropped; decoded packets dropped
 *                         (encryption_enabled); PKI needs us as addressee or both ends known; channel packets must
 *                         decrypt; then it is an ordinary received packet with via_mqtt set (header flag 0x10).
 *                         A duplicate from MQTT never cancels or stops anything (transport_mechanism checks).
 *
 *   PhoneAPI.cpp          the client API spoken by the phone app over Bluetooth: see mt_phone.c
 *
 * Not done: next-hop learning (we always flood, which stock nodes accept), remote admin (admin messages are only
 * taken from the connected phone), JSON MQTT topics, map reports, store & forward, environment sensors of our own.
 * Our own additions around MQTT: ok_to_mqtt is set on our packets when the gateway uplink is on (the firmware has a
 * separate LoRa setting, off by default); what the default public server hands us on the well-known key or the PKI
 * topic is rebroadcast with no hops left (the firmware has no such rule in its source; the public broker's policy
 * is zero-hop).
 * Deliberately different: direct messages to a node whose public key we do not hold are sent channel-encrypted
 * (addressed to the node, on the channel we know it on, want_ack and retransmissions as usual), which is what the
 * firmware did before it started refusing them and still does in licensed mode; and such messages are accepted
 * when they arrive. A current stock node answers one with a NO_CHANNEL NAK, so the sender learns at once that it
 * was not read. PKI is used whenever the key is known.
 * A node info broadcast skipped because we answered a request in the last 10 min is
 * retried when that window closes (the firmware waits for the next 3 h slot); NAK NO_RESPONSE only for requests
 * addressed to us alone; a DM that was relayed but never ACKed by its destination is reported failed after 60 s;
 * mesh.h has no way to cancel a queued packet, so packets wait in our own queue until 100 ms before they are due.
 */
#ifndef BD_MT_I_H
#define BD_MT_I_H
#include "mesh/mesh.h"
#include "mesh/crypto/crypto.h"

/* ------------------------------------------------------------------ constants */

/* The 16-byte radio header in front of the encrypted payload (all multi-byte fields little-endian). */
#define MT_HDR              16               /* header length */
#define MT_OFF_TO           0                /* destination node number, MESH_BROADCAST for everyone */
#define MT_OFF_FROM         4                /* originating node number */
#define MT_OFF_ID           8                /* packet id, unique per originator */
#define MT_OFF_FLAGS        12               /* MT_FLAG_* */
#define MT_OFF_CHASH        13               /* channel hash, 0 for PKI packets */
#define MT_OFF_NEXT_HOP     14               /* last byte of the preferred relay, 0 = anyone (flood) */
#define MT_OFF_RELAY        15               /* last byte of the node that transmitted this copy */

/* Bits of the flags byte. */
#define MT_FLAG_HOP_MASK    0x07             /* hop_limit: hops this copy may still travel */
#define MT_FLAG_WANT_ACK    0x08
#define MT_FLAG_VIA_MQTT    0x10             /* the packet passed through an MQTT broker */
#define MT_FLAG_START_SHIFT 5                /* hop_start (hop_limit the originator used) is in bits 5..7 */
#define MT_HOPS_MAX         7                /* largest value of the 3-bit hop fields */

#define MT_PKC_OVERHEAD     12               /* PKI: 8-byte CCM tag + 4-byte extra nonce after the ciphertext */
#define MT_PKC_TAG          8                /* length of the CCM tag */
#define MT_PKI_NONCE        13               /* length of the CCM nonce */
#define MT_DATA_MAX         233              /* meshtastic_Constants_DATA_PAYLOAD_LEN */
#define MT_HW_MODEL_T_DECK  50               /* mesh.proto HardwareModel T_DECK */
#define MT_CW_MIN           3                /* contention window exponents (slots = 2^CW) */
#define MT_CW_MAX           8
#define MT_PROCESSING_MS    4500             /* time allowed to the destination to answer before a retry */
#define MT_RETX_TOTAL       3                /* transmissions of a want_ack packet (NUM_RELIABLE_RETX) */
#define MT_NODEINFO_FIRST_MS   30000u                    /* first node info broadcast after start */
#define MT_NODEINFO_EVERY_MS   (3u * 60 * 60 * 1000)     /* then at this interval */
#define MT_NODEINFO_QUIET_MS   (10u * 60 * 1000)         /* no second node info within this time */
#define MT_NODEINFO_SHORT_MS   (60u * 1000)              /* ... or this, when the user or a NAK asks for it */
#define MT_NODEINFO_ASKER_MS   (12u * 60 * 60 * 1000)    /* one reply per asking node in this time */
#define MT_POS_FIRST_MS        45000u                    /* no position broadcast before this */
#define MT_POS_EVERY_MS        (60u * 60 * 1000)         /* position broadcast interval */
#define MT_POS_SMART_MS        (5u * 60 * 1000)          /* "smart" broadcast: at least this old ... */
#define MT_POS_SMART_M         100                       /* ... and moved at least this many metres */
#define MT_POS_REPLY_MS        (3u * 60 * 1000)          /* one position reply in this time */
#define MT_POS_CHECK_MS        5000u                     /* how often we look whether a position is due */
#define MT_IMPLICIT_WAIT_MS    60000u        /* ours: how long a relayed DM waits for the real ACK */
#define MT_TELEM_FIRST_MS      60000u        /* first telemetry broadcast after start */
#define MT_TELEM_EVERY_MS      (60u * 60 * 1000)
#define MT_TELEM_RETRY_MS      60000u        /* telemetry held back (busy channel, duty cycle): try again then */
#define MT_TELEM_OFF_MS        5000u         /* telemetry switched off: look at the setting again then */
#define MT_TRACE_WAIT_MS       90000u        /* ours: a pending traceroute is forgotten after this */
#define MT_ROUTE_SIZE          8             /* entries per list of a RouteDiscovery */
#define MT_UTIL_POLITE         25            /* airtime.h polite_channel_util_percent */
#define MT_UTIL_MAX            40            /* max_channel_util_percent */
#define MT_DUTY_HALF           50            /* share (%) of the duty cycle allowance left to background traffic */
#define MT_DUTY_FULL           100           /* the whole allowance: nothing at all is sent above it */

/* portnums.proto: what the payload of a Data message is. */
enum {
    MT_PORT_TEXT = 1, MT_PORT_POSITION = 3, MT_PORT_NODEINFO = 4, MT_PORT_ROUTING = 5, MT_PORT_ADMIN = 6,
    MT_PORT_DETECTION = 10,
    MT_PORT_RANGE_TEST = 66, MT_PORT_TELEMETRY = 67, MT_PORT_TRACEROUTE = 70
};

/* mesh.proto Routing.Error: the error_reason of an ACK (NONE) or NAK. */
enum {
    MT_ERR_NONE = 0, MT_ERR_MAX_RETRANSMIT = 5, MT_ERR_NO_CHANNEL = 6, MT_ERR_TOO_LARGE = 7,
    MT_ERR_NO_RESPONSE = 8, MT_ERR_DUTY_CYCLE_LIMIT = 9, MT_ERR_BAD_REQUEST = 32,
    MT_ERR_PKI_UNKNOWN_PUBKEY = 35
};

/* Bits of Data.bitfield. */
enum { MT_BITFIELD_OK_TO_MQTT = 1, MT_BITFIELD_WANT_RESPONSE = 2 };

/* Where a received packet came from (mt_handle). */
enum {
    MT_SRC_LORA = 0,                         /* heard on the radio */
    MT_SRC_MQTT_CHAN = 1,                    /* from the broker, on a channel topic */
    MT_SRC_MQTT_PKI = 2                      /* from the broker, on the PKI topic */
};

/* Field numbers of the MeshPacket message (mesh.proto), used in MQTT envelopes and towards the phone app. */
enum {
    MT_MP_FROM = 1, MT_MP_TO = 2, MT_MP_CHANNEL = 3, MT_MP_DECODED = 4, MT_MP_ENCRYPTED = 5, MT_MP_ID = 6,
    MT_MP_RX_TIME = 7, MT_MP_RX_SNR = 8, MT_MP_HOP_LIMIT = 9, MT_MP_WANT_ACK = 10, MT_MP_PRIORITY = 11,
    MT_MP_RX_RSSI = 12, MT_MP_VIA_MQTT = 14, MT_MP_HOP_START = 15, MT_MP_PUBLIC_KEY = 16,
    MT_MP_PKI_ENCRYPTED = 17, MT_MP_NEXT_HOP = 18, MT_MP_RELAY_NODE = 19, MT_MP_TRANSPORT = 21
};

/* Protobuf wire types. */
enum { MT_WT_VARINT = 0, MT_WT_FIXED64 = 1, MT_WT_BYTES = 2, MT_WT_FIXED32 = 5 };

/* ------------------------------------------------------------------ module state */

/* PacketHistory: one packet we have seen (or sent), for duplicate detection. */
typedef struct {
    uint32_t from, id;
    uint8_t  next_hop;                       /* next_hop byte of the first copy */
    uint8_t  hl_high;                        /* highest hop_limit seen on any copy */
    uint8_t  chan;                           /* channel index it decoded on (valid with MT_H_DECODED) */
    uint8_t  flags;                          /* MT_H_* */
} mt_hist_t;
enum { MT_H_DECODED = 1 };                   /* we could decrypt and parse it */

/* A packet waiting in our own transmit queue; it can still be cancelled or altered there. */
typedef struct {
    uint8_t  used;                           /* slot taken */
    uint8_t  relay;                          /* a rebroadcast of someone else's packet (not one of ours) */
    uint8_t  len, pad;
    uint32_t from, id;                       /* copies of the header fields, to find the entry */
    uint32_t due;                            /* hal_ms() when it should go on air */
    uint8_t  pkt[MESH_PKT_MAX];
} mt_txq_t;

/* States of a reliable-delivery entry. */
enum {
    MT_REL_FREE,                             /* slot unused */
    MT_REL_RETX,                             /* waiting for an ACK; retransmitted when `due` passes */
    MT_REL_WAIT                              /* heard relayed (implicit ACK): waiting for the destination's ACK */
};

/* ReliableRouter: a want_ack packet of ours that has not been acknowledged yet. */
typedef struct {
    uint8_t  state;                          /* MT_REL_* */
    uint8_t  tries;                          /* retransmissions left */
    uint8_t  notify;                         /* report the outcome with mesh_acked() (text messages) */
    uint8_t  len;
    uint32_t id, to;
    uint32_t due;                            /* hal_ms() of the next retransmission / of giving up */
    uint8_t  pkt[MESH_PKT_MAX];
} mt_rel_t;

#define MT_N_HIST 96                         /* packets remembered for duplicate detection (ring buffer) */
#define MT_N_TXQ  8                          /* packets waiting to be handed to the core */
#define MT_N_REL  6                          /* packets waiting for an ACK */

#define MT_PH_FRAME_MAX 512                  /* largest ToRadio / FromRadio (PhoneAPI.h MAX_TO_FROM_RADIO_SIZE) */
#define MT_PH_QUEUE     3072                 /* bytes of FromRadio messages that can wait for the phone */
#define MT_PH_PASSKEY   8                    /* length of the admin session passkey */
#define MT_PH_SEEN      20                   /* PhoneAPI::recentToRadioPacketIds */

/* The session with the phone app (mt_phone.c). */
typedef struct {
    uint8_t  state;                          /* where the handshake is (PH_* in mt_phone.c), 0 = no session */
    uint8_t  seen_w;                         /* next entry of seen[] to overwrite */
    uint16_t step;                           /* position inside that state (channel, config or node index) */
    bool     heartbeat;                      /* a heartbeat waits for its queueStatus answer */
    bool     dirty;                          /* the app changed mesh settings: save and restart at apply_at */
    bool     editing;                        /* the app opened an edit transaction (begin_edit_settings) */
    uint32_t nonce;                          /* want_config_id of the handshake in progress */
    uint32_t apply_at;                       /* hal_ms() when the changed settings are applied */
    uint16_t q_len;                          /* bytes used in q */
    uint32_t seen[MT_PH_SEEN];               /* ids of the last packets the app gave us (it may repeat them) */
    uint8_t  passkey[MT_PH_PASSKEY];         /* session passkey put in admin responses */
    uint8_t  q[MT_PH_QUEUE];                 /* waiting FromRadio messages, each after its 2-byte length */
} mt_phone_t;

/* All the state of the module; cleared by start. One instance, `mt_s`, defined in mt.c. */
typedef struct {
    bool     up;                             /* started: until then every entry point does nothing */
    uint32_t me;                             /* our node number */
    uint8_t  me_byte;                        /* its last byte as used in next_hop / relay_node (0 -> 0xFF) */
    uint32_t slot_ms;                        /* contention slot time of the current modem preset */
    uint32_t id_ctr;                         /* 10-bit packet id counter */
    uint32_t t_start;                        /* hal_ms() at start */
    uint32_t ni_next;                        /* node info: when the next broadcast is due */
    uint32_t ni_last;                        /*   when the last one (broadcast or reply) went out */
    uint32_t ni_prev_id;                     /*   packet id of the last broadcast, to cancel it if still queued */
    bool     ni_sent;                        /*   ni_last is valid */
    bool     ni_first;                       /*   the next broadcast is the first one (asks for replies) */
    uint32_t pos_last;                       /* position: when the last broadcast went out */
    uint32_t pos_reply;                      /*   when we last answered a request */
    uint32_t pos_check;                      /*   when to look at the GPS again */
    bool     pos_sent, pos_replied;          /*   pos_last / pos_reply are valid */
    int32_t  pos_lat, pos_lon;               /*   what the last broadcast said (degrees * 1e7) */
    uint32_t tel_next;                       /* telemetry: when the next broadcast is due */
    bool     tr_on;                          /* a traceroute of ours is out */
    uint32_t tr_to, tr_id, tr_due;           /*   its destination, packet id, and when we stop waiting */
    uint32_t kc_peer;                        /* one-entry cache of the last PKI shared key */
    bool     kc_ok;
    uint8_t  kc_pub[32], kc_key[32];
    int      hist_w;                         /* next history slot to overwrite */
    uint8_t  tx_err;                         /* why the last mt_tx_data() failed (MT_ERR_*) */
    mt_hist_t hist[MT_N_HIST];
    mt_txq_t  txq[MT_N_TXQ];
    mt_rel_t  rel[MT_N_REL];
    mt_phone_t phone;                        /* last: start clears everything before it (see mt_phone_start) */
} mt_state_t;
extern mt_state_t mt_s;

/* ------------------------------------------------------------------ small helpers */

/* Read a little-endian 32-bit value. */
static inline uint32_t mt_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Write a little-endian 32-bit value. */
static inline void mt_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* True when the hal_ms() time `t` has been reached at `now` (safe across the 32-bit wrap). */
static inline bool mt_due(uint32_t now, uint32_t t)
{
    return (int32_t)(now - t) >= 0;
}

/* The byte a node number has in next_hop / relay_node: its last byte, with 0 replaced by 0xFF. */
static inline uint8_t mt_last_byte(uint32_t num)
{
    return (num & 0xFF) ? (uint8_t)num : 0xFF;
}

/* mt_util.c */
uint32_t mt_rnd32(void);
uint32_t mt_rnd_below(uint32_t n);
uint32_t mt_djb2(const char *s);
uint8_t  mt_xor_hash(const uint8_t *p, size_t n);
void     mt_put_text(char *dst, size_t cap, const uint8_t *s, int n);

/* ------------------------------------------------------------------ protobuf (mt_pb.c) */

/* Reader: a cursor over an encoded message. */
typedef struct { const uint8_t *p, *end; } mt_pbr_t;

/* One field read by mt_pb_next(). */
typedef struct {
    uint32_t field;                          /* field number */
    int      wt;                             /* wire type, MT_WT_* */
    uint64_t val;                            /* value of a varint / fixed32 / fixed64 field */
    const uint8_t *data;                     /* contents of a length-delimited field (points into the message) */
    uint32_t len;
} mt_pbf_t;

/* Writer: appends to a caller's buffer; `ovf` is set (and nothing more written) once it is full. */
typedef struct { uint8_t *p; int n, cap; bool ovf; } mt_pbw_t;

bool mt_pb_varint(mt_pbr_t *r, uint64_t *out);
int  mt_pb_next(mt_pbr_t *r, mt_pbf_t *f);
void mt_pbw_byte(mt_pbw_t *w, uint8_t b);
void mt_pbw_varint(mt_pbw_t *w, uint64_t v);
void mt_pbw_u(mt_pbw_t *w, uint32_t field, uint64_t v);
void mt_pbw_f32(mt_pbw_t *w, uint32_t field, uint32_t v);
void mt_pbw_float(mt_pbw_t *w, uint32_t field, float v);
void mt_pbw_bytes(mt_pbw_t *w, uint32_t field, const void *d, size_t n);
void mt_pbw_str(mt_pbw_t *w, uint32_t field, const char *s);
int  mt_pbw_open(mt_pbw_t *w, uint32_t field);
void mt_pbw_close(mt_pbw_t *w, int mark);

/* ------------------------------------------------------------------ radio (mt_radio.c) */

/* A modem preset: name shown to the user (and used as the default channel name), bandwidth, spreading
 * factor, coding rate 4/cr. */
typedef struct { const char *name; uint32_t bw_hz; uint8_t sf, cr; } mt_preset_t;

const mt_preset_t *mt_preset(void);
bool     mt_radio_cfg(hal_lora_cfg_t *c);
uint32_t mt_slot_ms(void);
uint32_t mt_preset_code(void);
int      mt_preset_by_code(uint32_t code);
uint32_t mt_region_code(void);
int      mt_region_by_code(uint32_t code);
int      mt_region_max_dbm(void);

/* ------------------------------------------------------------------ channels and crypto (mt_channel.c) */

int  mt_chan_n(void);
const char *mt_chan_label(int i);
int  mt_chan_key(int i, uint8_t k[32]);
bool mt_chan_is_public(int i);
int  mt_chan_hash(int i);
void mt_ctr_crypt(const uint8_t *key, int klen, uint32_t from, uint32_t id, uint8_t *buf, size_t n);
void mt_pki_nonce(uint8_t n[MT_PKI_NONCE], uint32_t from, uint32_t id, uint32_t extra);
const uint8_t *mt_pki_key(uint32_t peer, const uint8_t pub[32]);

/* ------------------------------------------------------------------ packets (mt_packet.c) */

/* The radio header, unpacked. */
typedef struct {
    uint32_t to, from, id;
    uint8_t  hop_limit, hop_start, want_ack;
    uint8_t  chash;                          /* channel hash */
    uint8_t  next_hop, relay;
} mt_hdr_t;

/* The fields of a Data message (mesh.proto) that we use. `payload` points into the decoded buffer. */
typedef struct {
    uint32_t port;                           /* MT_PORT_* */
    uint32_t request_id;                     /* id of the packet this one answers, 0 if none */
    uint32_t reply_id;
    uint32_t bitfield;                       /* MT_BITFIELD_*; valid with has_bitfield */
    const uint8_t *payload;
    int      plen;
    bool     want_response, has_bitfield;
} mt_data_t;

extern uint8_t mt_plain[256];                /* decrypted payload of the packet being received */
extern int     mt_plain_n;

void    mt_hdr_parse(mt_hdr_t *h, const uint8_t *p);
bool    mt_data_decode(const uint8_t *buf, int n, mt_data_t *d);
int     mt_pkt_decode(const mt_hdr_t *h, const uint8_t *enc, int n, mt_data_t *d, int *chan);
int     mt_hops_away(const mt_hdr_t *h, bool has_bitfield);
uint8_t mt_cfg_hops(void);
uint8_t mt_resp_hops(const mt_hdr_t *h, int hops);

/* ------------------------------------------------------------------ timing, history, queues (mt_queue.c) */

uint32_t   mt_tx_delay(void);
uint32_t   mt_relay_delay(int snr);
bool       mt_duty_over(int share_pct);
mt_hist_t *mt_hist_find(uint32_t from, uint32_t id);
mt_hist_t *mt_hist_add(uint32_t from, uint32_t id, uint8_t next_hop, uint8_t hl);
mt_txq_t  *mt_txq_find(uint32_t from, uint32_t id);
bool       mt_txq_cancel(uint32_t from, uint32_t id);
bool       mt_txq_add(const uint8_t *pkt, int len, uint32_t delay, bool relay);
void       mt_txq_flush(uint32_t now);
mt_rel_t  *mt_rel_find(uint32_t id);
void       mt_rel_done(mt_rel_t *r, bool ok);
bool       mt_rel_add(const uint8_t *pkt, int len, bool notify);
void       mt_rel_tick(uint32_t now);

/* ------------------------------------------------------------------ sending (mt_send.c) */

/* A packet we originate, as given to mt_tx_data(). */
typedef struct {
    uint32_t to;                             /* node number or MESH_BROADCAST */
    uint32_t port;                           /* MT_PORT_* */
    uint32_t request_id;                     /* id of the packet we answer, 0 if none */
    const uint8_t *payload;
    int      plen;
    uint8_t  chan;                           /* channel index (ignored for PKI packets) */
    uint8_t  hop_limit;
    bool     want_ack;                       /* set the want_ack header flag (never on broadcasts) */
    bool     want_response;
    bool     reliable;                       /* retransmit until acknowledged */
    bool     notify;                         /* report the outcome with mesh_acked() */
    uint32_t id;                             /* packet id to use (packets from the phone app), 0 = a new one */
    const uint8_t *extra;                    /* more Data fields, already encoded (from the phone app) */
    int      extra_n;
} mt_out_t;

uint32_t mt_tx_data(const mt_out_t *o);
void     mt_send_ack(uint8_t err, uint32_t to, uint32_t req_id, int chan, uint8_t hops, bool want_ack);
bool     mt_rebroadcast(const mt_hdr_t *h, const uint8_t *pkt, int len, int snr, bool mq, bool zero_hop);

/* ------------------------------------------------------------------ receiving (mt_rx.c) */

/* A received packet on its way through mt_handle(), shared with the per-port handlers. */
typedef struct {
    const uint8_t *pkt;                      /* the packet as received (header + encrypted payload) */
    int      len;
    int      rssi, snr_db;
    int      src;                            /* MT_SRC_* */
    uint32_t now;                            /* hal_ms() when it arrived */
    mt_hdr_t h;
    bool     to_us, bc;                      /* addressed to us alone / to everyone */
    int      dec;                            /* result of mt_pkt_decode(): 1 decoded, 0 no key */
    mt_data_t d;                             /* the Data message (all zero unless dec > 0) */
    int      chan;                           /* channel index it decoded on */
    int      hops;                           /* hops it travelled, -1 unknown */
    bool     pki;                            /* it was PKI-encrypted for us */
    bool     replied;                        /* a module answered it (so no separate ACK is needed) */
    bool     ignored;                        /* a module chose not to answer (so no NO_RESPONSE NAK) */
    uint8_t  routing_err;                    /* error_reason of a ROUTING packet */
    const uint8_t *rpkt;                     /* what we relay and uplink: the packet, or a traceroute we added
                                              * ourselves to */
    int      rlen;
    const uint8_t *alt_payload;              /* payload a module altered (a traceroute for us with the last SNR */
    int      alt_plen;                       /* added): what the phone app gets instead of d.payload; NULL = none */
} mt_rx_t;

void mt_handle(const uint8_t *pkt, int len, int rssi, int snr_db, int src);

/* ------------------------------------------------------------------ node info, position (mt_node.c) */

#define MT_LONG_NAME_MAX  40                 /* buffer sizes for mt_own_names() */
#define MT_SHORT_NAME_MAX 8

void mt_own_names(char *ln, char *sn);
bool mt_send_nodeinfo(uint32_t to, bool want_response, int chan, const mt_hdr_t *req, int req_hops,
                      bool shorter);
void mt_on_nodeinfo(mesh_node_t *n, const mt_data_t *d, int chan);
void mt_nodeinfo_tick(uint32_t now);
bool mt_send_position(uint32_t to, int chan, const mt_hdr_t *req, int req_hops);
void mt_on_position(mesh_node_t *n, const mt_data_t *d);
void mt_position_tick(uint32_t now);

/* ------------------------------------------------------------------ telemetry (mt_telemetry.c) */

int  mt_on_telemetry(mesh_node_t *n, const uint8_t *pl, int plen);
bool mt_send_telemetry(uint32_t to, int chan, const mt_hdr_t *req, int req_hops);
void mt_telemetry_tick(uint32_t now);

/* ------------------------------------------------------------------ traceroute (mt_trace.c) */

bool mt_trace_start(uint32_t to);
void mt_trace_rx(mt_rx_t *rx);
void mt_trace_tick(uint32_t now);

/* ------------------------------------------------------------------ MQTT gateway (mt_mqtt.c) */

bool mt_mq_uplinking(void);
bool mt_mq_default_server(void);
bool mt_mq_private_server(void);
void mt_mq_uplink(const uint8_t *pkt, int len, const char *chan_id, bool pki, int rssi, int snr_db);
int  mt_mqtt_subs(char (*topics)[80], int max);
void mt_mqtt_rx(const char *topic, const uint8_t *payload, int len);

/* ------------------------------------------------------------------ phone app link (mt_phone*.c) */

#include "mesh/meshtastic/mt_phone_i.h"

/* ------------------------------------------------------------------ for the settings UI */

int mt_preset_count(void);
const char *mt_preset_name(int i);

#endif
