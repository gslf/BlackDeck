/* BlackDeck - MeshCore module, phone app link: commands about the device itself.
 *
 * Who we are and how the radio is set (APP_START, DEVICE_QUERY), the clock, the
 * device name, battery and storage, and the channel slots. Each maps onto
 * settings and services the firmware already has; nothing is kept here.
 *
 *   SELF_INFO         05 adv_type tx_dbm max_dbm pub[32] lat[4] lon[4] (deg * 1e6) multi_acks
 *                     loc_policy telemetry_mode manual_add freq[4] (kHz) bw[4] (Hz) sf cr name
 *   DEVICE_INFO       0D fw_ver max_contacts/2 max_channels ble_pin[4] build[12] model[40]
 *                     version[20] client_repeat path_hash_mode
 *   CURR_TIME         09 unix_time[4]
 *   BATT_AND_STORAGE  0C mV[2] used_kB[4] total_kB[4]
 *   CHANNEL_INFO      12 idx name[32] key[16]            (SET_CHANNEL 20 has the same layout)
 */
#include "mesh/meshcore/mc_companion_i.h"

#define MC_COMP_ADV_CHAT       1             /* SELF_INFO adv_type: ADV_TYPE_CHAT */
#define MC_COMP_INFO_BUILD     12            /* DEVICE_INFO field widths: build date, */
#define MC_COMP_INFO_MODEL     40            /* board, */
#define MC_COMP_INFO_VERSION   20            /* firmware version */
#define MC_COMP_CHAN_FRAME     (2 + MC_COMP_NAME + MC_COMP_KEY)    /* CHANNEL_INFO / SET_CHANNEL */
#define MC_COMP_KEY32          32            /* SET_CHANNEL with a 256-bit key: refused, as upstream */
#define MC_COMP_STORAGE        "/int"        /* file system reported by BATT_AND_STORAGE */

static const char mc_comp_build[] = "3 Dec 2026";               /* date of the protocol we follow */
static const char mc_comp_model[] = "BlackDeck (LilyGO T-Deck Plus)";
static const char mc_comp_version[] = "BlackDeck";

/* Copy the string s into a field of n bytes at d, zero padded (cut if too long). */
static void mc_comp_field(uint8_t *d, const char *s, size_t n)
{
    size_t l = strlen(s);
    memset(d, 0, n);
    memcpy(d, s, MIN(l, n));
}

/* ------------------------------------------------- identity, clock, power */

/* APP_START: the app opens its session; answer with who we are and how the
 * radio is set. Frequency goes out in kHz, bandwidth in Hz, positions in
 * degrees * 1e6 (zero without a GPS fix or with position sharing off). */
void mc_comp_cmd_app_start(void)
{
    uint8_t f[MC_COMP_FRAME];
    hal_lora_cfg_t c;
    int32_t lat = 0, lon = 0;
    int alt, i = 0;
    const char *name = mesh_self.name ? mesh_self.name : "";
    if (!mc_radio(&c))
        memset(&c, 0, sizeof c);
    if (mesh_my_pos(&lat, &lon, &alt)) {
        lat /= 10;                           /* 1e7 -> 1e6 */
        lon /= 10;
    }
    mc_comp.started = 1;
    mc_comp.iter_on = 0;                     /* a contact list left over from before is abandoned */
    f[i++] = MC_RESP_SELF_INFO;
    f[i++] = MC_COMP_ADV_CHAT;
    f[i++] = (uint8_t)c.power_dbm;
    f[i++] = MC_RADIO_MAX_DBM;
    memcpy(f + i, mesh_self.ed_pub, MC_PUB_LEN);
    i += MC_PUB_LEN;
    mc_wr32le(f + i, (uint32_t)lat);
    i += 4;
    mc_wr32le(f + i, (uint32_t)lon);
    i += 4;
    f[i++] = 0;                              /* multi_acks: one ACK per message */
    f[i++] = mcfg.share_pos ? 1 : 0;         /* advert location policy: none / share */
    f[i++] = 0;                              /* telemetry mode: deny (requests are not answered) */
    f[i++] = 0;                              /* manual_add_contacts: every advert heard becomes a contact */
    mc_wr32le(f + i, c.freq_hz / 1000);
    i += 4;
    mc_wr32le(f + i, c.bw_hz);
    i += 4;
    f[i++] = c.sf;
    f[i++] = c.cr;
    size_t nl = mc_utf8_prefix(name, (size_t)(MC_COMP_FRAME - i));
    memcpy(f + i, name, nl);
    mc_comp_out(f, i + (int)nl);
}

/* DEVICE_QUERY: the app says which protocol version it speaks (kept: it decides
 * the layout of received messages) and learns our limits. */
void mc_comp_cmd_device_query(const uint8_t *cmd)
{
    uint8_t f[MC_COMP_FRAME];
    int i = 0;
    mc_comp.app_ver = cmd[1];
    f[i++] = MC_RESP_DEVICE_INFO;
    f[i++] = MC_COMP_VER;
    f[i++] = MESH_NODES_MAX / 2;             /* the app doubles it */
    f[i++] = MESH_CHANS;
    mc_wr32le(f + i, 0);                     /* BLE PIN: pairing is the HAL's business */
    i += 4;
    mc_comp_field(f + i, mc_comp_build, MC_COMP_INFO_BUILD);
    i += MC_COMP_INFO_BUILD;
    mc_comp_field(f + i, mc_comp_model, MC_COMP_INFO_MODEL);
    i += MC_COMP_INFO_MODEL;
    mc_comp_field(f + i, mc_comp_version, MC_COMP_INFO_VERSION);
    i += MC_COMP_INFO_VERSION;
    f[i++] = 0;                              /* client repeat: we never repeat */
    f[i++] = (uint8_t)(mc_state.hash_sz ? mc_state.hash_sz - 1 : 0);    /* path hash mode: bytes - 1 */
    mc_comp_out(f, i);
}

/* GET_DEVICE_TIME: our best guess of the unix time (0 when we have none). */
void mc_comp_cmd_get_time(void)
{
    uint8_t f[5] = { MC_RESP_CURR_TIME };
    mc_wr32le(f + 1, mc_time());
    mc_comp_out(f, sizeof f);
}

/* SET_DEVICE_TIME: the phone tells the time. The device's own clock (GPS,
 * network) wins when it is set; without one the module adopts the phone's time
 * for its timestamps, never going backwards. */
void mc_comp_cmd_set_time(const uint8_t *cmd)
{
    uint32_t secs = mc_rd32le(cmd + 1);
    if (secs < MC_TS_FLOOR || secs > MC_TS_CEIL) {
        mc_comp_err(MC_ERR_ILLEGAL_ARG);
        return;
    }
    mc_time_heard(secs);
    mc_comp_ok();
}

/* SET_ADVERT_NAME: rename the device (the name of our adverts is the device
 * name of the settings). Cut to what the setting holds. */
void mc_comp_cmd_set_name(const uint8_t *cmd, int len)
{
    char name[sizeof cfg.devname];
    size_t nl = mc_utf8_prefix((const char *)cmd + 1, sizeof name - 1);  /* cmd is NUL terminated */
    (void)len;
    mc_copy_text(name, sizeof name, (const char *)cmd + 1, nl);
    for (char *p = name; *p; p++) {
        if (*p == '\n')
            *p = ' ';
    }
    if (!name[0]) {
        mc_comp_err(MC_ERR_ILLEGAL_ARG);
        return;
    }
    bd_strlcpy(cfg.devname, name, sizeof cfg.devname);
    cfg_save();
    mc_comp_ok();
}

/* GET_BATT_AND_STORAGE: battery voltage and the use of the internal file system. */
void mc_comp_cmd_battery(void)
{
    uint8_t f[11] = { MC_RESP_BATT_AND_STORAGE };
    uint64_t total = 0, free_ = 0;
    int mv = mesh_batt_mv();
    if (!hal_fs_usage(MC_COMP_STORAGE, &total, &free_) || free_ > total)
        total = free_ = 0;
    f[1] = (uint8_t)mv;
    f[2] = (uint8_t)(mv >> 8);
    mc_wr32le(f + 3, (uint32_t)((total - free_) / 1024));
    mc_wr32le(f + 7, (uint32_t)(total / 1024));
    mc_comp_out(f, sizeof f);
}

/* ------------------------------------------------------- channel commands */

/* GET_CHANNEL: name and key of a slot. The app reads every slot up to the
 * count of DEVICE_INFO: one that is not in use is all zeros. */
void mc_comp_cmd_get_channel(const uint8_t *cmd)
{
    uint8_t f[MC_COMP_CHAN_FRAME], secret[32], hash;
    int idx = cmd[1];
    if (idx >= MESH_CHANS) {
        mc_comp_err(MC_ERR_NOT_FOUND);
        return;
    }
    memset(f, 0, sizeof f);
    f[0] = MC_RESP_CHANNEL_INFO;
    f[1] = (uint8_t)idx;
    if (idx < mc_chan_count() && mc_chan_secret(idx, secret, &hash)) {
        mc_comp_field(f + 2, mc_chan_name(idx), MC_COMP_NAME - 1);
        memcpy(f + 2 + MC_COMP_NAME, secret, MC_COMP_KEY);
    }
    mc_comp_out(f, sizeof f);
}

/* True if channel slot i of the settings has neither a name nor a key. */
static bool mc_comp_chan_empty(int i)
{
    return !mcfg.mc_chan[i].name[0] && mc_all_zero(mcfg.mc_chan[i].key, MC_COMP_KEY);
}

/* SET_CHANNEL: write a slot of the channel settings (an empty name with a zero
 * key deletes it; slot 0 then is the Public channel again) and save them. The
 * channels in use are slots 0..mc_nchan-1, so the count follows the highest
 * slot that is not empty. */
void mc_comp_cmd_set_channel(const uint8_t *cmd, int len)
{
    char name[MC_COMP_NAME + 1];
    int idx = cmd[1];
    if (len >= 2 + MC_COMP_NAME + MC_COMP_KEY32) {
        mc_comp_err(MC_ERR_UNSUPPORTED_CMD);
        return;
    }
    if (idx >= MESH_CHANS) {
        mc_comp_err(MC_ERR_NOT_FOUND);
        return;
    }
    memcpy(name, cmd + 2, MC_COMP_NAME);
    name[MC_COMP_NAME] = 0;
    for (int i = mc_chan_count(); i < idx; i++)             /* slots skipped over start out empty */
        memset(&mcfg.mc_chan[i], 0, sizeof mcfg.mc_chan[i]);
    mc_copy_text(mcfg.mc_chan[idx].name, sizeof mcfg.mc_chan[idx].name, name,
                 mc_utf8_prefix(name, sizeof mcfg.mc_chan[idx].name - 1));
    memcpy(mcfg.mc_chan[idx].key, cmd + 2 + MC_COMP_NAME, MC_COMP_KEY);
    int n = MAX(mc_chan_count(), idx + 1);
    while (n > 1 && mc_comp_chan_empty(n - 1))
        n--;
    mcfg.mc_nchan = (uint8_t)n;
    mesh_cfg_save();
    mc_comp_ok();
}
