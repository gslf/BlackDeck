/* BlackDeck - Meshtastic module: the MQTT gateway (mqtt/MQTT.cpp). The connection itself is the
 * core's business (mesh/mqtt.c); here are the topics and the ServiceEnvelope messages.
 *
 * Topic: <root>/2/e/<channel or "PKI">/!<gateway id>; payload ServiceEnvelope { MeshPacket with the
 * encrypted bytes as on air, channel_id, gateway_id }. The region in the topic is part of the
 * configured root in the firmware ("msh/EU_868"); we add it ourselves.
 * Uplink (onSend): not what came from MQTT; of other nodes' packets on a non-private server only
 * those with Data.bitfield bit 0 (ok_to_mqtt); never RANGE_TEST / DETECTION_SENSOR on the default
 * server; PKI DMs go to the "PKI" channel id. (Those rules are applied by the callers, in mt_rx.c
 * and mt_send.c.)
 * Downlink (onReceiveProto): channel_id must be "PKI" or one of ours; gateway_id == ours and
 * from == us are dropped; hop_limit / hop_start > 7 dropped; decoded packets dropped
 * (encryption_enabled); then the packet is rebuilt as if heard on air, with via_mqtt set, and goes
 * through mt_handle(). */
#include "mesh/meshtastic/mt_i.h"

#define MQ_HOST_MAX     48                   /* size of mcfg.mqtt_host */
#define MQ_TOPIC_MAX    80                   /* size of a topic buffer (mesh_proto_t.mqtt_subs) */
#define MQ_ENVELOPE_MAX 1024                 /* largest ServiceEnvelope we look at */
#define MQ_DEFAULT_HOST "mqtt.meshtastic.org"
#define MQ_PKI_CHANNEL  "PKI"                /* channel id of PKI direct messages */
#define MQ_GATEWAY_ID_MAX 16                 /* longest gateway id we accept */

/* Field numbers of the ServiceEnvelope message (mqtt.proto). */
enum { ENV_PACKET = 1, ENV_CHANNEL_ID = 2, ENV_GATEWAY_ID = 3 };

static uint8_t mq_pkt[MESH_PKT_MAX + 16];    /* a packet rebuilt from an MQTT envelope */
static uint8_t mq_meshpacket[400];           /* MeshPacket being published */
static uint8_t mq_envelope[480];             /* ServiceEnvelope being published */

/* True when the gateway is on and set to pass what we send and hear to the broker. */
bool mt_mq_uplinking(void)
{
    return mcfg.mqtt_on && mcfg.mqtt_up;
}

/* Copy a settings string, which may fill its field without a terminating 0, as a C string. */
static void cfg_str(char *dst, size_t cap, const char *src, size_t srccap)
{
    size_t n = 0;
    while (n < srccap && n + 1 < cap && src[n])
        n++;
    memcpy(dst, src, n);
    dst[n] = 0;
}

/* The configured broker host name, without the ":port" part. */
static void mq_host(char host[MQ_HOST_MAX])
{
    cfg_str(host, MQ_HOST_MAX, mcfg.mqtt_host, sizeof mcfg.mqtt_host);
    char *colon = strchr(host, ':');
    if (colon)
        *colon = 0;
}

/* isDefaultServer(): the broker is the public Meshtastic one (also when none is configured). */
bool mt_mq_default_server(void)
{
    char host[MQ_HOST_MAX];
    mq_host(host);
    return !host[0] || !strcmp(host, MQ_DEFAULT_HOST);
}

/* isPrivateIpAddress(): the broker is on a private network. Only a literal IPv4 address counts. */
bool mt_mq_private_server(void)
{
    char host[MQ_HOST_MAX];
    unsigned a[4] = { 0 }, k = 0, digits = 0;    /* the four numbers, which one we are in, its digits so far */
    mq_host(host);
    for (const char *c = host; ; c++) {
        if (*c >= '0' && *c <= '9') {
            a[k] = a[k] * 10 + (unsigned)(*c - '0');
            if (++digits > 3 || a[k] > 255)
                return false;
        } else if ((*c == '.' && k < 3 && digits) || (!*c && k == 3 && digits)) {
            if (!*c)
                break;                       /* end of the string after the fourth number */
            k++;
            digits = 0;
        } else {
            return false;
        }
    }
    uint32_t ip = a[0] << 24 | a[1] << 16 | a[2] << 8 | a[3];
    return (ip & 0xffff0000) == (192u << 24 | 168u << 16) ||     /* 192.168.0.0/16 */
           (ip & 0xfff00000) == (172u << 24 | 16u << 16) ||      /* 172.16.0.0/12 */
           (ip & 0xffff0000) == (169u << 24 | 254u << 16) ||     /* 169.254.0.0/16 link-local */
           (ip & 0xff000000) == (10u << 24) ||                   /* 10.0.0.0/8 */
           ip == (127u << 24 | 1) ||                             /* 127.0.0.1 */
           (ip & 0xffc00000) == (100u << 24 | 64u << 16);        /* 100.64.0.0/10 carrier-grade NAT */
}

/* Build the topic "<root>/<REGION>/2/e/<channel>/<last>" in out.
 * False if we have no region or the channel name would not make a clean topic. */
static bool mq_topic(char out[MQ_TOPIC_MAX], const char *chan, const char *last)
{
    char root[17];
    if (mcfg.region >= mesh_n_regions || !mesh_regions[mcfg.region].name)
        return false;
    const char *region = mesh_regions[mcfg.region].name;
    if (!strcmp(region, "UNSET"))
        return false;
    if (!strcmp(region, "UK_868"))
        region = "EU_868";                   /* not a firmware region: UK nodes run EU_868 */
    cfg_str(root, sizeof root, mcfg.mqtt_root, sizeof mcfg.mqtt_root);
    /* no topic separators or wildcards from the settings; the length check keeps the topic in 80 bytes */
    if (!chan[0] || strpbrk(chan, "/+#") || strpbrk(root, "+#") || strlen(region) > 12)
        return false;
    snprintf(out, MQ_TOPIC_MAX, "%s/%s/2/e/%s/%s", root[0] ? root : "msh", region, chan, last);
    return true;
}

/* mesh_proto_t.mqtt_subs, MQTT::sendSubscriptions(): the topics to subscribe to - one per distinct
 * channel name plus the PKI topic. Fills up to max topics and returns their number. */
int mt_mqtt_subs(char (*topics)[80], int max)
{
    int n = 0;
    if (!topics || max <= 0 || !mcfg.mqtt_on)
        return 0;
    for (int i = 0; i < mt_chan_n() && n < max; i++) {
        /* PKI before the secondaries: max may be small */
        if (i == 1 && n < max && mq_topic(topics[n], MQ_PKI_CHANNEL, "+"))
            n++;
        bool dup = false;                    /* an earlier channel has the same name */
        for (int k = 0; k < i; k++) {
            if (!strcmp(mt_chan_label(k), mt_chan_label(i)))
                dup = true;
        }
        if (!dup && n < max && mq_topic(topics[n], mt_chan_label(i), "+"))
            n++;
    }
    if (mt_chan_n() == 1 && n < max && mq_topic(topics[n], MQ_PKI_CHANNEL, "+"))
        n++;
    return n;
}

/* MQTT::onSend(): publish one ServiceEnvelope with the packet exactly as it is on air
 * (encryption_enabled, the default). Nothing happens when the uplink is off, the broker is not
 * connected, or the packet itself came from a broker.
 * chan_id: the channel name, or "PKI"; pki: it is a PKI packet; rssi / snr_db: how we heard it
 * (0 for our own packets). */
void mt_mq_uplink(const uint8_t *pkt, int len, const char *chan_id, bool pki, int rssi, int snr_db)
{
    char topic[MQ_TOPIC_MAX], gateway[12];
    if (!mt_mq_uplinking() || !mesh_mqtt_up() || len < MT_HDR || len > MESH_PKT_MAX ||
        (pkt[MT_OFF_FLAGS] & MT_FLAG_VIA_MQTT))
        return;
    snprintf(gateway, sizeof gateway, "!%08x", (unsigned)mt_s.me);
    if (!mq_topic(topic, chan_id, gateway))
        return;
    uint8_t flags = pkt[MT_OFF_FLAGS];
    mt_pbw_t w = { mq_meshpacket, 0, sizeof mq_meshpacket, false };
    mt_pbw_t e = { mq_envelope, 0, sizeof mq_envelope, false };
    /* the MeshPacket: the header fields one by one (zero values left out), the payload still encrypted */
    mt_pbw_f32(&w, MT_MP_FROM, mt_get32(pkt + MT_OFF_FROM));
    mt_pbw_f32(&w, MT_MP_TO, mt_get32(pkt + MT_OFF_TO));
    if (pkt[MT_OFF_CHASH])
        mt_pbw_u(&w, MT_MP_CHANNEL, pkt[MT_OFF_CHASH]);
    mt_pbw_bytes(&w, MT_MP_ENCRYPTED, pkt + MT_HDR, (size_t)(len - MT_HDR));
    mt_pbw_f32(&w, MT_MP_ID, mt_get32(pkt + MT_OFF_ID));
    if (mesh_now())
        mt_pbw_f32(&w, MT_MP_RX_TIME, mesh_now());
    if (snr_db)
        mt_pbw_float(&w, MT_MP_RX_SNR, (float)snr_db);
    if (flags & MT_FLAG_HOP_MASK)
        mt_pbw_u(&w, MT_MP_HOP_LIMIT, flags & (unsigned)MT_FLAG_HOP_MASK);
    if (flags & MT_FLAG_WANT_ACK)
        mt_pbw_u(&w, MT_MP_WANT_ACK, 1);
    if (rssi)
        mt_pbw_u(&w, MT_MP_RX_RSSI, (uint64_t)(int64_t)rssi);
    if (flags >> MT_FLAG_START_SHIFT)
        mt_pbw_u(&w, MT_MP_HOP_START, (uint32_t)flags >> MT_FLAG_START_SHIFT);
    if (pki)
        mt_pbw_u(&w, MT_MP_PKI_ENCRYPTED, 1);
    if (pkt[MT_OFF_NEXT_HOP])
        mt_pbw_u(&w, MT_MP_NEXT_HOP, pkt[MT_OFF_NEXT_HOP]);
    if (pkt[MT_OFF_RELAY])
        mt_pbw_u(&w, MT_MP_RELAY_NODE, pkt[MT_OFF_RELAY]);
    /* the envelope around it */
    mt_pbw_bytes(&e, ENV_PACKET, mq_meshpacket, (size_t)w.n);
    mt_pbw_bytes(&e, ENV_CHANNEL_ID, chan_id, strlen(chan_id));
    mt_pbw_bytes(&e, ENV_GATEWAY_ID, gateway, strlen(gateway));
    if (w.ovf || e.ovf)
        return;
    mesh_mqtt_pub(topic, mq_envelope, e.n);
}

/* Compare two strings ignoring the case of ASCII letters. */
static bool ci_eq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        int x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a;
        int y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != y)
            return false;
    }
    return !*a && !*b;
}

/* mesh_proto_t.mqtt_rx, MQTT::onReceiveProto(): a ServiceEnvelope from the broker. Everything in it
 * is untrusted. A packet that passes the checks is rebuilt as on air and handled like a received
 * one, marked as coming from the broker. */
void mt_mqtt_rx(const char *topic, const uint8_t *payload, int len)
{
    (void)topic;                             /* the firmware goes by the envelope, not the topic */
    if (!mt_s.up || !mcfg.mqtt_on || !payload || len <= 0 || len > MQ_ENVELOPE_MAX)
        return;
    mt_pbr_t r = { payload, payload + len }, m;
    mt_pbf_t f;
    const uint8_t *packet = NULL, *chan_id = NULL, *gateway_id = NULL, *enc = NULL;
    uint32_t packet_len = 0, chan_id_len = 0, gateway_id_len = 0, enc_len = 0;
    uint32_t from = 0, to = 0, id = 0, chash = 0, hop_limit = 0, hop_start = 0, next_hop = 0, relay = 0;
    bool want_ack = false, decoded = false;
    char gateway[12], chan_name[16];
    int rc;

    /* the envelope: three length-delimited fields, all required */
    while ((rc = mt_pb_next(&r, &f)) > 0) {
        if (f.field <= ENV_GATEWAY_ID && f.wt != MT_WT_BYTES)
            return;
        if (f.field == ENV_PACKET) {
            packet = f.data;
            packet_len = f.len;
        } else if (f.field == ENV_CHANNEL_ID) {
            chan_id = f.data;
            chan_id_len = f.len;
        } else if (f.field == ENV_GATEWAY_ID) {
            gateway_id = f.data;
            gateway_id_len = f.len;
        }
    }
    if (rc < 0 || !packet || !chan_id || !gateway_id || !chan_id_len || chan_id_len >= sizeof chan_name ||
        !gateway_id_len || gateway_id_len > MQ_GATEWAY_ID_MAX)
        return;
    memcpy(chan_name, chan_id, chan_id_len);
    chan_name[chan_id_len] = 0;
    if (memchr(chan_name, 0, chan_id_len))   /* a 0 byte inside the name */
        return;

    /* the MeshPacket inside */
    m.p = packet;
    m.end = packet + packet_len;
    while ((rc = mt_pb_next(&m, &f)) > 0) {
        /* expected wire type of fields 1..19, indexed by field number (as strict as nanopb) */
        static const int8_t wire_type[20] = {
            -1, MT_WT_FIXED32, MT_WT_FIXED32, MT_WT_VARINT, MT_WT_BYTES, MT_WT_BYTES, MT_WT_FIXED32,
            MT_WT_FIXED32, MT_WT_FIXED32, MT_WT_VARINT, MT_WT_VARINT, MT_WT_VARINT, MT_WT_VARINT,
            MT_WT_BYTES, MT_WT_VARINT, MT_WT_VARINT, MT_WT_BYTES, MT_WT_VARINT, MT_WT_VARINT, MT_WT_VARINT
        };
        if (f.field < 20 && wire_type[f.field] != f.wt)
            return;
        switch (f.field) {
        case MT_MP_FROM:
            from = (uint32_t)f.val;
            break;
        case MT_MP_TO:
            to = (uint32_t)f.val;
            break;
        case MT_MP_CHANNEL:
            chash = (uint32_t)f.val;
            break;
        case MT_MP_DECODED:
            decoded = true;
            break;
        case MT_MP_ENCRYPTED:
            enc = f.data;
            enc_len = f.len;
            break;
        case MT_MP_ID:
            id = (uint32_t)f.val;
            break;
        case MT_MP_HOP_LIMIT:
            hop_limit = (uint32_t)MIN(f.val, 255u);
            break;
        case MT_MP_WANT_ACK:
            want_ack = f.val != 0;
            break;
        case MT_MP_HOP_START:
            hop_start = (uint32_t)MIN(f.val, 255u);
            break;
        case MT_MP_NEXT_HOP:
            next_hop = (uint32_t)f.val;
            break;
        case MT_MP_RELAY_NODE:
            relay = (uint32_t)f.val;
            break;
        default:
            break;
        }
    }
    /* decoded packets are refused while encryption_enabled, which is the default and all we do */
    if (rc < 0 || decoded || !enc || !enc_len || enc_len > MESH_PKT_MAX - MT_HDR || chash > 255)
        return;
    bool pki = !strcmp(chan_name, MQ_PKI_CHANNEL);
    int chan = -1;
    for (int i = 0; i < mt_chan_n() && chan < 0; i++) {      /* Channels::getByName(): strcasecmp */
        if (ci_eq(mt_chan_label(i), chan_name))
            chan = i;
    }
    if (!pki && chan < 0)
        return;                              /* not one of our channels */
    snprintf(gateway, sizeof gateway, "!%08x", (unsigned)mt_s.me);
    if (gateway_id_len == strlen(gateway) && !memcmp(gateway_id, gateway, gateway_id_len))
        return;                              /* our own publish coming back */
    if (from == mt_s.me || from == 0)
        return;                              /* isFromUs() */
    if (hop_limit > MT_HOPS_MAX || hop_start > MT_HOPS_MAX)
        return;

    /* the packet as it would have been on air, marked via_mqtt */
    mt_put32(mq_pkt + MT_OFF_TO, to);
    mt_put32(mq_pkt + MT_OFF_FROM, from);
    mt_put32(mq_pkt + MT_OFF_ID, id);
    mq_pkt[MT_OFF_FLAGS] = (uint8_t)(hop_limit | (want_ack ? MT_FLAG_WANT_ACK : 0) | MT_FLAG_VIA_MQTT |
                                     hop_start << MT_FLAG_START_SHIFT);
    mq_pkt[MT_OFF_CHASH] = (uint8_t)chash;
    mq_pkt[MT_OFF_NEXT_HOP] = (uint8_t)next_hop;
    mq_pkt[MT_OFF_RELAY] = (uint8_t)relay;
    memcpy(mq_pkt + MT_HDR, enc, enc_len);
    mt_handle(mq_pkt, MT_HDR + (int)enc_len, 0, 0, pki ? MT_SRC_MQTT_PKI : MT_SRC_MQTT_CHAN);
}
