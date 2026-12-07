/* BlackDeck - Meshtastic module, phone app link: the messages that describe this device to the app -
 * who we are, which nodes we know, the channels and the configuration sections.
 *
 * Each mt_phcfg_*() function writes the body of one message; the caller wraps it in the FromRadio
 * field of the handshake (mt_phone.c) or in an admin response (mt_phone_admin.c). The app expects
 * every Config and ModuleConfig section to arrive, so sections we have nothing to say about are sent
 * empty, which the app reads as the defaults. What we do fill in is what the app displays and what
 * maps onto our own settings: the LoRa region, modem preset, hop limit and power, the device role
 * (always CLIENT), our names and public key, the channels with their keys, the MQTT gateway.
 * The private key is never sent.
 *
 * Field numbers: meshtastic/protobufs master 51ad7a88c296dc62c4b80fbeb84c07d68cd30478 (2026-12-06):
 * mesh.proto (MyNodeInfo, NodeInfo, User, Position, DeviceMetadata), telemetry.proto (DeviceMetrics),
 * channel.proto (Channel, ChannelSettings, ModuleSettings), config.proto (Config and its sections),
 * module_config.proto (ModuleConfig, MQTTConfig, TelemetryConfig).
 * Values: meshtastic/firmware master 6d41e279f1f51bd59f687b9d441c1bf47b1594fc - NodeDB.cpp
 * (min_app_version 30200), NodeDB.h (DEVICESTATE_CUR_VER 24), version.properties (2.7.27, the
 * firmware whose protocol this module follows: the apps refuse to talk to versions they find too
 * old, so that is the version we report), TypeConversions.cpp (NodeInfo from the node database). */
#include "mesh/meshtastic/mt_i.h"

/* DeviceMetadata.firmware_version: the protocol level we follow + who we are */
#define FW_VERSION        "2.7.27.blackdeck"
#define FW_ENV            "blackdeck"        /* MyNodeInfo.pio_env: the build, not a stock one */
#define MIN_APP_VERSION   30200              /* MyNodeInfo.min_app_version, as the firmware reports */
#define STATE_VERSION     24                 /* DeviceMetadata.device_state_version (DEVICESTATE_CUR_VER) */
#define PSK_MAX           32                 /* longest channel key */
#define POS_PRECISION_PUBLIC 13              /* position precision on a channel with the well-known key */
#define POS_PRECISION_FULL   32

/* Field numbers, one enum per message. */
enum { MYINFO_NODE_NUM = 1, MYINFO_MIN_APP_VERSION = 11, MYINFO_PIO_ENV = 13, MYINFO_NODEDB_COUNT = 15 };
enum {
    USER_ID = 1, USER_LONG_NAME = 2, USER_SHORT_NAME = 3, USER_HW_MODEL = 5, USER_ROLE = 7,
    USER_PUBLIC_KEY = 8, USER_IS_UNMESSAGABLE = 9
};
enum {
    NODE_NUM = 1, NODE_USER = 2, NODE_POSITION = 3, NODE_SNR = 4, NODE_LAST_HEARD = 5,
    NODE_DEVICE_METRICS = 6, NODE_CHANNEL = 7, NODE_HOPS_AWAY = 9, NODE_IS_FAVORITE = 10
};
enum { POS_LATITUDE_I = 1, POS_LONGITUDE_I = 2, POS_ALTITUDE = 3, POS_TIME = 4, POS_LOCATION_SOURCE = 5 };
enum { DM_BATTERY_LEVEL = 1, DM_VOLTAGE = 2, DM_CHANNEL_UTIL = 3, DM_AIR_UTIL_TX = 4, DM_UPTIME = 5 };
enum {
    META_FIRMWARE_VERSION = 1, META_STATE_VERSION = 2, META_HAS_WIFI = 4, META_HAS_BLUETOOTH = 5,
    META_HW_MODEL = 9, META_HAS_PKC = 11
};
enum { CHANNEL_INDEX = 1, CHANNEL_SETTINGS = 2, CHANNEL_ROLE = 3 };
enum { CS_PSK = 2, CS_NAME = 3, CS_UPLINK_ENABLED = 5, CS_DOWNLINK_ENABLED = 6, CS_MODULE_SETTINGS = 7 };
enum { MS_POSITION_PRECISION = 1 };
enum { ROLE_PRIMARY = 1, ROLE_SECONDARY = 2 };           /* Channel.Role */

/* Config.payload_variant and ModuleConfig.payload_variant: the sections we fill in. */
enum { CFG_DEVICE = 1, CFG_POSITION = 2, CFG_LORA = 6, CFG_BLUETOOTH = 7, CFG_SECURITY = 8 };
enum { MOD_MQTT = 1, MOD_TELEMETRY = 6 };
enum { DEV_NODE_INFO_BROADCAST_SECS = 7 };
enum {
    PC_BROADCAST_SECS = 1, PC_SMART_ENABLED = 2, PC_POSITION_FLAGS = 7, PC_SMART_MIN_DISTANCE = 10,
    PC_SMART_MIN_INTERVAL_SECS = 11, PC_GPS_MODE = 13
};
enum {
    LORA_USE_PRESET = 1, LORA_MODEM_PRESET = 2, LORA_REGION = 7, LORA_HOP_LIMIT = 8, LORA_TX_ENABLED = 9,
    LORA_TX_POWER = 10, LORA_CONFIG_OK_TO_MQTT = 105
};
enum { BT_ENABLED = 1 };                     /* mode 0 = RANDOM_PIN, the passkey the device shows */
enum { SEC_PUBLIC_KEY = 1 };
enum { MQTT_ENABLED = 1, MQTT_ADDRESS = 2, MQTT_USERNAME = 3, MQTT_ENCRYPTION_ENABLED = 5, MQTT_ROOT = 8 };
enum { TEL_DEVICE_UPDATE_INTERVAL = 1 };

#define LOC_INTERNAL        2                /* Position.LocSource: our own GPS */
#define POS_FLAG_ALTITUDE   1                /* PositionConfig.PositionFlags ALTITUDE */
#define GPS_MODE_ENABLED    1                /* PositionConfig.GpsMode */
#define ROLE_ROUTER         2                /* Config.DeviceConfig.Role, for nodes we list as repeaters */
#define ROLE_SENSOR         6

/* Write a string field from a settings field that may fill its buffer without a terminating 0. */
static void put_cfg_str(mt_pbw_t *w, uint32_t field, const char *s, size_t cap)
{
    size_t n = 0;
    while (n < cap && s[n])
        n++;
    if (n)
        mt_pbw_bytes(w, field, s, n);
}

/* MyNodeInfo: our node number and how many nodes will follow. */
void mt_phcfg_my_info(mt_pbw_t *w)
{
    mt_pbw_u(w, MYINFO_NODE_NUM, mt_s.me);
    mt_pbw_u(w, MYINFO_MIN_APP_VERSION, MIN_APP_VERSION);
    mt_pbw_str(w, MYINFO_PIO_ENV, FW_ENV);
    mt_pbw_u(w, MYINFO_NODEDB_COUNT, (uint32_t)mesh_node_count() + 1);
}

/* User: the names, role and public key of node n; of ourselves when n is NULL. */
void mt_phcfg_user(mt_pbw_t *w, const mesh_node_t *n)
{
    char id[12];
    snprintf(id, sizeof id, "!%08x", (unsigned)(n ? n->id : mt_s.me));
    mt_pbw_str(w, USER_ID, id);
    if (!n) {
        char ln[MT_LONG_NAME_MAX], sn[MT_SHORT_NAME_MAX];
        mt_own_names(ln, sn);
        mt_pbw_str(w, USER_LONG_NAME, ln);
        mt_pbw_str(w, USER_SHORT_NAME, sn);
        mt_pbw_u(w, USER_HW_MODEL, MT_HW_MODEL_T_DECK);
        mt_pbw_bytes(w, USER_PUBLIC_KEY, mesh_self.x_pub, sizeof mesh_self.x_pub);
        mt_pbw_u(w, USER_IS_UNMESSAGABLE, 0);            /* false, explicitly present */
        return;
    }
    put_cfg_str(w, USER_LONG_NAME, n->name, sizeof n->name);
    put_cfg_str(w, USER_SHORT_NAME, n->tag, sizeof n->tag);
    if (n->kind == NODE_REPEATER)
        mt_pbw_u(w, USER_ROLE, ROLE_ROUTER);
    else if (n->kind == NODE_SENSOR)
        mt_pbw_u(w, USER_ROLE, ROLE_SENSOR);
    if (n->has_key)
        mt_pbw_bytes(w, USER_PUBLIC_KEY, n->key, sizeof n->key);
}

/* Write a Position sub-message in field `field`. */
static void put_position(mt_pbw_t *w, uint32_t field, int32_t lat, int32_t lon, int alt, bool ours)
{
    int m = mt_pbw_open(w, field);
    mt_pbw_f32(w, POS_LATITUDE_I, (uint32_t)lat);
    mt_pbw_f32(w, POS_LONGITUDE_I, (uint32_t)lon);
    if (alt)
        mt_pbw_u(w, POS_ALTITUDE, (uint64_t)(int64_t)alt);
    if (ours && mesh_now())
        mt_pbw_f32(w, POS_TIME, mesh_now());
    if (ours)
        mt_pbw_u(w, POS_LOCATION_SOURCE, LOC_INTERNAL);
    mt_pbw_close(w, m);
}

/* Our own NodeInfo: no distance or signal, always a favourite (PhoneAPI STATE_SEND_OWN_NODEINFO). */
static void put_own_node(mt_pbw_t *w)
{
    int32_t lat, lon;
    int alt = 0;
    mt_pbw_u(w, NODE_NUM, mt_s.me);
    int m = mt_pbw_open(w, NODE_USER);
    mt_phcfg_user(w, NULL);
    mt_pbw_close(w, m);
    if (mesh_my_pos(&lat, &lon, &alt) && (lat || lon))
        put_position(w, NODE_POSITION, lat, lon, alt, true);
    if (mesh_now())
        mt_pbw_f32(w, NODE_LAST_HEARD, mesh_now());
    m = mt_pbw_open(w, NODE_DEVICE_METRICS);
    int batt = mesh_batt_pct();
    if (batt >= 0)
        mt_pbw_u(w, DM_BATTERY_LEVEL, (uint32_t)batt);
    if (mesh_batt_mv() > 0)
        mt_pbw_float(w, DM_VOLTAGE, (float)mesh_batt_mv() / 1000.0f);
    mt_pbw_float(w, DM_CHANNEL_UTIL, (float)mesh_chan_util());
    mt_pbw_float(w, DM_AIR_UTIL_TX, (float)mesh_air_util());
    mt_pbw_u(w, DM_UPTIME, hal_ms() / 1000);
    mt_pbw_close(w, m);
    mt_pbw_u(w, NODE_IS_FAVORITE, 1);
}

/* NodeInfo: what we know about node n (TypeConversions::ConvertToNodeInfo()); about ourselves when
 * n is NULL. A node we never had a node info from goes without the User part. */
void mt_phcfg_node(mt_pbw_t *w, const mesh_node_t *n)
{
    if (!n) {
        put_own_node(w);
        return;
    }
    mt_pbw_u(w, NODE_NUM, n->id);
    if (n->name[0] || n->tag[0] || n->has_key) {
        int m = mt_pbw_open(w, NODE_USER);
        mt_phcfg_user(w, n);
        mt_pbw_close(w, m);
    }
    if (n->has_pos)
        put_position(w, NODE_POSITION, n->lat_e7, n->lon_e7, n->alt_m, false);
    if (n->snr)
        mt_pbw_float(w, NODE_SNR, (float)n->snr);
    if (mesh_now()) {                        /* heard_ms is on the hal_ms() clock: turn it into a date */
        uint32_t ago_s = (hal_ms() - n->heard_ms) / 1000;
        mt_pbw_f32(w, NODE_LAST_HEARD, mesh_now() > ago_s ? mesh_now() - ago_s : 0);
    }
    if (n->telem_ms) {
        int m = mt_pbw_open(w, NODE_DEVICE_METRICS);
        if (n->batt_pct != MESH_NA)
            mt_pbw_u(w, DM_BATTERY_LEVEL, n->batt_pct);
        if (n->batt_mv)
            mt_pbw_float(w, DM_VOLTAGE, (float)n->batt_mv / 1000.0f);
        if (n->chan_util != MESH_NA)
            mt_pbw_float(w, DM_CHANNEL_UTIL, (float)n->chan_util);
        if (n->air_util != MESH_NA)
            mt_pbw_float(w, DM_AIR_UTIL_TX, (float)n->air_util);
        if (n->uptime_s)
            mt_pbw_u(w, DM_UPTIME, n->uptime_s);
        mt_pbw_close(w, m);
    }
    if (n->proto[1] && n->proto[1] < (uint32_t)mt_chan_n())
        mt_pbw_u(w, NODE_CHANNEL, n->proto[1]);          /* the channel we know the node on */
    mt_pbw_u(w, NODE_HOPS_AWAY, n->hops);    /* optional field: present even when 0 */
    if (n->fav)
        mt_pbw_u(w, NODE_IS_FAVORITE, 1);
}

/* DeviceMetadata: what kind of device and firmware the app is talking to. */
void mt_phcfg_metadata(mt_pbw_t *w)
{
    mt_pbw_str(w, META_FIRMWARE_VERSION, FW_VERSION);
    mt_pbw_u(w, META_STATE_VERSION, STATE_VERSION);
    mt_pbw_u(w, META_HAS_WIFI, 1);
    mt_pbw_u(w, META_HAS_BLUETOOTH, 1);
    mt_pbw_u(w, META_HW_MODEL, MT_HW_MODEL_T_DECK);      /* role CLIENT = 0 is the default, not encoded */
    mt_pbw_u(w, META_HAS_PKC, 1);
}

/* Channel number i of the 8 the app asks about: our configured channels with name, key and role;
 * the others disabled, with empty settings (Channels::fixupChannel()). */
void mt_phcfg_channel(mt_pbw_t *w, int i)
{
    if (i)
        mt_pbw_u(w, CHANNEL_INDEX, (uint32_t)i);
    int m = mt_pbw_open(w, CHANNEL_SETTINGS);
    bool used = i >= 0 && i < mt_chan_n();
    if (used) {
        int psk_len = mcfg.mt_chan[i].psk_len <= PSK_MAX ? mcfg.mt_chan[i].psk_len : 0;
        if (psk_len)
            mt_pbw_bytes(w, CS_PSK, mcfg.mt_chan[i].psk, (size_t)psk_len);
        put_cfg_str(w, CS_NAME, mcfg.mt_chan[i].name, sizeof mcfg.mt_chan[i].name);
        if (mcfg.mqtt_on && mcfg.mqtt_up)    /* the gateway switches are ours for all channels together */
            mt_pbw_u(w, CS_UPLINK_ENABLED, 1);
        if (mcfg.mqtt_on && mcfg.mqtt_down)
            mt_pbw_u(w, CS_DOWNLINK_ENABLED, 1);
        int ms = mt_pbw_open(w, CS_MODULE_SETTINGS);
        mt_pbw_u(w, MS_POSITION_PRECISION, mt_chan_is_public(i) ? POS_PRECISION_PUBLIC : POS_PRECISION_FULL);
        mt_pbw_close(w, ms);
    }
    mt_pbw_close(w, m);
    if (used)
        mt_pbw_u(w, CHANNEL_ROLE, i == 0 ? ROLE_PRIMARY : ROLE_SECONDARY);
}

/* Config with section `which` (1..MT_PH_CONFIGS, the field number in Config.payload_variant). */
void mt_phcfg_config(mt_pbw_t *w, int which)
{
    int m = mt_pbw_open(w, (uint32_t)which);
    switch (which) {
    case CFG_DEVICE:                         /* role CLIENT and rebroadcast mode ALL are the defaults */
        mt_pbw_u(w, DEV_NODE_INFO_BROADCAST_SECS, MT_NODEINFO_EVERY_MS / 1000);
        break;
    case CFG_POSITION:
        mt_pbw_u(w, PC_BROADCAST_SECS, MT_POS_EVERY_MS / 1000);
        mt_pbw_u(w, PC_SMART_ENABLED, 1);
        mt_pbw_u(w, PC_POSITION_FLAGS, POS_FLAG_ALTITUDE);
        mt_pbw_u(w, PC_SMART_MIN_DISTANCE, MT_POS_SMART_M);
        mt_pbw_u(w, PC_SMART_MIN_INTERVAL_SECS, MT_POS_SMART_MS / 1000);
        if (mcfg.share_pos)
            mt_pbw_u(w, PC_GPS_MODE, GPS_MODE_ENABLED);
        break;
    case CFG_LORA:
        mt_pbw_u(w, LORA_USE_PRESET, 1);
        if (mt_preset_code())
            mt_pbw_u(w, LORA_MODEM_PRESET, mt_preset_code());
        if (mt_region_code())
            mt_pbw_u(w, LORA_REGION, mt_region_code());
        mt_pbw_u(w, LORA_HOP_LIMIT, mt_cfg_hops());
        mt_pbw_u(w, LORA_TX_ENABLED, 1);
        mt_pbw_u(w, LORA_TX_POWER, (uint64_t)(int64_t)MIN((int)mcfg.power_dbm, mt_region_max_dbm()));
        if (mt_mq_uplinking())
            mt_pbw_u(w, LORA_CONFIG_OK_TO_MQTT, 1);
        break;
    case CFG_BLUETOOTH:
        mt_pbw_u(w, BT_ENABLED, 1);
        break;
    case CFG_SECURITY:
        mt_pbw_bytes(w, SEC_PUBLIC_KEY, mesh_self.x_pub, sizeof mesh_self.x_pub);
        break;
    default:                                 /* power, network, display, sessionkey, device_ui: empty */
        break;
    }
    mt_pbw_close(w, m);
}

/* ModuleConfig with section `which` (1..MT_PH_MODULES, the field number in
 * ModuleConfig.payload_variant). The MQTT password is not sent. */
void mt_phcfg_module(mt_pbw_t *w, int which)
{
    int m = mt_pbw_open(w, (uint32_t)which);
    switch (which) {
    case MOD_MQTT:
        if (mcfg.mqtt_on)
            mt_pbw_u(w, MQTT_ENABLED, 1);
        put_cfg_str(w, MQTT_ADDRESS, mcfg.mqtt_host, sizeof mcfg.mqtt_host);
        put_cfg_str(w, MQTT_USERNAME, mcfg.mqtt_user, sizeof mcfg.mqtt_user);
        mt_pbw_u(w, MQTT_ENCRYPTION_ENABLED, 1);
        put_cfg_str(w, MQTT_ROOT, mcfg.mqtt_root, sizeof mcfg.mqtt_root);
        break;
    case MOD_TELEMETRY:
        if (mcfg.telemetry)
            mt_pbw_u(w, TEL_DEVICE_UPDATE_INTERVAL, MT_TELEM_EVERY_MS / 1000);
        break;
    default:                                 /* modules we do not have: empty */
        break;
    }
    mt_pbw_close(w, m);
}
