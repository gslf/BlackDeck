/* BlackDeck - MeshCore module: the phone app link, declarations shared by mc_companion*.c.
 *
 * The official MeshCore phone app talks to a "companion radio" over Bluetooth LE
 * (Nordic UART style service; the HAL moves the frames, see hal_bt_link_* in
 * hal/hal.h). One GATT write is one command frame, one notification is one
 * response or push frame. This header has the frame codes and layouts and the
 * state of the link; the four files implement the device side:
 *
 *   mc_companion.c           link state, frame queue to the phone, command dispatch
 *   mc_companion_dev.c       identity, radio, clock, name, battery and channel commands
 *   mc_companion_contacts.c  the node table presented as the app's contact list
 *   mc_companion_msg.c       sending texts for the app, delivery confirmations,
 *                            the queue of received messages the app fetches
 *
 * Protocol read from github.com/meshcore-dev/MeshCore, branch main, commit
 * a2921870ce519bc05db29e1a8aa6d717ba19624c (3 Dec 2026, FIRMWARE_VER_CODE 14, "v1.19.0"):
 *   examples/companion_radio/MyMesh.cpp   the codes below, handleCmdFrame(), the push frames,
 *                                         the offline queue, checkSerialInterface()
 *   examples/companion_radio/MyMesh.h     table sizes, FIRMWARE_VER_CODE
 *   src/helpers/BaseSerialInterface.h     MAX_FRAME_SIZE
 *   src/helpers/ContactInfo.h             contact flags
 *   docs/companion_protocol.md            GATT service, handshake order, frame tables
 * Where the document and MyMesh.cpp disagree (reply to a channel text, layout of the
 * "send confirmed" push) the source code is followed.
 *
 * ---- frames (all integers little-endian) ----
 * Handshake as the app does it: APP_START -> SELF_INFO, DEVICE_QUERY -> DEVICE_INFO,
 * SET_DEVICE_TIME, GET_CONTACTS -> CONTACTS_START, CONTACT..., END_OF_CONTACTS,
 * GET_CHANNEL for every slot, SYNC_NEXT_MESSAGE until NO_MORE_MESSAGES.
 *
 *   APP_START         01 reserved[7] app name            -> SELF_INFO
 *   SELF_INFO         05 adv_type tx_dbm max_dbm pub[32] lat[4] lon[4] (deg * 1e6) multi_acks
 *                     loc_policy telemetry_mode manual_add freq[4] (kHz) bw[4] (Hz) sf cr name
 *   DEVICE_QUERY      16 app_protocol_ver                -> DEVICE_INFO
 *   DEVICE_INFO       0D fw_ver max_contacts/2 max_channels ble_pin[4] build[12] model[40]
 *                     version[20] client_repeat path_hash_mode
 *   GET_CONTACTS      04 [since[4]]                      -> CONTACTS_START count[4], then one
 *                     CONTACT per contact with lastmod > since, then END_OF_CONTACTS lastmod[4]
 *   CONTACT           03 pub[32] type flags out_path_len out_path[64] name[32] last_advert[4]
 *                     lat[4] lon[4] lastmod[4]           (also ADD_UPDATE_CONTACT 09 and the
 *                     NEW_ADVERT 8A push; in a command the fields after last_advert are optional)
 *   SEND_TXT_MSG      02 txt_type attempt ts[4] pub_prefix[6] text
 *                                                        -> SENT flood[1] expected_ack[4] timeout_ms[4]
 *   SEND_CHANNEL_TXT  03 txt_type channel ts[4] text     -> OK
 *   SYNC_NEXT_MESSAGE 0A                                 -> one queued message or NO_MORE_MESSAGES
 *   CONTACT_MSG_V3    10 snr*4 0 0 pub_prefix[6] path_len txt_type ts[4] [author[4] if signed] text
 *   CHANNEL_MSG_V3    11 snr*4 0 0 channel path_len txt_type ts[4] "name: text"
 *                     (apps that asked for protocol < 3 get codes 07 / 08 without the three
 *                     bytes after the code; path_len is 0xFF when the packet was not flooded)
 *   GET_CHANNEL       1F idx                             -> CHANNEL_INFO 12 idx name[32] key[16]
 *   SET_CHANNEL       20 idx name[32] key[16]            -> OK
 *   BATT_AND_STORAGE  14                                 -> 0C mV[2] used_kB[4] total_kB[4]
 *   pushes            80 pub[32] advert of a known contact; 81 pub[32] route changed;
 *                     82 ack[4] trip_ms[4] message delivered; 83 messages waiting;
 *                     8F pub[32] contact deleted on the device
 *   errors            01 code
 */
#ifndef BD_MC_COMPANION_I_H
#define BD_MC_COMPANION_I_H

#include "mesh/meshcore/mc_i.h"

/* commands (app -> device), first byte of the frame: CMD_* in MyMesh.cpp */
enum {
    MC_CMD_APP_START = 1, MC_CMD_SEND_TXT_MSG, MC_CMD_SEND_CHANNEL_TXT_MSG, MC_CMD_GET_CONTACTS,
    MC_CMD_GET_DEVICE_TIME, MC_CMD_SET_DEVICE_TIME, MC_CMD_SEND_SELF_ADVERT, MC_CMD_SET_ADVERT_NAME,
    MC_CMD_ADD_UPDATE_CONTACT, MC_CMD_SYNC_NEXT_MESSAGE, MC_CMD_SET_RADIO_PARAMS, MC_CMD_SET_RADIO_TX_POWER,
    MC_CMD_RESET_PATH, MC_CMD_SET_ADVERT_LATLON, MC_CMD_REMOVE_CONTACT, MC_CMD_SHARE_CONTACT,
    MC_CMD_EXPORT_CONTACT, MC_CMD_IMPORT_CONTACT, MC_CMD_REBOOT, MC_CMD_GET_BATT_AND_STORAGE,
    MC_CMD_SET_TUNING_PARAMS, MC_CMD_DEVICE_QUERY, MC_CMD_EXPORT_PRIVATE_KEY, MC_CMD_IMPORT_PRIVATE_KEY,
    MC_CMD_SEND_RAW_DATA, MC_CMD_SEND_LOGIN, MC_CMD_SEND_STATUS_REQ, MC_CMD_HAS_CONNECTION, MC_CMD_LOGOUT,
    MC_CMD_GET_CONTACT_BY_KEY, MC_CMD_GET_CHANNEL, MC_CMD_SET_CHANNEL
};

/* responses (device -> app, answer to a command): RESP_CODE_* in MyMesh.cpp */
enum {
    MC_RESP_OK, MC_RESP_ERR, MC_RESP_CONTACTS_START, MC_RESP_CONTACT, MC_RESP_END_OF_CONTACTS,
    MC_RESP_SELF_INFO, MC_RESP_SENT, MC_RESP_CONTACT_MSG_RECV, MC_RESP_CHANNEL_MSG_RECV, MC_RESP_CURR_TIME,
    MC_RESP_NO_MORE_MESSAGES, MC_RESP_EXPORT_CONTACT, MC_RESP_BATT_AND_STORAGE, MC_RESP_DEVICE_INFO,
    MC_RESP_PRIVATE_KEY, MC_RESP_DISABLED, MC_RESP_CONTACT_MSG_RECV_V3, MC_RESP_CHANNEL_MSG_RECV_V3,
    MC_RESP_CHANNEL_INFO
};

/* pushes (device -> app, not tied to a command): PUSH_CODE_* in MyMesh.cpp */
enum {
    MC_PUSH_ADVERT = 0x80,                   /* a known contact advertised: pub[32] */
    MC_PUSH_PATH_UPDATED = 0x81,             /* the route to a contact changed: pub[32] */
    MC_PUSH_SEND_CONFIRMED = 0x82,           /* a direct message was acknowledged: ack[4] trip_ms[4] */
    MC_PUSH_MSG_WAITING = 0x83,              /* received messages are queued: fetch with SYNC_NEXT_MESSAGE */
    MC_PUSH_NEW_ADVERT = 0x8A,               /* a node not yet in the contact list: a whole CONTACT frame */
    MC_PUSH_CONTACT_DELETED = 0x8F           /* a contact was deleted on the device: pub[32] */
};

/* error codes, second byte of an ERR frame: ERR_CODE_* in MyMesh.cpp */
enum {
    MC_ERR_UNSUPPORTED_CMD = 1, MC_ERR_NOT_FOUND, MC_ERR_TABLE_FULL, MC_ERR_BAD_STATE, MC_ERR_FILE_IO,
    MC_ERR_ILLEGAL_ARG
};

#define MC_COMP_FRAME      176               /* longest frame, bytes (MAX_FRAME_SIZE) */
#define MC_COMP_VER        10                /* FIRMWARE_VER_CODE we answer with: the frames above are
                                                complete up to the v10 fields of DEVICE_INFO */
#define MC_COMP_V3         3                 /* app protocol version from which messages carry the SNR */
#define MC_COMP_OUTQ       8                 /* frames waiting for room in the HAL's queue */
#define MC_COMP_MSGQ       16                /* received messages kept for the app (OFFLINE_QUEUE_SIZE) */
#define MC_COMP_SENT       8                 /* app messages waiting for an ACK (EXPECTED_ACK_TABLE_SIZE) */
#define MC_COMP_PREFIX     6                 /* bytes of a public key that name a contact in a message */
#define MC_COMP_NAME       32                /* name field of a contact / channel frame */
#define MC_COMP_KEY        16                /* channel key bytes */
#define MC_COMP_NO_PATH    0xFF              /* path_len: no route (contact) / not flooded (message) */
#define MC_COMP_FLAG_FAV   1                 /* contact flags: favourite (ContactInfo::isFav) */
/* a CONTACT frame, and the shortest ADD_UPDATE_CONTACT command (up to last_advert) */
#define MC_COMP_CONTACT_LEN  (1 + MC_PUB_LEN + 3 + MC_MAX_PATH + MC_COMP_NAME + 16)
#define MC_COMP_CONTACT_MIN  (1 + MC_PUB_LEN + 3 + MC_MAX_PATH + MC_COMP_NAME + 4)

/* one frame of the companion protocol */
typedef struct {
    uint8_t len;
    uint8_t buf[MC_COMP_FRAME];
} mc_frame_t;

/* State of the phone link. The session part is reset whenever a phone connects;
 * the received messages wait for the next connection. */
typedef struct {
    /* ---- session ---- */
    uint8_t    up;                           /* a phone was connected at the last tick */
    uint8_t    started;                      /* the app sent APP_START: pushes may be sent */
    uint8_t    app_ver;                      /* protocol version the app asked for (DEVICE_QUERY) */
    uint8_t    tickle;                       /* a "messages waiting" push is due */
    uint8_t    removing;                     /* a REMOVE_CONTACT command is being carried out */
    uint8_t    iter_on;                      /* a contact list is being sent */
    int16_t    iter_pos;                     /* ... next index in the node table */
    uint32_t   iter_since, iter_lastmod;     /* ... only contacts changed after; newest one sent */
    mc_frame_t out[MC_COMP_OUTQ];            /* ring of frames the HAL had no room for */
    uint8_t    out_head, out_n;
    struct {                                 /* direct messages sent for the app; id 0 = free */
        uint32_t id, to, app_ts, hash, sent_ms;  /* core id = expected ACK; node; the app's stamp;
                                                    text fingerprint; hal_ms() when sent */
    } sent[MC_COMP_SENT];
    uint8_t    sent_next;
    /* ---- kept across connections ---- */
    mc_frame_t msgs[MC_COMP_MSGQ];           /* received messages, oldest first, in the V3 layout */
    uint8_t    msg_n;
} mc_comp_t;
extern mc_comp_t mc_comp;

/* --------------------------------------------------------- mc_companion.c */
bool mc_comp_out(const uint8_t *f, int len);
void mc_comp_ok(void);
void mc_comp_err(uint8_t code);
void mc_comp_push_key(uint8_t code, const uint8_t key[32]);

/* ----------------------------------------------------- mc_companion_dev.c */
void mc_comp_cmd_app_start(void);
void mc_comp_cmd_device_query(const uint8_t *cmd);
void mc_comp_cmd_get_time(void);
void mc_comp_cmd_set_time(const uint8_t *cmd);
void mc_comp_cmd_set_name(const uint8_t *cmd, int len);
void mc_comp_cmd_battery(void);
void mc_comp_cmd_get_channel(const uint8_t *cmd);
void mc_comp_cmd_set_channel(const uint8_t *cmd, int len);

/* ------------------------------------------------ mc_companion_contacts.c */
bool mc_comp_listed(const mesh_node_t *nd);
mesh_node_t *mc_comp_contact(const uint8_t *key, int n);
void mc_comp_contacts_step(void);
void mc_comp_cmd_get_contacts(const uint8_t *f, int len);
void mc_comp_cmd_get_contact(const uint8_t *f, int len);
void mc_comp_cmd_add_contact(const uint8_t *f, int len);
void mc_comp_cmd_remove_contact(const uint8_t *f, int len);
void mc_comp_cmd_reset_path(const uint8_t *f, int len);

/* ----------------------------------------------------- mc_companion_msg.c */
void mc_comp_cmd_send_txt(const uint8_t *f, int len);
void mc_comp_cmd_send_chan(const uint8_t *f, int len);
void mc_comp_cmd_sync_next(void);

#endif
