/* BlackDeck - SETUP: the Bluetooth and GPS pages.
 *
 * Bluetooth: make the device visible over BLE, let the phone app of the mesh
 * network connect (phone-app link), see who is connected and paired, rename
 * the device, look at what is nearby. The radio itself is driven by bt_apply()
 * (core/bt.c). GPS: switch the receiver and watch the fix, position and time it
 * reports (the values come from the core NMEA parser, `gps`). */
#include "modules/settings/settings_i.h"

#define BT_SCAN_MS     4000                  /* how long a Bluetooth scan listens */
#define BT_MAX_DEVICES 16                    /* devices shown from one scan */
#define BT_NAME_LEN    32                    /* buffer for the advertised name */
#define BT_ADDR_LEN    18                    /* "AA:BB:CC:DD:EE:FF" + NUL */
#define BT_REFRESH_MS  1000                  /* how often the Bluetooth page redraws its status rows */

/* ---------------------------------------------------------------- bluetooth */

/* The Bluetooth toggle changed: start or stop the radio. If it does not start
 * the toggle goes back off. */
static void bt_toggle(void)
{
    char name[BT_NAME_LEN];

    if (cfg.bt_on)
        ui_busy("starting Bluetooth...");
    bt_apply();
    hal_bt_name(name, sizeof name);
    if (cfg.bt_on && !name[0]) {              /* nothing is being advertised: the stack is not running */
        cfg.bt_on = 0;
        ui_msg("BLUETOOTH", "The radio did not start.");
    }
}

#if BD_MESH
/* The "Phone app link" toggle changed: add or remove the app's service (the
 * Bluetooth stack restarts if it is running). */
static void bt_link_toggle(void)
{
    if (cfg.bt_on)
        ui_busy("restarting Bluetooth...");
    bt_apply();
    if (cfg.phone_link && mcfg.mode == MESH_OFF)
        ui_msg("PHONE APP LINK", "No mesh network is selected: choose Meshtastic or MeshCore in "
               "MESH > s and the link will serve its app.");
}

#endif

/* Action: ask for a new device name (also the mesh node name) and, if
 * Bluetooth is on, restart advertising under it. */
static void bt_name(void)
{
    char name[sizeof cfg.devname];

    strcpy(name, cfg.devname);
    if (!ui_input("DEVICE NAME", name, sizeof name) || !name[0])
        return;
    strcpy(cfg.devname, name);
    settings_mark_changed();
    if (cfg.bt_on)
        ui_busy("restarting Bluetooth...");
    bt_apply();
}

/* Action: after a confirmation, forget every paired phone; a connected one is
 * disconnected and has to pair again. */
static void bt_forget(void)
{
    int n = hal_bt_bonds();

    if (n < 0) {
        ui_msg("BLUETOOTH", "Turn Bluetooth on first.");
        return;
    }
    if (n == 0) {
        ui_toast("No paired devices");
        return;
    }
    if (!ui_confirm("Forget %d paired device%s?\nRemove this device from the phone's Bluetooth settings too.",
                    n, n == 1 ? "" : "s"))
        return;
    hal_bt_forget();
    ui_toast("Paired devices forgotten");
}

/* Action: scan for BLE devices and list them: name, the last three bytes of
 * the address and the signal strength. */
static void bt_scan(void)
{
    hal_btdev_t *devs;
    char (*lines)[48];                       /* menu text, one per device */

    if (!cfg.bt_on) {
        ui_msg("BLUETOOTH", "Turn Bluetooth on first.");
        return;
    }
    devs = malloc(BT_MAX_DEVICES * sizeof *devs);
    lines = malloc(BT_MAX_DEVICES * sizeof *lines);
    if (devs && lines) {
        int n;

        ui_busy("scanning 4 s...");
        n = hal_bt_scan(devs, BT_MAX_DEVICES, BT_SCAN_MS);
        if (n <= 0) {
            ui_msg("BLUETOOTH", n < 0 ? "Scan failed." : "No devices nearby.");
        } else {
            const char *items[BT_MAX_DEVICES];

            for (int i = 0; i < n; i++) {
                snprintf(lines[i], sizeof *lines, "%-16.16s %02X:%02X:%02X %d",
                         devs[i].name[0] ? devs[i].name : "(no name)", devs[i].addr[3], devs[i].addr[4],
                         devs[i].addr[5], devs[i].rssi);
                items[i] = lines[i];
            }
            ui_menu("NEARBY DEVICES", items, n, 0);
        }
    }
    free(devs);
    free(lines);
}

#if BD_MESH
/* Info row: which phone app the link serves. It follows the mesh network
 * selected in MESH > s. */
static void link_info(char *buf, int n)
{
    const char *app = mcfg.mode == MESH_MT ? "Meshtastic app" : mcfg.mode == MESH_MC ? "MeshCore app" : NULL;

    if (!app)
        snprintf(buf, n, "no mesh network selected");
    else
        snprintf(buf, n, "%s%s", app, cfg.bt_on && cfg.phone_link ? "" : " (link off)");
}

#endif

/* Info row: the name other devices see; the plain device name while Bluetooth is off. */
static void name_info(char *buf, int n)
{
    hal_bt_name(buf, n);
    if (!buf[0])
        snprintf(buf, n, "%s", cfg.devname);
}

/* Info row: the connected phone (its address) and whether its link is encrypted. */
static void peer_info(char *buf, int n)
{
    char addr[BT_ADDR_LEN];
    bool secure = false;

    if (!cfg.bt_on)
        snprintf(buf, n, "off");
    else if (hal_bt_passkey())
        snprintf(buf, n, "pairing...");
    else if (!hal_bt_peer(addr, sizeof addr, &secure))
        snprintf(buf, n, "not connected");
    else
        snprintf(buf, n, "%s%s", addr, secure ? " paired" : "");
}

/* Info row: how many paired phones are remembered. */
static void bonds_info(char *buf, int n)
{
    int bonds = hal_bt_bonds();

    if (bonds < 0)
        snprintf(buf, n, "-");
    else
        snprintf(buf, n, "%d device%s", bonds, bonds == 1 ? "" : "s");
}

/* SETUP > Bluetooth. Redrawn every second to follow the connection. */
void settings_page_bt(void)
{
    const settings_item_t it[] = {
        { "Bluetooth LE (visible)", IT_TOGGLE, &cfg.bt_on, 0, 1, NULL, bt_toggle },
#if BD_MESH
        { "Phone app link", IT_TOGGLE, &cfg.phone_link, 0, 1, NULL, bt_link_toggle },
        { "Serves", IT_INFO, NULL, 0, 0, NULL, NULL, link_info },
#endif
        { "Visible as", IT_INFO, NULL, 0, 0, NULL, NULL, name_info },
        { "Phone", IT_INFO, NULL, 0, 0, NULL, NULL, peer_info },
        { "Paired", IT_INFO, NULL, 0, 0, NULL, NULL, bonds_info },
        { "Change device name", IT_ACTION, NULL, 0, 0, NULL, bt_name },
        { "Forget paired devices", IT_ACTION, NULL, 0, 0, NULL, bt_forget },
        { "Scan nearby devices", IT_ACTION, NULL, 0, 0, NULL, bt_scan },
    };

    settings_page_run("SETUP \xE2\x80\xA2 BLUETOOTH", it, ARRAY_N(it), BT_REFRESH_MS);
}

/* ---------------------------------------------------------------------- gps */

/* The GPS toggle changed: power the receiver; when it goes off forget the
 * last fix so nothing stale is shown or shared. */
static void gps_toggle(void)
{
    hal_gps_set(cfg.gps_on);
    if (!cfg.gps_on)
        memset(&gps, 0, sizeof gps);
}

/* Info row: receiver state and number of satellites. */
static void gps_fix(char *buf, int n)
{
    if (!cfg.gps_on)
        snprintf(buf, n, "off");
    else if (!gps.count)                     /* no NMEA sentence parsed yet */
        snprintf(buf, n, "no data from receiver yet");
    else
        snprintf(buf, n, "%s, %d satellites", gps.fix ? "3D fix" : "searching", gps.sats);
}

/* Info row: latitude and longitude in degrees with N/S and E/W, "-" without a fix. */
static void gps_pos(char *buf, int n)
{
    if (gps.fix) {
        snprintf(buf, n, "%.5f %c  %.5f %c", gps.lat < 0 ? -gps.lat : gps.lat, gps.lat < 0 ? 'S' : 'N',
                 gps.lon < 0 ? -gps.lon : gps.lon, gps.lon < 0 ? 'W' : 'E');
    } else {
        snprintf(buf, n, "-");
    }
}

/* Info row: altitude in metres, "-" without a fix. */
static void gps_alt(char *buf, int n)
{
    if (gps.fix)
        snprintf(buf, n, "%d m", (int)gps.alt);
    else
        snprintf(buf, n, "-");
}

/* Info row: date and time (UTC) from the satellites, "-" until received. */
static void gps_time(char *buf, int n)
{
    if (gps.time_ok) {
        snprintf(buf, n, "%04d-%02d-%02d %02d:%02d:%02d UTC", gps.year, gps.mon, gps.day, gps.hh, gps.mm,
                 gps.ss);
    } else {
        snprintf(buf, n, "-");
    }
}

/* SETUP > GPS. Redrawn every second to follow the receiver. */
void settings_page_gps(void)
{
    const settings_item_t it[] = {
        { "GPS receiver", IT_TOGGLE, &cfg.gps_on, 0, 1, NULL, gps_toggle },
        { "Status", IT_INFO, NULL, 0, 0, NULL, NULL, gps_fix },
        { "Position", IT_INFO, NULL, 0, 0, NULL, NULL, gps_pos },
        { "Altitude", IT_INFO, NULL, 0, 0, NULL, NULL, gps_alt },
        { "GPS time", IT_INFO, NULL, 0, 0, NULL, NULL, gps_time },
    };

    settings_page_run("SETUP \xE2\x80\xA2 GPS", it, ARRAY_N(it), 1000);
}
