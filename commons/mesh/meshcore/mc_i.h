/* BlackDeck - MeshCore module, declarations shared between its files.
 *
 * Not for use outside commons/mesh/meshcore. The protocol itself (radio settings,
 * wire format, timing) is described at the top of mc.c; this header has the
 * constants that go with it, the module state and the functions the files call
 * in each other:
 *
 *   mc.c          protocol description, state, clock, the mesh_proto_t table
 *   mc_radio.c    stock radio presets and the radio configuration
 *   mc_packet.c   packet framing: build + transmit, parse + dispatch, duplicate table
 *   mc_crypt.c    payload cipher (AES + HMAC) and the peer table (shared secrets, routes)
 *   mc_advert.c   adverts: our signed identity beacon and the ones we hear
 *   mc_direct.c   direct messages: datagrams, ACKs, return paths, retries
 *   mc_channel.c  channel (group) messages
 *   mc_companion*.c  the phone app link (companion protocol); its own declarations
 *                    are in mc_companion_i.h, the hooks the files above call are here
 */
#ifndef BD_MC_I_H
#define BD_MC_I_H

#include "mesh/mesh.h"
#include "mesh/crypto/crypto.h"

/* ------------------------------------------------------------ wire format */

/* route type, header bits 0..1 */
enum { RT_TFLOOD, RT_FLOOD, RT_DIRECT, RT_TDIRECT };
/* payload type, header bits 2..5 */
enum { PT_REQ, PT_RESPONSE, PT_TXT, PT_ACK, PT_ADVERT, PT_GRP_TXT, PT_GRP_DATA, PT_ANON_REQ,
       PT_PATH, PT_TRACE, PT_MULTIPART, PT_CONTROL };
/* text type, upper six bits of the flags byte of a text message */
enum { TXT_PLAIN, TXT_CLI_DATA, TXT_SIGNED, TXT_CLI_CMD };
/* node type, low nibble of the advert flags */
enum { MC_ADV_TYPE_CHAT = 1, MC_ADV_TYPE_REPEATER, MC_ADV_TYPE_ROOM, MC_ADV_TYPE_SENSOR };

#define MC_MAX_PAYLOAD   184                 /* payload bytes after the path */
#define MC_MAX_PATH      64                  /* path bytes (hash count * hash size) */
#define MC_MAC           2                   /* truncated HMAC in front of every ciphertext */
#define MC_MAX_TEXT      160                 /* text bytes of one message (MAX_TEXT_LEN) */
#define MC_PATH_UNKNOWN  0xFF                /* path_len value: no route known, flood */
#define MC_SYNC_WORD     0x12                /* LoRa sync word (RADIOLIB_SX126X_SYNC_WORD_PRIVATE) */
#define MC_RADIO_MAX_DBM 22                  /* SX1262 output power range */
#define MC_RADIO_MIN_DBM (-9)
#define MC_HASH_LEN      8                   /* bytes of a packet hash kept in the duplicate table */
#define MC_PATH_COUNT    63                  /* mask of the hash count in a path_len byte */
#define MC_TRANSPORT_LEN 4                   /* transport codes after the header (route 0 and 3) */

/* text plaintext: ts[4] flags[1] text ; a signed text has a 4-byte author prefix before the text */
#define MC_TXT_HDR       5
#define MC_TXT_AUTHOR    4
/* ACK: crc[4], current firmware appends attempt[1] random[1] */
#define MC_ACK_CRC       4
#define MC_ACK_LEN       6

/* advert payload: pub[32] ts[4] sig[64] appdata[<= 32] */
#define MC_PUB_LEN       32
#define MC_SIG_LEN       64
#define MC_ADV_DATA      32                                  /* appdata bytes at most */
#define MC_ADV_SIGNED    (MC_PUB_LEN + 4)                    /* pub + ts, signed together with appdata */
#define MC_ADV_HDR       (MC_PUB_LEN + 4 + MC_SIG_LEN)       /* offset of appdata in the payload */
#define MC_ADV_MASK_TYPE 0x0F                /* appdata flags: node type ... */
#define MC_ADV_MASK_LOC  0x10                /* ... latitude + longitude follow */
#define MC_ADV_MASK_F1   0x20                /* ... a u16 "feature 1" follows */
#define MC_ADV_MASK_F2   0x40                /* ... a u16 "feature 2" follows */
#define MC_ADV_MASK_NAME 0x80                /* ... the name takes the rest */

/* ----------------------------------------------------------------- timing */
#define MC_ACK_DELAY     200                 /* ms: ACK / path return after a text */
#define MC_RPATH_DELAY   500                 /* ms: reciprocal path */
#define MC_RPATH_RETRY   3000                /* ms: return path sent again */
#define MC_ADV_FIRST_MS   8000u              /* first advert after start (+ up to 4 s of jitter) */
#define MC_ADV_PERIOD_MS  (12u * 3600u * 1000u)
#define MC_TS_FLOOR   1772323200u            /* 1 Mar 2026: RTC_TIME_MIN of the stock ESP32 clock */
#define MC_TS_CEIL    (MC_TS_FLOOR + 20u * 366u * 86400u)    /* later timestamps are not believed */

/* ------------------------------------------------------------ table sizes */
#define MC_SEEN       160                    /* MAX_PACKET_HASHES */
#define MC_PEERS      24                     /* shared secret + out path cache */
#define MC_PENDING    4                      /* direct messages waiting for an ACK */
#define MC_ATTEMPTS   3                      /* per message; the last one is always a flood */
#define MC_RECENT     8                      /* received-text memory (sender retries) */
#define MC_SENT       4                      /* our last channel packets (to notice a repeat) */
#define MC_MATCH_MAX  24                     /* MAX_SEARCH_RESULTS */

/* ------------------------------------------------------------------ state */

/* What we need to talk to one node directly: the ECDH secret and the route. */
typedef struct {
    uint8_t  used, path_len;                 /* path_len: wire encoding, MC_PATH_UNKNOWN = flood */
    uint8_t  key[32], secret[32];            /* the peer's Ed25519 public key; X25519 shared secret */
    uint8_t  path[MC_MAX_PATH];
    uint32_t lru;                            /* value of mc_state.lru when last used (oldest is evicted) */
} mc_peer_t;

/* A direct message we sent that has not been acknowledged yet. */
typedef struct {
    uint8_t  used, attempt, direct;          /* attempt: 0-based; direct: last attempt used a stored route */
    uint8_t  wire;                           /* length on the air of the last attempt, bytes */
    uint32_t id, to, ts, deadline_ms;        /* message id for the core; node id; timestamp; when to retry */
    uint32_t ack[MC_ATTEMPTS];               /* expected ACK of every attempt sent so far */
    char     text[MC_MAX_TEXT + 1];
} mc_pend_t;

/* Everything the module remembers. Cleared by start(), except the clock and seq. */
typedef struct {
    uint8_t   seen[MC_SEEN][MC_HASH_LEN];    /* duplicate table: ring of packet hashes */
    uint16_t  seen_next;
    mc_peer_t peers[MC_PEERS];
    uint32_t  lru;                           /* use counter for the peer table */
    mc_pend_t pend[MC_PENDING];
    struct { uint32_t from, ts, h; } recent[MC_RECENT];      /* texts received: sender, time, text hash */
    uint8_t   recent_next;
    struct { uint8_t hash[MC_HASH_LEN]; uint32_t id; } sent[MC_SENT];    /* channel packets, id 0 = free */
    uint8_t   sent_next;
    uint32_t  next_adv_ms;                   /* hal_ms() of the next periodic advert */
    uint8_t   adv_armed, hash_sz;            /* adverts scheduled; bytes per path hash we flood with (1..3) */
    uint32_t  seq;                           /* channel message counter (message ids) */
    /* clock (kept across start(), see mc_next_ts) */
    uint32_t  ts_last, ts_base, ts_base_ms;
} mc_state_t;
extern mc_state_t mc_state;

/* A received packet, split into its parts (pointers into the raw buffer). */
typedef struct {
    uint8_t route, type, path_len;           /* RT_*, PT_*, path_len byte as on the wire */
    int8_t  snr;                             /* signal to noise ratio it was received with, dB */
    const uint8_t *path, *pl;
    int n;                                   /* payload length */
} mc_pkt_t;

/* ---------------------------------------------------------- small helpers */

/* read a 32-bit little-endian value */
static inline uint32_t mc_rd32le(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* write a 32-bit little-endian value */
static inline void mc_wr32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* read a 32-bit big-endian value (node ids: the first 4 bytes of a public key) */
static inline uint32_t mc_rd32be(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

/* true if the n bytes at p are all zero (constant time) */
static inline bool mc_all_zero(const uint8_t *p, size_t n)
{
    uint8_t a = 0;
    while (n--)
        a |= *p++;
    return a == 0;
}

/* true once the millisecond clock `now` has reached `t` (wrap-around safe) */
static inline bool mc_after(uint32_t now, uint32_t t)
{
    return (int32_t)(now - t) >= 0;
}

/* a path_len byte is valid: hash size 1..3 and at most MC_MAX_PATH path bytes */
static inline bool mc_path_len_ok(uint8_t pl)
{
    return (pl >> 6) != 3 && (pl & MC_PATH_COUNT) * ((pl >> 6) + 1) <= MC_MAX_PATH;
}

/* number of path bytes a path_len byte announces: hash count * hash size */
static inline int mc_path_bytes(uint8_t pl)
{
    return (pl & MC_PATH_COUNT) * ((pl >> 6) + 1);
}

/* the packet was flooded (as opposed to sent along a given path) */
static inline bool mc_pkt_flood(const mc_pkt_t *k)
{
    return k->route == RT_FLOOD || k->route == RT_TFLOOD;
}

/* ------------------------------------------------------------------- mc.c */
uint32_t mc_time(void);
uint32_t mc_next_ts(void);
void mc_time_heard(uint32_t ts);

/* ------------------------------------------------------------- mc_radio.c */
bool mc_radio(hal_lora_cfg_t *c);
uint8_t mc_radio_hash_size(void);

/* ------------------------------------------------------------ mc_packet.c */
size_t mc_utf8_prefix(const char *s, size_t max);
void mc_copy_text(char *d, size_t dsz, const char *s, size_t n);
uint32_t mc_fnv(const uint8_t *p, size_t n);
void mc_pkt_hash(uint8_t type, const uint8_t *pl, int n, uint8_t out[MC_HASH_LEN]);
bool mc_seen(const uint8_t h[MC_HASH_LEN]);
void mc_mark(const uint8_t h[MC_HASH_LEN]);
int  mc_tx(uint8_t type, uint8_t route, uint8_t path_len, const uint8_t *path,
           const uint8_t *pl, int n, int delay_ms, uint8_t *hash_out);
void mc_rx(const uint8_t *raw, int len, int rssi, int snr);

/* ------------------------------------------------------------- mc_crypt.c */
int mc_encrypt(const uint8_t secret[32], uint8_t *dst, const uint8_t *src, int n);
int mc_decrypt(const uint8_t secret[32], uint8_t *dst, const uint8_t *src, int n);
mc_peer_t *mc_peer_find(const uint8_t key[32]);
mc_peer_t *mc_peer_get(const uint8_t key[32]);
mc_peer_t *mc_peer_peek(const uint8_t key[32]);

/* ------------------------------------------------------------ mc_advert.c */
void mc_send_advert(int delay_ms, bool flood);
void mc_rx_advert(const uint8_t *pl, int n, const uint8_t h[MC_HASH_LEN], int hops, int rssi, int snr);

/* ------------------------------------------------------------ mc_direct.c */
void mc_rx_ack(const uint8_t *crc, bool flood, uint8_t path_len, const uint8_t *path);
void mc_rx_datagram(const mc_pkt_t *k, const uint8_t h[MC_HASH_LEN], int rssi, int snr);
uint32_t mc_dm_send(uint32_t to, const char *text);
void mc_dm_tick(uint32_t now_ms);
uint32_t mc_dm_wait_ms(uint32_t id, bool *flood);
void mc_dm_forget(uint32_t to);

/* ----------------------------------------------------------- mc_channel.c */
int mc_chan_count(void);
const char *mc_chan_name(int i);
bool mc_chan_secret(int i, uint8_t secret[32], uint8_t *hash);
void mc_rx_group(const mc_pkt_t *k, const uint8_t h[MC_HASH_LEN]);
uint32_t mc_chan_send(int chan, const char *text);

/* ------------------------------------------- mc_companion*.c (phone app link) */
/* what the rest of the module tells the phone link about; each is cheap when no phone ever connects */
void mc_comp_tick(uint32_t now_ms);
void mc_comp_advert(mesh_node_t *nd, bool is_new);
void mc_comp_node_removed(const mesh_node_t *nd);
void mc_comp_path(const uint8_t key[32]);
void mc_comp_acked(uint32_t id);
void mc_comp_rx_dm(const mc_pkt_t *k, const mesh_node_t *nd, uint8_t txt_type, uint32_t ts,
                   const uint8_t *author, const char *text, int tl);
void mc_comp_rx_chan(const mc_pkt_t *k, int chan, uint32_t ts, const char *text);

#endif
