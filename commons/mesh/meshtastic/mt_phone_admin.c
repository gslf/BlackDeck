/* BlackDeck - Meshtastic module, phone app link: admin messages from the connected app
 * (modules/AdminModule.cpp in the firmware). Only the phone on the link is listened to: admin
 * packets arriving over the mesh are not handled at all.
 *
 * An AdminMessage (admin.proto) travels as the payload of a packet on port ADMIN_APP addressed to
 * our own node. Requests are answered with an AdminMessage carrying the matching response and our
 * session passkey, in a packet from our node to itself with request_id set:
 *   get_owner, get_channel (index + 1), get_config, get_module_config, get_device_metadata,
 *   get_ui_config.
 * Changes the app can make, where they map onto our own settings:
 *   set_owner     long name -> device name (cfg.devname), short name -> mcfg.short_name; saved and
 *                 announced at once
 *   set_channel   name and key of channel 0..MESH_CHANS-1; role DISABLED removes a secondary
 *                 channel (the ones after it move up, as our list has no holes)
 *   set_config    the LoRa section: region, modem preset, hop limit, transmit power
 *   set_favorite_node / remove_favorite_node
 *   begin_edit_settings / commit_edit_settings: the changes in between are applied together
 * Channel and LoRa changes are saved and applied by restarting the mesh, as SETUP does (the stock
 * firmware reboots). Everything else - other Config sections, module settings, reboot, shutdown,
 * factory reset, time - is accepted and ignored, as a firmware built without that feature does:
 * the caller acknowledges the packet, so the app does not wait. A request we have no answer for
 * gets the NO_RESPONSE NAK from the caller.
 *
 * Field numbers: meshtastic/protobufs master 51ad7a88c296dc62c4b80fbeb84c07d68cd30478 (2026-12-06),
 * admin.proto (AdminMessage), channel.proto, config.proto, mesh.proto (User). */
#include "mesh/meshtastic/mt_i.h"

/* AdminMessage.payload_variant (admin.proto) and the session passkey field. */
enum {
    ADM_GET_CHANNEL_REQUEST = 1, ADM_GET_CHANNEL_RESPONSE = 2, ADM_GET_OWNER_REQUEST = 3,
    ADM_GET_OWNER_RESPONSE = 4, ADM_GET_CONFIG_REQUEST = 5, ADM_GET_CONFIG_RESPONSE = 6,
    ADM_GET_MODULE_CONFIG_REQUEST = 7, ADM_GET_MODULE_CONFIG_RESPONSE = 8,
    ADM_GET_DEVICE_METADATA_REQUEST = 12, ADM_GET_DEVICE_METADATA_RESPONSE = 13,
    ADM_SET_OWNER = 32, ADM_SET_CHANNEL = 33, ADM_SET_CONFIG = 34,
    ADM_SET_FAVORITE_NODE = 39, ADM_REMOVE_FAVORITE_NODE = 40,
    ADM_GET_UI_CONFIG_REQUEST = 44, ADM_GET_UI_CONFIG_RESPONSE = 45,
    ADM_BEGIN_EDIT_SETTINGS = 64, ADM_COMMIT_EDIT_SETTINGS = 65,
    ADM_SESSION_PASSKEY = 101
};

/* Field numbers of the messages the app sends us inside the setters. */
enum { USER_LONG_NAME = 2, USER_SHORT_NAME = 3 };
enum { CHANNEL_INDEX = 1, CHANNEL_SETTINGS = 2, CHANNEL_ROLE = 3 };
enum { CS_PSK = 2, CS_NAME = 3 };
enum { CFG_LORA = 6 };                       /* Config.payload_variant */
enum { LORA_USE_PRESET = 1, LORA_MODEM_PRESET = 2, LORA_REGION = 7, LORA_HOP_LIMIT = 8, LORA_TX_POWER = 10 };

#define ROLE_DISABLED   0                    /* Channel.Role */
#define PSK_MAX         32                   /* longest channel key */
#define ADMIN_MAX       240                  /* largest AdminMessage we answer with */
#define SHORT_NAME_LEN  4                    /* characters of the short name we keep */

/* ------------------------------------------------------------------ responses */

/* Answer request req_id with an AdminMessage holding one response: `field` is the response variant;
 * `which` selects the channel index, Config section or ModuleConfig section where there is one. */
static void respond(uint32_t req_id, uint32_t field, int which)
{
    uint8_t msg[ADMIN_MAX];
    mt_pbw_t w = { msg, 0, sizeof msg, false };
    int m = mt_pbw_open(&w, field);
    switch (field) {
    case ADM_GET_CHANNEL_RESPONSE:
        mt_phcfg_channel(&w, which);
        break;
    case ADM_GET_OWNER_RESPONSE:
        mt_phcfg_user(&w, NULL);
        break;
    case ADM_GET_CONFIG_RESPONSE:
        mt_phcfg_config(&w, which);
        break;
    case ADM_GET_MODULE_CONFIG_RESPONSE:
        mt_phcfg_module(&w, which);
        break;
    case ADM_GET_DEVICE_METADATA_RESPONSE:
        mt_phcfg_metadata(&w);
        break;
    default:                                 /* get_ui_config_response: an empty DeviceUIConfig */
        break;
    }
    mt_pbw_close(&w, m);
    mt_pbw_bytes(&w, ADM_SESSION_PASSKEY, mt_s.phone.passkey, sizeof mt_s.phone.passkey);
    if (!w.ovf)
        mt_phone_reply(req_id, MT_PORT_ADMIN, msg, w.n);
}

/* ------------------------------------------------------------------ setters */

/* AdminModule::handleSetOwner(): take the long and short name from a User message. Empty or blank
 * names are left alone. The new names are saved and announced. */
static void set_owner(const uint8_t *msg, uint32_t len)
{
    mt_pbr_t r = { msg, msg + len };
    mt_pbf_t f;
    char long_name[sizeof cfg.devname] = "", short_name[sizeof mcfg.short_name] = "";
    bool changed = false;
    while (mt_pb_next(&r, &f) > 0) {
        if (f.wt != MT_WT_BYTES || !f.len)
            continue;
        if (f.field == USER_LONG_NAME) {
            memset(long_name, 0, sizeof long_name);
            mt_put_text(long_name, sizeof long_name, f.data, (int)f.len);
            if (long_name[strspn(long_name, " ")] && strcmp(long_name, cfg.devname)) {
                memcpy(cfg.devname, long_name, sizeof cfg.devname);
                cfg_save();
                changed = true;
            }
        } else if (f.field == USER_SHORT_NAME) {
            mt_put_text(short_name, sizeof short_name, f.data, (int)f.len);
            if (short_name[strspn(short_name, " ")] && strncmp(short_name, mcfg.short_name, SHORT_NAME_LEN)) {
                memset(mcfg.short_name, 0, sizeof mcfg.short_name);
                memcpy(mcfg.short_name, short_name, strlen(short_name));
                mesh_cfg_save();
                changed = true;
            }
        }
    }
    if (changed)                             /* MeshService::reloadOwner(): tell the mesh who we are now */
        mt_send_nodeinfo(MESH_BROADCAST, false, 0, NULL, 0, true);
}

/* Remove secondary channel i from the settings; the ones after it move up. */
static void channel_remove(int i)
{
    int n = mt_chan_n();
    for (int k = i; k + 1 < n; k++)
        mcfg.mt_chan[k] = mcfg.mt_chan[k + 1];
    memset(&mcfg.mt_chan[n - 1], 0, sizeof mcfg.mt_chan[0]);
    mcfg.mt_nchan = (uint8_t)(n - 1);
}

/* AdminModule::handleSetChannel(): store the name and key of the Channel message, or remove the
 * channel when its role is DISABLED. What our settings cannot hold is refused with a warning shown
 * by the app: more than MESH_CHANS channels, a hole in the list, a key that is not 0, 1, 16 or 32
 * bytes, a name longer than the settings field, disabling the primary. */
static void set_channel(uint32_t req_id, const uint8_t *msg, uint32_t len)
{
    mt_pbr_t r = { msg, msg + len }, s = { NULL, NULL };
    mt_pbf_t f;
    const uint8_t *psk = NULL, *name = NULL;
    uint32_t psk_len = 0, name_len = 0, role = ROLE_DISABLED;
    int64_t index = 0;
    while (mt_pb_next(&r, &f) > 0) {
        if (f.field == CHANNEL_INDEX && f.wt == MT_WT_VARINT) {
            index = (int64_t)f.val;
        } else if (f.field == CHANNEL_SETTINGS && f.wt == MT_WT_BYTES) {
            s.p = f.data;
            s.end = f.data + f.len;
        } else if (f.field == CHANNEL_ROLE && f.wt == MT_WT_VARINT) {
            role = (uint32_t)f.val;
        }
    }
    while (s.p && mt_pb_next(&s, &f) > 0) {
        if (f.field == CS_PSK && f.wt == MT_WT_BYTES) {
            psk = f.data;
            psk_len = f.len;
        } else if (f.field == CS_NAME && f.wt == MT_WT_BYTES) {
            name = f.data;
            name_len = f.len;
        }
    }
    int n = mt_chan_n();
    if (role == ROLE_DISABLED) {
        if (index >= n || index < 0)
            return;                          /* it is not there: nothing to do */
        if (index == 0) {
            mt_phone_notify(req_id, "BlackDeck: the primary channel cannot be removed");
            return;
        }
        channel_remove((int)index);
        mt_phone_settings_changed();
        return;
    }
    if (index < 0 || index >= MESH_CHANS || index > n) {
        mt_phone_notify(req_id, "BlackDeck: only 4 channels, without gaps");
        return;
    }
    if ((psk_len != 0 && psk_len != 1 && psk_len != 16 && psk_len != PSK_MAX) ||
        name_len >= sizeof mcfg.mt_chan[0].name || (name_len && memchr(name, 0, name_len))) {
        mt_phone_notify(req_id, "BlackDeck: channel name or key not valid");
        return;
    }
    memset(&mcfg.mt_chan[index], 0, sizeof mcfg.mt_chan[0]);
    if (name_len)
        memcpy(mcfg.mt_chan[index].name, name, name_len);
    if (psk_len)
        memcpy(mcfg.mt_chan[index].psk, psk, psk_len);
    mcfg.mt_chan[index].psk_len = (uint8_t)psk_len;
    if (index == n)
        mcfg.mt_nchan = (uint8_t)(n + 1);
    mt_phone_settings_changed();
}

/* AdminModule::handleSetConfig(), LoRa section only: region, modem preset, hop limit and power.
 * A region or preset we do not have, or a combination that leaves the band, is refused with a
 * warning shown by the app and the old values stay. */
static void set_lora(uint32_t req_id, const uint8_t *msg, uint32_t len)
{
    mt_pbr_t r = { msg, msg + len };
    mt_pbf_t f;
    uint32_t region = 0, preset = 0, hops = 0;
    int32_t power = 0;
    bool use_preset = false;
    while (mt_pb_next(&r, &f) > 0) {
        if (f.wt != MT_WT_VARINT)
            continue;
        if (f.field == LORA_USE_PRESET)
            use_preset = f.val != 0;
        else if (f.field == LORA_MODEM_PRESET)
            preset = (uint32_t)f.val;
        else if (f.field == LORA_REGION)
            region = (uint32_t)f.val;
        else if (f.field == LORA_HOP_LIMIT)
            hops = (uint32_t)MIN(f.val, (unsigned)MT_HOPS_MAX);
        else if (f.field == LORA_TX_POWER)
            power = (int32_t)(uint32_t)f.val;
    }
    uint8_t old_region = mcfg.region, old_preset = mcfg.mt_preset, old_hops = mcfg.hop_limit;
    int8_t old_power = mcfg.power_dbm;
    hal_lora_cfg_t radio;
    /* the same region as now (UK_868 is shown to the app as EU_868) is not a change */
    int new_region = region == mt_region_code() ? (int)mcfg.region : mt_region_by_code(region);
    int new_preset = mt_preset_by_code(preset);
    if (!use_preset || new_region < 0 || new_preset < 0) {
        mt_phone_notify(req_id, "BlackDeck: region or modem settings not supported");
        return;
    }
    mcfg.region = (uint8_t)new_region;
    mcfg.mt_preset = (uint8_t)new_preset;
    if (!mt_radio_cfg(&radio)) {
        mcfg.region = old_region;
        mcfg.mt_preset = old_preset;
        mt_phone_notify(req_id, "BlackDeck: preset not allowed in this region");
        return;
    }
    mcfg.hop_limit = (uint8_t)(hops ? hops : mt_cfg_hops());     /* 0 = the default: keep ours */
    /* 0 = the most the region allows */
    mcfg.power_dbm = (int8_t)(power > 0 ? MIN(power, mt_region_max_dbm()) : mt_region_max_dbm());
    if (mcfg.region != old_region || mcfg.mt_preset != old_preset || mcfg.hop_limit != old_hops ||
        mcfg.power_dbm != old_power)
        mt_phone_settings_changed();
}

/* set_config: only the LoRa section maps onto our settings, the others are ignored. */
static void set_config(uint32_t req_id, const uint8_t *msg, uint32_t len)
{
    mt_pbr_t r = { msg, msg + len };
    mt_pbf_t f;
    while (mt_pb_next(&r, &f) > 0) {
        if (f.field == CFG_LORA && f.wt == MT_WT_BYTES)
            set_lora(req_id, f.data, f.len);
    }
}

/* set_favorite_node / remove_favorite_node: save or unsave a node as a contact. */
static void set_favorite(uint32_t node, bool fav)
{
    mesh_node_t *n = mesh_node_find(node);
    if (n && node != mt_s.me && (n->fav != 0) != fav)
        mesh_node_set_fav(n, fav);
}

/* ------------------------------------------------------------------ entry */

/* AdminModule::handleReceivedProtobuf() for a packet of the connected app: act on the AdminMessage
 * msg[len] carried by its packet req_id. As with nanopb, a malformed message is ignored as a whole
 * and of several variants the last one counts.
 * Returns true when a response was queued, so that the caller sends no separate ACK or NAK. */
bool mt_phone_admin(uint32_t req_id, const uint8_t *msg, int len, bool want_response)
{
    mt_pbr_t r = { msg, msg + len };
    mt_pbf_t f, v = { 0 };
    int rc;
    while ((rc = mt_pb_next(&r, &f)) > 0) {
        if (f.field != ADM_SESSION_PASSKEY)
            v = f;
    }
    if (rc < 0)
        return false;
    bool varint = v.wt == MT_WT_VARINT, bytes = v.wt == MT_WT_BYTES;
    uint32_t response = 0;                   /* the response variant, for a request we can answer */
    int which = 0;
    switch (v.field) {
    case ADM_GET_CHANNEL_REQUEST:            /* the index + 1 */
        if (varint && v.val >= 1 && v.val <= MT_PH_CHANNELS) {
            response = ADM_GET_CHANNEL_RESPONSE;
            which = (int)v.val - 1;
        }
        break;
    case ADM_GET_OWNER_REQUEST:
        response = ADM_GET_OWNER_RESPONSE;
        break;
    case ADM_GET_CONFIG_REQUEST:             /* AdminMessage.ConfigType = the Config section - 1 */
        if (varint && v.val < MT_PH_CONFIGS) {
            response = ADM_GET_CONFIG_RESPONSE;
            which = (int)v.val + 1;
        }
        break;
    case ADM_GET_MODULE_CONFIG_REQUEST:      /* AdminMessage.ModuleConfigType = the section - 1 */
        if (varint && v.val < MT_PH_MODULES) {
            response = ADM_GET_MODULE_CONFIG_RESPONSE;
            which = (int)v.val + 1;
        }
        break;
    case ADM_GET_DEVICE_METADATA_REQUEST:
        response = ADM_GET_DEVICE_METADATA_RESPONSE;
        break;
    case ADM_GET_UI_CONFIG_REQUEST:
        response = ADM_GET_UI_CONFIG_RESPONSE;
        break;
    case ADM_SET_OWNER:
        if (bytes)
            set_owner(v.data, v.len);
        break;
    case ADM_SET_CHANNEL:
        if (bytes)
            set_channel(req_id, v.data, v.len);
        break;
    case ADM_SET_CONFIG:
        if (bytes)
            set_config(req_id, v.data, v.len);
        break;
    case ADM_SET_FAVORITE_NODE:
    case ADM_REMOVE_FAVORITE_NODE:
        if (varint)
            set_favorite((uint32_t)v.val, v.field == ADM_SET_FAVORITE_NODE);
        break;
    case ADM_BEGIN_EDIT_SETTINGS:
    case ADM_COMMIT_EDIT_SETTINGS:
        mt_phone_transaction(v.field == ADM_BEGIN_EDIT_SETTINGS);
        break;
    default:                                 /* not supported: ignored */
        break;
    }
    if (!response || !want_response)         /* AdminModule answers only when asked to */
        return false;
    respond(req_id, response, which);
    return true;
}
