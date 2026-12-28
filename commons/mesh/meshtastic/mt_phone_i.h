/* BlackDeck - Meshtastic protocol module, phone app link: internal declarations.
 *
 * Included by mt_i.h (after the types it uses), never on its own. The session state itself
 * (mt_phone_t) is in mt_i.h, because it is a member of the module state. */
#ifndef BD_MT_PHONE_I_H
#define BD_MT_PHONE_I_H

/* A MeshPacket for the phone app, as given to mt_phone_packet(). */
typedef struct {
    uint32_t from, to, id;
    uint8_t  chan;                           /* channel index */
    uint8_t  hop_limit, hop_start;
    uint8_t  next_hop, relay;
    bool     want_ack, via_mqtt, pki;
    bool     heard;                          /* it came from outside: rssi, snr, rx_time are meaningful */
    int      rssi, snr_db;
    const uint8_t *data;                     /* the encoded Data message */
    int      data_n;
} mt_ph_pkt_t;

/* mt_phone.c */
extern uint8_t mt_ph_frame[MT_PH_FRAME_MAX];
void mt_phone_start(void);
void mt_phone_tick(uint32_t now);
void mt_phone_push(const mt_pbw_t *w);
void mt_phone_settings_changed(void);
void mt_phone_transaction(bool open);

/* mt_phone_pkt.c */
extern const mt_out_t *mt_phone_out;         /* the app's text packet mt_send() is to send, else NULL */
void mt_phone_put_queue_status(mt_pbw_t *w, uint8_t res, uint32_t id);
void mt_phone_to_radio_packet(const uint8_t *msg, int len);
void mt_phone_rx(const mt_rx_t *rx);
void mt_phone_sent_text(uint32_t to, int chan, uint32_t id, const char *text);
void mt_phone_local_ack(uint32_t req_id, uint8_t err);
void mt_phone_packet(const mt_ph_pkt_t *p);
void mt_phone_reply(uint32_t req_id, uint32_t port, const uint8_t *payload, int plen);
void mt_phone_notify(uint32_t reply_id, const char *text);

/* mt_phone_cfg.c: each writes the body of one message describing us */
enum { MT_PH_CHANNELS = 8, MT_PH_CONFIGS = 10, MT_PH_MODULES = 13 };
void mt_phcfg_my_info(mt_pbw_t *w);
void mt_phcfg_user(mt_pbw_t *w, const mesh_node_t *n);
void mt_phcfg_node(mt_pbw_t *w, const mesh_node_t *n);
void mt_phcfg_metadata(mt_pbw_t *w);
void mt_phcfg_channel(mt_pbw_t *w, int i);
void mt_phcfg_config(mt_pbw_t *w, int which);
void mt_phcfg_module(mt_pbw_t *w, int which);

/* mt_phone_admin.c */
bool mt_phone_admin(uint32_t req_id, const uint8_t *msg, int len, bool want_response);

#endif
