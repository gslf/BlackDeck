/* BlackDeck - MESH: the Mesh radio page.
 *
 * One page for both networks: the rows common to Meshtastic and MeshCore come
 * first, then the rows of the network that is selected (each row's `visible`
 * test hides the ones that do not apply). Edits do not reach the radio while
 * the page is open: on leaving, if anything changed, the mesh settings are
 * saved and the mesh is restarted with them. The page is opened from the MESH
 * app (key s). The dialogs behind its action rows are in settings_mesh_edit.c. */
#include "modules/settings/settings_i.h"

#define MESH_MAX_REGIONS 8                   /* regions offered in the Region choice */
#define MESH_MAX_PRESETS 12                  /* Meshtastic modem presets offered */
#define MESH_MAX_TX_DBM  22                  /* the radio's limit; the region may allow less */

/* Meshtastic modem presets, provided by the protocol module (mesh/meshtastic). */
int mt_preset_count(void);
const char *mt_preset_name(int i);

/* True once something on the page changed and the radio has to be restarted. */
static bool mesh_changed;

/* Until the page closes the radio and its phone link still serve the old network. */
static uint8_t selected_mode;

/* Note that a mesh setting changed (row callback, and called by the dialogs). */
void settings_mesh_touch(void)
{
    mesh_changed = true;
}

/* Info row: what the mesh is doing ("off", "set region", "listening", ...). */
static void mesh_state(char *buf, int n)
{
    snprintf(buf, n, "%s", selected_mode == mcfg.mode ? mesh_status() : "switch on exit");
}

/* Info row: the radio parameters the selected network and region would use
 * (frequency, bandwidth in kHz, spreading factor, coding rate), or "-" when
 * the mesh is off, no region is set or the region does not allow them. */
static void mesh_freq(char *buf, int n)
{
    hal_lora_cfg_t c;
    const mesh_proto_t *p = selected_mode == MESH_MC ? &mesh_mc : &mesh_mt;

    if (selected_mode == MESH_OFF || !mcfg.region || !p->radio(&c)) {
        snprintf(buf, n, "-");
        return;
    }
    snprintf(buf, n, "%u.%03u MHz  BW %u  SF%d  CR 4/%d", (unsigned)(c.freq_hz / 1000000u),
             (unsigned)(c.freq_hz / 1000u % 1000u), (unsigned)(c.bw_hz / 1000u), c.sf, c.cr);
}

/* Value text of the "Node name" row: the name and the first four bytes of our
 * public key in hex (how other nodes tell us apart). */
static void mesh_ident(char *buf, int n)
{
    snprintf(buf, n, "%.12s  %02x%02x%02x%02x", cfg.devname, mesh_self.ed_pub[0], mesh_self.ed_pub[1],
             mesh_self.ed_pub[2], mesh_self.ed_pub[3]);
}

/* Value text of the "Channels and keys" row: how many Meshtastic channels are configured. */
static void mesh_mt_chans(char *buf, int n)
{
    snprintf(buf, n, "%d of %d", CLAMP(mcfg.mt_nchan, 1, MESH_CHANS), MESH_CHANS);
}

/* Info row: state of the MQTT gateway connection. */
static void mesh_mqtt_state(char *buf, int n)
{
    snprintf(buf, n, "%s", mesh_mqtt_status());
}

/* Value text of the "MQTT server and login" row: the broker host. */
static void mesh_mqtt_host(char *buf, int n)
{
    snprintf(buf, n, "%.22s", mcfg.mqtt_host);
}

/* Action: send our node info / advert now. */
static void mesh_announce(void)
{
    if (selected_mode != mcfg.mode) {
        ui_toast("leave settings to switch networks");
    } else if (mesh_proto()) {
        mesh_proto()->announce();
        ui_toast("announce queued");
    } else {
        ui_toast("mesh is %s", mesh_status());
    }
}

/* Visibility tests for the mesh page: each network only shows its own options. */

/* True while a network is selected. */
static bool mesh_is_on(void)
{
    return selected_mode != MESH_OFF;
}

/* True while Meshtastic is selected. */
bool settings_mesh_is_mt(void)
{
    return selected_mode == MESH_MT;
}

/* True while MeshCore is selected. */
static bool mesh_is_mc(void)
{
    return selected_mode == MESH_MC;
}

/* True while Meshtastic is selected and its MQTT gateway is enabled. */
static bool mesh_mt_mqtt(void)
{
    return selected_mode == MESH_MT && mcfg.mqtt_on;
}

/* MESH > s: run the page, then save the mesh
 * settings and restart the mesh if anything was changed. */
void settings_mesh(void)
{
    static const char *const modes[] = { "off", "Meshtastic", "MeshCore" };    /* indexed by MESH_* */
    static const char *regions[MESH_MAX_REGIONS];
    static const char *presets[MESH_MAX_PRESETS];
    static uint8_t power;                    /* TX power as the unsigned byte a range row needs */
    int n_presets = MIN(mt_preset_count(), MESH_MAX_PRESETS);

    for (int i = 0; i < mesh_n_regions && i < MESH_MAX_REGIONS; i++)
        regions[i] = mesh_regions[i].name;
    for (int i = 0; i < n_presets; i++)
        presets[i] = mt_preset_name(i);
    if (mcfg.mt_preset >= n_presets)
        mcfg.mt_preset = 0;
    power = (uint8_t)mcfg.power_dbm;

    void (*const touch)(void) = settings_mesh_touch;   /* short name for the table below */
    const settings_item_t it[] = {
        /* common to both networks */
        { "Status", IT_INFO, NULL, 0, 0, NULL, NULL, mesh_state },
        { "Radio", IT_INFO, NULL, 0, 0, NULL, NULL, mesh_freq },
        { "Network", IT_CHOICE, &selected_mode, 0, 3, modes, touch },
        { "Region (required to transmit)", IT_CHOICE, &mcfg.region, 0, MIN(mesh_n_regions, MESH_MAX_REGIONS),
          regions, touch, NULL, mesh_is_on },
        { "TX power dBm", IT_RANGE, &power, 0, MESH_MAX_TX_DBM, NULL, touch, NULL, mesh_is_on },
        { "Share my GPS position", IT_TOGGLE, &mcfg.share_pos, 0, 1, NULL, touch, NULL, mesh_is_on },
        { "Node name", IT_ACTION, NULL, 0, 0, NULL, settings_mesh_name, mesh_ident, mesh_is_on },
        { "Announce now", IT_ACTION, NULL, 0, 0, NULL, mesh_announce, NULL, mesh_is_on },
        /* Meshtastic only */
        { "Hop limit", IT_RANGE, &mcfg.hop_limit, 1, 7, NULL, touch, NULL, settings_mesh_is_mt },
        { "Modem preset", IT_CHOICE, &mcfg.mt_preset, 0, n_presets, presets, touch, NULL, settings_mesh_is_mt },
        { "Channels and keys", IT_ACTION, NULL, 0, 0, NULL, settings_mesh_mt_channel, mesh_mt_chans,
          settings_mesh_is_mt },
        { "Send my telemetry", IT_TOGGLE, &mcfg.telemetry, 0, 1, NULL, touch, NULL, settings_mesh_is_mt },
        { "MQTT gateway over WiFi", IT_TOGGLE, &mcfg.mqtt_on, 0, 1, NULL, touch, NULL, settings_mesh_is_mt },
        { "MQTT", IT_INFO, NULL, 0, 0, NULL, NULL, mesh_mqtt_state, mesh_mt_mqtt },
        { "MQTT server and login", IT_ACTION, NULL, 0, 0, NULL, settings_mesh_mqtt_server, mesh_mqtt_host,
          mesh_mt_mqtt },
        { "MQTT: send what I hear", IT_TOGGLE, &mcfg.mqtt_up, 0, 1, NULL, touch, NULL, mesh_mt_mqtt },
        { "MQTT: repeat on the radio", IT_TOGGLE, &mcfg.mqtt_down, 0, 1, NULL, touch, NULL, mesh_mt_mqtt },
        /* MeshCore only */
        { "Radio preset", IT_ACTION, NULL, 0, 0, NULL, settings_mesh_mc_preset, NULL, mesh_is_mc },
        { "Channels", IT_ACTION, NULL, 0, 0, NULL, settings_mesh_mc_channel, NULL, mesh_is_mc },
    };

    selected_mode = mcfg.mode;
    mesh_changed = false;
    settings_page_run("MESH \xE2\x80\xA2 SETTINGS", it, ARRAY_N(it), 1000);
    mcfg.mode = selected_mode;
    mcfg.power_dbm = (int8_t)power;
    if (mesh_changed) {
        mesh_cfg_save();
        ui_busy("restarting the radio...");
        mesh_restart();
        ui_toast("mesh: %s", mesh_status());
    }
}
