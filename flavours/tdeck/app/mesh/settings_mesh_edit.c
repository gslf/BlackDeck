/* BlackDeck - MESH: the dialogs of the Mesh radio page.
 *
 * The action rows of the page in settings_mesh.c open these: the node name,
 * the Meshtastic channels and their keys, the MeshCore radio preset and
 * channel list, the MQTT server. Each one edits mcfg directly and calls
 * settings_mesh_touch() so the page restarts the mesh when it closes. */
#include <ctype.h>
#include "modules/settings/settings_i.h"
#include "mesh/crypto/crypto.h"

#define MC_MENU_PRESETS 12                   /* MeshCore radio presets offered in the menu */
#define MC_KEY_LEN      16                   /* a MeshCore channel key is 16 bytes (32 hex digits) */
#define MT_PSK_MAX      32                   /* longest Meshtastic channel key (AES-256) */
#define MT_PSK_SHORT    16                   /* the other length of a private key (AES-128) */

/* MeshCore radio presets, provided by the protocol module (mesh/meshcore). */
int mc_preset_count(void);
const char *mc_preset_name(int i);
void mc_preset_apply(int i);

/* Decode base64 text s (standard or URL-safe alphabet, spaces ignored,
 * stopping at the first '=' padding) into out. Returns the number of bytes,
 * or -1 on an invalid character or if more than `max` bytes would result. */
static int b64_decode(const char *s, uint8_t *out, int max)
{
    int n = 0;
    int bits = 0;                            /* bits waiting in acc */
    unsigned acc = 0;                        /* the last sextets read, newest in the low bits */

    for (; *s && *s != '='; s++) {
        int c = *s, v;

        if (c >= 'A' && c <= 'Z')
            v = c - 'A';
        else if (c >= 'a' && c <= 'z')
            v = c - 'a' + 26;
        else if (c >= '0' && c <= '9')
            v = c - '0' + 52;
        else if (c == '+' || c == '-')
            v = 62;
        else if (c == '/' || c == '_')
            v = 63;
        else if (c == ' ')
            continue;
        else
            return -1;
        acc = acc << 6 | (unsigned)v;         /* older bits fall off the top */
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n >= max)
                return -1;
            out[n++] = (uint8_t)(acc >> bits);
        }
    }
    return n;
}

/* Decode a string of hex digit pairs into out. Returns the number of bytes,
 * or -1 on a bad digit, an odd number of digits or more than `max` bytes. */
static int hex_decode(const char *s, uint8_t *out, int max)
{
    int n = 0;
    unsigned v;

    while (s[0] && s[1]) {
        if (n >= max || !isxdigit((unsigned char)s[0]) || !isxdigit((unsigned char)s[1]) ||
            sscanf(s, "%2x", &v) != 1)
            return -1;
        out[n++] = (uint8_t)v;
        s += 2;
    }
    return *s ? -1 : n;
}

/* Action "Node name": ask for the node name (the device name, saved at once)
 * and, on Meshtastic, for the 4-letter short name too. */
void settings_mesh_name(void)
{
    char name[sizeof cfg.devname], short_name[5];

    bd_strlcpy(name, cfg.devname, sizeof name);
    if (!ui_input("NODE NAME", name, sizeof name) || !name[0])
        return;
    bd_strlcpy(cfg.devname, name, sizeof cfg.devname);
    cfg_save();
    settings_mesh_touch();
    if (!settings_mesh_is_mt())
        return;                              /* the 4-letter short name exists only on Meshtastic */
    bd_strlcpy(short_name, mcfg.short_name, sizeof short_name);
    if (ui_input("SHORT NAME (4 letters)", short_name, sizeof short_name) && short_name[0]) {
        bd_strlcpy(mcfg.short_name, short_name, sizeof mcfg.short_name);
        settings_mesh_touch();
    }
}

/* Short description of the key of Meshtastic channel i, for the channel list. */
static const char *mt_key_kind(int i)
{
    int n = mcfg.mt_chan[i].psk_len;

    if (n == 0)
        return i ? "primary's key" : "no key";
    if (n == 1) {                            /* 1 = the well-known key, 2.. = its variants, 0 = none */
        uint8_t variant = mcfg.mt_chan[i].psk[0];

        return variant == 1 ? "default key" : variant ? "default key +" : "no key";
    }
    return n > MT_PSK_SHORT ? "AES-256 key" : "AES-128 key";
}

/* Ask for the name and the pre-shared key of Meshtastic channel i and store
 * them (i may be the first free slot: the caller then counts it in). The key
 * is typed in base64 as in the Meshtastic app: 16 or 32 bytes for a private
 * channel, or the single byte 1 ("AQ==", also what an empty input means) for
 * the public default key. Text that decodes to zero bytes is accepted too and
 * stores an empty key: no encryption on the primary channel, the primary's key
 * on a secondary one. The primary may have an empty name (it then takes the
 * name of the modem preset); a secondary channel needs one. Returns false,
 * with nothing changed, if the user cancelled or typed something invalid. */
static bool mt_channel_edit(int i)
{
    char name[sizeof mcfg.mt_chan[0].name], key[64] = "";
    uint8_t psk[MT_PSK_MAX];
    int n;

    bd_strlcpy(name, i < mcfg.mt_nchan ? mcfg.mt_chan[i].name : "", sizeof name);
    if (!ui_input(i ? "CHANNEL NAME" : "CHANNEL NAME (empty = default)", name, sizeof name))
        return false;
    if (i && !name[0]) {
        ui_msg("CHANNEL", "A secondary channel needs a name.\nNothing changed.");
        return false;
    }
    if (!ui_input("KEY, base64 (empty = AQ==)", key, sizeof key))
        return false;
    n = key[0] ? b64_decode(key, psk, sizeof psk) : 1;
    if (!key[0])
        psk[0] = 1;                          /* empty input = "AQ==", the default key */
    if (n != 0 && n != 1 && n != MT_PSK_SHORT && n != MT_PSK_MAX) {
        ui_msg("CHANNEL", "That key is not valid base64 of 1, 16 or 32 bytes.\nNothing changed.");
        return false;
    }
    bd_strlcpy(mcfg.mt_chan[i].name, name, sizeof mcfg.mt_chan[i].name);
    memset(mcfg.mt_chan[i].psk, 0, MT_PSK_MAX);
    memcpy(mcfg.mt_chan[i].psk, psk, (size_t)n);
    mcfg.mt_chan[i].psk_len = (uint8_t)n;
    return true;
}

/* Remove Meshtastic secondary channel i; the ones after it move up. */
static void mt_channel_remove(int i)
{
    for (int k = i; k + 1 < mcfg.mt_nchan; k++)
        mcfg.mt_chan[k] = mcfg.mt_chan[k + 1];
    mcfg.mt_nchan--;
    memset(&mcfg.mt_chan[mcfg.mt_nchan], 0, sizeof mcfg.mt_chan[0]);
}

/* Action "Channels and keys" (Meshtastic): the list of channels - the primary
 * first, then up to MESH_CHANS - 1 secondary ones - with an entry to add one.
 * Picking the primary edits its name and key (the frequency follows its name);
 * picking a secondary channel offers to edit or remove it. The list comes
 * back after each change, until it is left with the back key. */
void settings_mesh_mt_channel(void)
{
    static const char *const actions[] = { "Edit name and key", "Remove this channel" };
    const char *items[MESH_CHANS + 1];       /* the channels plus "add" */
    char lines[MESH_CHANS][48];
    int sel = 0;

    for (;;) {
        int n_chan = CLAMP(mcfg.mt_nchan, 1, MESH_CHANS);
        int n = 0;

        for (int i = 0; i < n_chan; i++) {
            const char *name = mcfg.mt_chan[i].name[0] ? mcfg.mt_chan[i].name : "(default)";

            snprintf(lines[i], sizeof lines[i], "%d %s  %.11s  %s", i, i ? " " : "*", name, mt_key_kind(i));
            items[n++] = lines[i];
        }
        if (n_chan < MESH_CHANS)
            items[n++] = "Add a channel...";
        sel = ui_menu("MESHTASTIC CHANNELS (* primary)", items, n, MIN(sel, n - 1));
        if (sel < 0)
            return;
        if (sel == n_chan) {                 /* "Add a channel..." */
            if (mt_channel_edit(n_chan)) {
                mcfg.mt_nchan = (uint8_t)(n_chan + 1);
                settings_mesh_touch();
            }
        } else if (sel == 0) {
            ui_msg("PRIMARY CHANNEL",
                   "Leave the name empty and the key AQ== for the public default channel.\n"
                   "For a private channel type its name and its base64 key (16 or 32 bytes) "
                   "exactly as in the Meshtastic app.");
            if (mt_channel_edit(0))
                settings_mesh_touch();
        } else {
            int action = ui_menu(lines[sel], actions, ARRAY_N(actions), 0);

            if (action == 0 && mt_channel_edit(sel)) {
                settings_mesh_touch();
            } else if (action == 1 && ui_confirm("Remove channel %.11s?", mcfg.mt_chan[sel].name)) {
                mt_channel_remove(sel);
                settings_mesh_touch();
            }
        }
    }
}

/* Action "Radio preset" (MeshCore): pick one of the regional radio settings
 * (frequency, bandwidth, spreading factor, coding rate) and store it in mcfg. */
void settings_mesh_mc_preset(void)
{
    const char *items[MC_MENU_PRESETS];
    int n = MIN(mc_preset_count(), MC_MENU_PRESETS);
    int r;

    for (int i = 0; i < n; i++)
        items[i] = mc_preset_name(i);
    r = ui_menu("MESHCORE RADIO", items, n, 0);
    if (r >= 0) {
        mc_preset_apply(r);
        settings_mesh_touch();
    }
}

/* Action "Channels" (MeshCore): show the channels, with entries to add one
 * (hashtag or private name and 16-byte key in hex) or remove the last one. Picking an existing
 * channel does nothing. */
void settings_mesh_mc_channel(void)
{
    char name[sizeof mcfg.mc_chan[0].name] = "", key[40] = "";
    uint8_t key_bytes[MC_KEY_LEN];
    const char *items[MESH_CHANS + 2];       /* the channels plus "add" and "remove" */
    char lines[MESH_CHANS][32];
    int n = 0;
    int r;

    for (int i = 0; i < mcfg.mc_nchan; i++) {
        const char *label = mcfg.mc_chan[i].name;
        snprintf(lines[i], sizeof lines[i], "%s%s", label[0] == '#' ? "" : "# ", label);
        items[n++] = lines[i];
    }
    if (mcfg.mc_nchan < MESH_CHANS)
        items[n++] = "Add a channel...";
    if (mcfg.mc_nchan > 1)                   /* the first channel (Public) cannot be removed */
        items[n++] = "Remove the last one";
    r = ui_menu("MESHCORE CHANNELS", items, n, 0);
    if (r < mcfg.mc_nchan)                   /* cancelled (-1) or an existing channel */
        return;
    if (!strcmp(items[r], "Remove the last one")) {
        mcfg.mc_nchan--;
        memset(&mcfg.mc_chan[mcfg.mc_nchan], 0, sizeof mcfg.mc_chan[0]);
        settings_mesh_touch();
        return;
    }
    if (!ui_input("CHANNEL NAME", name, sizeof name) || !name[0])
        return;
    if (!ui_input("KEY 32 hex (empty = open)", key, sizeof key))
        return;
    if (!key[0]) {
        /* MeshCore hashtag channels use the first 16 bytes of SHA-256("#name").
         * Store the actual key so the radio and companion app use the same bytes. */
        uint8_t hash[32];
        size_t len = strlen(name);
        if (name[0] != '#') {
            if (len + 2 > sizeof name) {
                ui_msg("CHANNEL", "Open channel names can have at most 22 letters after #.");
                return;
            }
            memmove(name + 1, name, len + 1);
            name[0] = '#';
        }
        if (!name[1] || strchr(name, ' ')) {
            ui_msg("CHANNEL", "Enter a hashtag without spaces.");
            return;
        }
        for (char *p = name + 1; *p; p++)
            *p = (char)tolower((unsigned char)*p);
        bd_sha256((const uint8_t *)name, strlen(name), hash);
        memcpy(key_bytes, hash, MC_KEY_LEN);
    } else if (hex_decode(key, key_bytes, MC_KEY_LEN) != MC_KEY_LEN ||
               !memcmp(key_bytes, (uint8_t[MC_KEY_LEN]){ 0 }, MC_KEY_LEN)) {
        ui_msg("CHANNEL", "Use a nonzero 32-digit hex key or leave it empty for an open channel.");
        return;
    }
    /* A phone may have added a channel while either dialog was open. */
    if (mcfg.mc_nchan >= MESH_CHANS)
        return;
    for (int i = 0; i < mcfg.mc_nchan; i++) {
        if (!memcmp(mcfg.mc_chan[i].key, key_bytes, MC_KEY_LEN)) {
            ui_msg("CHANNEL", "Already joined this channel.");
            return;
        }
    }
    bd_strlcpy(mcfg.mc_chan[mcfg.mc_nchan].name, name, sizeof mcfg.mc_chan[0].name);
    memcpy(mcfg.mc_chan[mcfg.mc_nchan].key, key_bytes, MC_KEY_LEN);
    mcfg.mc_nchan++;
    settings_mesh_touch();
}

/* Action "MQTT server and login" (Meshtastic): ask for the broker, the
 * credentials and the topic root, one after the other. Cancelling any of them
 * (or leaving host or root empty) changes nothing. */
void settings_mesh_mqtt_server(void)
{
    char host[sizeof mcfg.mqtt_host], user[sizeof mcfg.mqtt_user];
    char pass[sizeof mcfg.mqtt_pass], root[sizeof mcfg.mqtt_root];

    bd_strlcpy(host, mcfg.mqtt_host, sizeof host);
    bd_strlcpy(user, mcfg.mqtt_user, sizeof user);
    bd_strlcpy(pass, mcfg.mqtt_pass, sizeof pass);
    bd_strlcpy(root, mcfg.mqtt_root, sizeof root);
    if (!ui_input("MQTT SERVER (host or host:port)", host, sizeof host) || !host[0])
        return;
    if (!ui_input("USER (empty = none)", user, sizeof user))
        return;
    if (!ui_input("PASSWORD (empty = none)", pass, sizeof pass))
        return;
    if (!ui_input("TOPIC ROOT (default msh)", root, sizeof root) || !root[0])
        return;
    bd_strlcpy(mcfg.mqtt_host, host, sizeof mcfg.mqtt_host);
    bd_strlcpy(mcfg.mqtt_user, user, sizeof mcfg.mqtt_user);
    bd_strlcpy(mcfg.mqtt_pass, pass, sizeof mcfg.mqtt_pass);
    bd_strlcpy(mcfg.mqtt_root, root, sizeof mcfg.mqtt_root);
    settings_mesh_touch();
}
