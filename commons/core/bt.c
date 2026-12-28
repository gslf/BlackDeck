/* BlackDeck - Bluetooth policy: what the radio does for the current settings.
 *
 * cfg.bt_on switches Bluetooth LE on; cfg.phone_link additionally exposes the
 * GATT service of the selected mesh network so its phone app can connect.
 * The name the device advertises follows what that app looks for.
 *
 * bt_tick() does the housekeeping that needs the screen: it shows the passkey
 * while a phone is pairing, announces a phone connecting or leaving, and keeps
 * the Battery Service level up to date. */
#include "core/bd.h"
#include "core/sys_i.h"
#include "hal/hal.h"
#include "mesh/mesh.h"

#define BT_NAME_MAX      32                  /* advertised name buffer, bytes */
#define BT_NAME_DEFAULT  "BlackDeck"         /* advertised when no device name is set */
#define PASSKEY_POLL_MS  250                 /* how often the passkey box checks whether pairing ended */
#define PASSKEY_BOX_W    34                  /* passkey box size, text cells */
#define PASSKEY_BOX_H    6

/* The link service that matches the settings: BT_LINK_* of the selected mesh
 * network while Bluetooth and the phone-app link are both on. */
static int wanted_link(void)
{
    if (!BD_MESH || !cfg.bt_on || !cfg.phone_link)
        return BT_LINK_NONE;
    if (mcfg.mode == MESH_MT)
        return BT_LINK_MESHTASTIC;
    if (mcfg.mode == MESH_MC)
        return BT_LINK_MESHCORE;
    return BT_LINK_NONE;
}

/* Build the name to advertise for a link service:
 *   Meshtastic  "<name>_<xxxx>", xxxx = last two bytes of the MAC address in hex: the
 *               convention of the official firmware, which the app's device list relies on
 *   MeshCore    "MeshCore-<name>": the prefix the companion firmware uses (BLE_NAME_PREFIX)
 *   none        the plain device name */
static void adv_name(char *buf, size_t n, int link)
{
    const char *name = cfg.devname[0] ? cfg.devname : BT_NAME_DEFAULT;
    uint8_t mac[6];
    if (link == BT_LINK_MESHTASTIC) {
        hal_dev_mac(mac);
        snprintf(buf, n, "%s_%02x%02x", name, mac[4], mac[5]);
    } else if (link == BT_LINK_MESHCORE) {
        snprintf(buf, n, "MeshCore-%s", name);
    } else {
        snprintf(buf, n, "%s", name);
    }
}

/* Push the Bluetooth settings to the radio. Call after changing cfg.bt_on,
 * cfg.phone_link, the device name or the mesh network. */
void bt_apply(void)
{
    char name[BT_NAME_MAX], cur[BT_NAME_MAX];
    int link = wanted_link();
    adv_name(name, sizeof name, link);
    hal_bt_name(cur, sizeof cur);
    if (cur[0] && strcmp(cur, name))          /* running under another name (a link change renames too): */
        hal_bt_set(false, NULL);              /* stop first, so the radio restarts once and not twice */
    hal_bt_link(link);
    hal_bt_set(cfg.bt_on, name);
}

/* Show the passkey a pairing phone asks for, in a box over the current screen.
 * It stays up until the pairing ends (either way) or a key is pressed; in_get()
 * keeps the mesh and the rest of the housekeeping running meanwhile. */
static void passkey_prompt(uint32_t passkey)
{
    uint16_t *snap = gfx_save();
    if (!snap) {                              /* no memory for the box: at least say it briefly */
        ui_toast("Pairing code: %03u %03u", (unsigned)(passkey / 1000), (unsigned)(passkey % 1000));
        return;
    }
    int w = MIN(PASSKEY_BOX_W, COLS - 2), c0 = (COLS - w) / 2, r0 = (ROWS - PASSKEY_BOX_H) / 2;
    for (;;) {
        tui_box(c0, r0, w, PASSKEY_BOX_H, "BLUETOOTH PAIRING", A_DIM);
        tui_text(c0 + 2, r0 + 1, "Type this code on the phone:", A_NORM);
        tui_printf(c0 + (w - 7) / 2, r0 + 3, A_HI, "%03u %03u", (unsigned)(passkey / 1000),
                   (unsigned)(passkey % 1000));
        int k = in_get(PASSKEY_POLL_MS);
        if (hal_bt_passkey() != passkey)      /* paired, failed, or a new attempt started */
            break;
        if (k != K_NONE && k != K_UP && k != K_DOWN && k != K_LEFT && k != K_RIGHT)
            break;                            /* hidden by the user; stray ball movement does not count */
    }
    gfx_restore(snap);
}

/* Periodic Bluetooth housekeeping, called from sys_tick() when the UI may draw. */
void bt_tick(void)
{
    static bool prompting;                    /* the passkey box is up: it calls in_get(), which calls us */
    static bool was_up;                       /* a phone app was connected at the last call */
    static uint32_t hidden;                   /* passkey whose box the user closed, 0 = none */
    static int batt = -1;                     /* level last given to the Battery Service */

    if (!cfg.bt_on || prompting)
        return;
    int pct = sys_batt_pct();
    if (pct >= 0 && pct != batt) {
        batt = pct;
        hal_bt_battery(pct);
    }
    bool up = hal_bt_link_up();
    if (up != was_up) {
        was_up = up;
        ui_toast(up ? "Phone app connected" : "Phone app disconnected");
    }
    uint32_t passkey = hal_bt_passkey();
    if (!passkey || passkey == hidden) {
        if (!passkey)
            hidden = 0;
        return;
    }
    prompting = true;
    passkey_prompt(passkey);
    prompting = false;
    hidden = passkey;                         /* if it is still pending the user closed the box: stay quiet */
}
