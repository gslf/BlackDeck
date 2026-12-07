/* BlackDeck - MeshCore protocol module (chat/companion node, never repeats).
 *
 * Protocol read from github.com/meshcore-dev/MeshCore, branch main,
 * commit 75b04ef06def54b348400cb1b138afb6749ffd4f (14 Nov 2026; newest release
 * tags at that time: companion-v1.9.0 / room-server-v1.9.0). Files: docs/packet_format.md,
 * docs/payloads.md, src/Packet.{h,cpp}, src/Mesh.cpp, src/Dispatcher.cpp, src/Utils.cpp,
 * src/Identity.{h,cpp}, src/MeshCore.h, src/helpers/BaseChatMesh.cpp, AdvertDataHelpers.{h,cpp},
 * TxtDataHelpers.h, ContactInfo.h, SimpleMeshTables.h, radiolib/CustomSX1262.h,
 * radiolib/RadioLibWrappers.h, examples/companion_radio/MyMesh.cpp, platformio.ini.
 * Radio presets: https://api.meshcore.nz/api/v1/config (the list the stock apps show), read 30 Nov 2026.
 *
 * ---- radio (SX1262) ----
 *   sync word 0x12 (RADIOLIB_SX126X_SYNC_WORD_PRIVATE), explicit header, CRC on (setCRC(1)),
 *   normal IQ, preamble 16 symbols for SF >= 9 and 32 symbols for SF <= 8
 *   (RadioLibWrapper::preambleLengthForSF; older releases always used 16).
 *   Repo default (platformio.ini): 869.618 MHz / BW 62.5 kHz / SF 8, CR 5 unless LORA_CR is set.
 *
 * ---- wire format ----
 *   [header][transport codes 4, only route 0/3][path_len][path][payload <= 184]
 *   header   = ver<<6 | payload_type<<2 | route      (only ver 0 is accepted)
 *   route    : 0 transport flood, 1 flood, 2 direct, 3 transport direct
 *   path_len = (hash_size-1)<<6 | hash_count ; hash_size 1..3, count*size <= 64
 *   node hash = first byte(s) of the Ed25519 public key
 *   packet hash (duplicate table, 160 entries) = SHA256(payload_type || payload)[0..8]
 *
 *   ADVERT   pub[32] ts[4 LE] sig[64] appdata[<=32]; sig = Ed25519(pub || ts || appdata)
 *            appdata = flags [lat i32 LE, lon i32 LE (deg*1e6) if 0x10] [u16 if 0x20] [u16 if 0x40]
 *                      [name if 0x80]
 *            flags low nibble: 1 chat, 2 repeater, 3 room server, 4 sensor
 *   TXT_MSG / PATH / REQ / RESPONSE   dest_hash[1] src_hash[1] MAC[2] ciphertext
 *   GRP_TXT  channel_hash[1] MAC[2] ciphertext ; channel_hash = SHA256(key16)[0]
 *   ACK      crc[4] (+ 2 more bytes from current firmware: attempt, random)
 *   cipher   AES-128-ECB, key = secret[0..16], plaintext zero padded to 16;
 *            MAC = HMAC-SHA256(key = secret[0..32], ciphertext)[0..2]  (encrypt-then-MAC)
 *            secret = X25519(our Ed25519 key, peer Ed25519 key) (orlp ed25519_key_exchange);
 *            for a channel: the 16-byte key followed by 16 zero bytes
 *   text     ts[4 LE] flags[1] text ; flags = txt_type<<2 | attempt&3 ; type 0 plain, 2 signed (4-byte
 *            author prefix before the text); attempt > 3 is appended as "\0" attempt after the text
 *   channel  ts[4 LE] 0 "sender name: text"       (text part <= 160 bytes, MAX_TEXT_LEN)
 *   ack crc  SHA256(ts || flags || text || sender pub[32])[0..4]
 *   PATH     plaintext: path_len path extra_type[1] extra ; extra_type 3 = bundled ACK, 0xFF = 4 random bytes
 *   Public channel key (base64 "izOH6cXN6mrJ5e26oRXNcg=="): 8b3387e9c5cdea6ac9e5edbaa115cd72, hash 0x11
 *
 * ---- timing (BaseChatMesh.cpp, companion_radio/MyMesh.cpp) ----
 *   ACK / path return 200 ms after a text, reciprocal path 500 ms, return-path retry 3000 ms
 *   ack timeout: flood 500 + 16 * airtime ; direct 500 + (6 * airtime + 250) * (hops + 1)
 *
 * ---- phone app ----
 *   The official MeshCore app can use this device as its radio over Bluetooth LE: the device
 *   side of the companion protocol is in mc_companion*.c (frame formats in mc_companion_i.h).
 *
 * Not implemented: repeating, transport-code scoping on send, REQ/RESPONSE (telemetry, status),
 * ANON_REQ (room server / repeater login), GRP_DATA, TRACE, CONTROL discovery.
 *
 * ---- files ----
 *   This file: module state, the timestamp clock and the mesh_proto_t table handed to mesh.c.
 *   The rest of the module is listed in mc_i.h.
 */
#include "mesh/meshcore/mc_i.h"

/* ---------------------------------------------------------------- state */
mc_state_t mc_state;

/* ---------------------------------------------------------------- clock */
/* Unix time is mesh_now() when the core has it. Without a clock we run a free
 * counter: seeded at MC_TS_FLOOR (what a stock ESP32 node boots with), pulled
 * forward by the largest plausible timestamp carried by an authenticated packet
 * (signed advert, MACed direct message), advancing with hal_ms(). Whatever the
 * source, a timestamp we emit is always greater than the previous one, because
 * stock nodes drop an advert whose timestamp is not newer than the last one
 * they stored for that key. */

/* Best guess of the current unix time: the real clock, else the last timestamp
 * heard plus the time elapsed since, else 0. */
uint32_t mc_time(void)
{
    uint32_t t = mesh_now();
    if (t)
        return t;
    if (mc_state.ts_base)
        return mc_state.ts_base + (hal_ms() - mc_state.ts_base_ms) / 1000;
    return 0;
}

/* The timestamp for a packet we are about to send: strictly greater than every
 * one handed out before. */
uint32_t mc_next_ts(void)
{
    uint32_t t = mc_time();
    if (t < MC_TS_FLOOR)
        t = MC_TS_FLOOR + hal_ms() / 1000;
    if (t <= mc_state.ts_last)
        t = mc_state.ts_last + 1;
    return mc_state.ts_last = t;
}

/* The core keeps the last timestamp on flash, so a reboot without a clock never
 * goes back in time: it reads it here ... */
uint32_t mc_ts_get(void)
{
    return mc_state.ts_last;
}

/* ... and gives it back after a boot. Only ever moves the clock forward, and
 * ignores implausible values. */
void mc_ts_set(uint32_t ts)
{
    if (ts > mc_state.ts_last && ts < MC_TS_CEIL)
        mc_state.ts_last = ts;
}

/* An authenticated packet carried the timestamp ts: when we have no clock of our
 * own and it is plausible and ahead of our guess, adopt it. */
void mc_time_heard(uint32_t ts)
{
    if (mesh_now() || ts < MC_TS_FLOOR || ts > MC_TS_CEIL)
        return;
    if (ts > mc_time()) {
        mc_state.ts_base = ts;
        mc_state.ts_base_ms = hal_ms();
    }
}

/* ------------------------------------------------------ module interface */

/* 32 random bits */
static uint32_t mc_rnd32(void)
{
    uint8_t b[4];
    mesh_random(b, 4);
    return mc_rd32le(b);
}

/* mesh_proto_t.start: forget everything except the clock and the message
 * counter, and schedule the first advert. */
static void mc_start(void)
{
    uint32_t last = mc_state.ts_last, base = mc_state.ts_base, base_ms = mc_state.ts_base_ms;
    uint32_t seq = mc_state.seq;
    memset(&mc_state, 0, sizeof mc_state);
    mc_state.ts_last = last;
    mc_state.ts_base = base;
    mc_state.ts_base_ms = base_ms;
    mc_state.seq = seq;

    mc_state.hash_sz = mc_radio_hash_size();

    /* the jitter keeps devices switched on together from advertising at the same instant */
    mc_state.next_adv_ms = hal_ms() + MC_ADV_FIRST_MS + mc_rnd32() % 4000;
    mc_state.adv_armed = 1;
}

/* mesh_proto_t.tick: the periodic advert, the retries of unacknowledged
 * direct messages and the phone app link. */
static void mc_tick(uint32_t now_ms)
{
    if (mc_state.adv_armed && mc_after(now_ms, mc_state.next_adv_ms))
        mc_send_advert(0, true);
    mc_dm_tick(now_ms);
    mc_comp_tick(now_ms);
}

/* mesh_proto_t.send: a channel message (to = MESH_BROADCAST) or a direct one.
 * Returns the message id later reported through mesh_acked(), 0 on failure. */
static uint32_t mc_send(uint32_t to, int chan, const char *text)
{
    if (!text || !text[0])
        return 0;
    if (to == MESH_BROADCAST)
        return mc_chan_send(chan, text);
    return mc_dm_send(to, text);
}

/* mesh_proto_t.announce: send our advert now. */
static void mc_announce(void)
{
    mc_send_advert(0, true);
}

/* mesh_proto_t.can_dm: direct messages need the node's public key, i.e. its advert. */
static bool mc_can_dm(const mesh_node_t *n)
{
    return n && n->has_key;
}

/* mesh_proto_t.node_removed: the user (on the device or in the phone app) deletes
 * node `id`: forget its shared secret and route and the messages waiting for it,
 * and let the phone app know. */
static void mc_node_removed(uint32_t id)
{
    const mesh_node_t *nd = mesh_node_find(id);
    mc_dm_forget(id);
    if (!nd || !nd->has_key)
        return;
    mc_peer_t *p = mc_peer_peek(nd->key);
    if (p)
        memset(p, 0, sizeof *p);
    mc_comp_node_removed(nd);
}

const mesh_proto_t mesh_mc = {
    .name = "MeshCore",
    .radio = mc_radio,
    .start = mc_start,
    .rx = mc_rx,
    .tick = mc_tick,
    .send = mc_send,
    .announce = mc_announce,
    .chan_count = mc_chan_count,
    .chan_name = mc_chan_name,
    .can_dm = mc_can_dm,
    .node_removed = mc_node_removed,
};
