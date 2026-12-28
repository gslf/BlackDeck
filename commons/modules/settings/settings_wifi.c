/* BlackDeck - SETUP: the WiFi page.
 *
 * Turns the radio on and off, scans for networks, asks for the password and
 * connects. Up to N_WIFI networks are remembered in cfg, most recently used
 * first; the first one is joined automatically when WiFi is switched on. */
#include "modules/settings/settings_i.h"

#define WIFI_JOIN_TIMEOUT_MS 20000           /* give up connecting after this long */
#define WIFI_MAX_APS         16              /* networks shown from one scan */

/* The WiFi toggle changed: start the radio and join the most recent saved
 * network, or stop it. If the radio does not start the toggle goes back off. */
static void wifi_toggle(void)
{
    if (cfg.wifi_on) {
        ui_busy("starting WiFi...");
        if (!hal_wifi_set(true)) {
            cfg.wifi_on = 0;
            ui_msg("WIFI", "The radio did not start.");
            return;
        }
        if (cfg.wifi_ssid[0][0])
            hal_wifi_join(cfg.wifi_ssid[0], cfg.wifi_pass[0]);
    } else {
        hal_wifi_set(false);
    }
}

/* Info row: connection state, with network name, address and signal when connected. */
static void wifi_info(char *buf, int n)
{
    char ssid[33], ip[20];
    int rssi;
    int state = hal_wifi_state();

    hal_wifi_info(ssid, sizeof ssid, ip, sizeof ip, &rssi);
    if (state == WIFI_CONNECTED)
        snprintf(buf, n, "%s  %s  %ddBm", ssid, ip, rssi);
    else if (state == WIFI_OFF)
        snprintf(buf, n, "%s", "off");
    else if (state == WIFI_CONNECTING)
        snprintf(buf, n, "%s", "connecting...");
    else if (state == WIFI_FAILED)
        snprintf(buf, n, "%s", "connection failed");
    else
        snprintf(buf, n, "%s", "not connected");
}

/* Put a network that just connected at the top of the saved list and save.
 * If it was already in the list it moves up; otherwise the oldest entry
 * (the last one) is dropped. */
static void wifi_remember(const char *ssid, const char *pass)
{
    int at = N_WIFI - 1;                     /* slot to overwrite: its old position, or the last */

    for (int i = 0; i < N_WIFI; i++) {
        if (!strcmp(cfg.wifi_ssid[i], ssid)) {
            at = i;
            break;
        }
    }
    for (int i = at; i > 0; i--) {           /* shift the newer entries down by one */
        strcpy(cfg.wifi_ssid[i], cfg.wifi_ssid[i - 1]);
        strcpy(cfg.wifi_pass[i], cfg.wifi_pass[i - 1]);
    }
    bd_strlcpy(cfg.wifi_ssid[0], ssid, sizeof cfg.wifi_ssid[0]);
    bd_strlcpy(cfg.wifi_pass[0], pass, sizeof cfg.wifi_pass[0]);
    cfg_save();
}

/* Wait for a connection attempt to finish, showing an animated "connecting"
 * box. Returns true once connected; false if it failed, timed out or the user
 * backed out (the attempt is then cancelled). */
static bool wifi_wait(void)
{
    uint32_t t0 = hal_ms();

    for (int dots = 0; hal_ms() - t0 < WIFI_JOIN_TIMEOUT_MS; dots++) {
        int state = hal_wifi_state();
        int k;

        if (state == WIFI_CONNECTED)
            return true;
        if (state == WIFI_FAILED || state == WIFI_OFF)
            return false;
        ui_busy(dots % 3 == 0 ? "connecting.  " : dots % 3 == 1 ? "connecting.. " : "connecting...");
        k = in_get(300);
        if (k == K_QUIT || IS_BACK(k)) {
            hal_wifi_leave();
            return false;
        }
    }
    hal_wifi_leave();
    return false;
}

/* Action: scan, let the user pick a network and connect to it.
 * Turns WiFi on first if needed. A saved password is tried without asking;
 * if it no longer works a new one is requested. The list is shown again after
 * a failure, until a connection succeeds or the user backs out. */
static void wifi_scan(void)
{
    hal_ap_t *aps;
    char (*lines)[48];                       /* menu text, one per network */

    if (!cfg.wifi_on) {
        cfg.wifi_on = 1;
        settings_mark_changed();
        wifi_toggle();
        if (!cfg.wifi_on)
            return;
    }
    aps = malloc(WIFI_MAX_APS * sizeof *aps);
    lines = malloc(WIFI_MAX_APS * sizeof *lines);
    if (!aps || !lines) {
        free(aps);
        free(lines);
        return;
    }
    for (;;) {
        const char *items[WIFI_MAX_APS];
        char pass[65] = "";
        bool saved = false;
        int n, r;

        ui_busy("scanning...");
        n = hal_wifi_scan(aps, WIFI_MAX_APS);
        if (n <= 0) {
            ui_msg("WIFI", n < 0 ? "Scan failed." : "No networks found.");
            break;
        }
        for (int i = 0; i < n; i++) {        /* "name rssi [open] [check mark if saved]" */
            bool known = false;

            for (int s = 0; s < N_WIFI; s++) {
                if (aps[i].ssid[0] && !strcmp(cfg.wifi_ssid[s], aps[i].ssid))
                    known = true;
            }
            snprintf(lines[i], sizeof *lines, "%-.24s %d%s%s", aps[i].ssid[0] ? aps[i].ssid : "(hidden)",
                     aps[i].rssi, aps[i].secure ? "" : " open", known ? " \xE2\x9C\x93" : "");
            items[i] = lines[i];
        }
        r = ui_menu("NETWORKS", items, n, 0);
        if (r < 0 || !aps[r].ssid[0])        /* cancelled, or a hidden network (cannot be joined from here) */
            break;

        for (int s = 0; s < N_WIFI; s++) {
            if (!strcmp(cfg.wifi_ssid[s], aps[r].ssid)) {
                strcpy(pass, cfg.wifi_pass[s]);
                saved = true;
            }
        }
        if (aps[r].secure && !saved && (!ui_input("PASSWORD", pass, sizeof pass) || sys_pending()))
            continue;
        if (!hal_wifi_join(aps[r].ssid, pass)) {
            ui_msg("WIFI", "Could not start the connection.");
            continue;
        }
        if (wifi_wait()) {
            wifi_remember(aps[r].ssid, pass);
            ui_toast("connected to %.30s", aps[r].ssid);
            break;
        }
        if (sys_pending())
            break;
        if (saved && aps[r].secure) {        /* stored password no longer works */
            pass[0] = 0;
            if (ui_input("NEW PASSWORD", pass, sizeof pass) && hal_wifi_join(aps[r].ssid, pass) &&
                wifi_wait()) {
                wifi_remember(aps[r].ssid, pass);
                ui_toast("connected to %.30s", aps[r].ssid);
                break;
            }
        }
        if (sys_pending())
            break;
        ui_msg("WIFI", "Could not connect to %s.\nCheck the password and the signal.", aps[r].ssid);
    }
    free(aps);
    free(lines);
}

/* Action: after confirmation, erase every saved network and disconnect. */
static void wifi_forget(void)
{
    if (!ui_confirm("Forget all saved networks?"))
        return;
    memset(cfg.wifi_ssid, 0, sizeof cfg.wifi_ssid);
    memset(cfg.wifi_pass, 0, sizeof cfg.wifi_pass);
    hal_wifi_leave();
    cfg_save();
}

/* Info row: how many networks are saved and the name of the most recent one. */
static void saved_info(char *buf, int n)
{
    int count = 0;

    for (int i = 0; i < N_WIFI; i++) {
        if (cfg.wifi_ssid[i][0])
            count++;
    }
    snprintf(buf, n, "%d saved%s%.24s", count, count ? ", last: " : "", count ? cfg.wifi_ssid[0] : "");
}

/* SETUP > WiFi. Redrawn every second so the status line stays current. */
void settings_page_wifi(void)
{
    const settings_item_t it[] = {
        { "WiFi", IT_TOGGLE, &cfg.wifi_on, 0, 1, NULL, wifi_toggle },
        { "Status", IT_INFO, NULL, 0, 0, NULL, NULL, wifi_info },
        { "Networks", IT_INFO, NULL, 0, 0, NULL, NULL, saved_info },
        { "Scan and connect", IT_ACTION, NULL, 0, 0, NULL, wifi_scan },
        { "Set clock from internet (NTP)", IT_TOGGLE, &cfg.ntp_on, 0, 1 },
        { "Forget saved networks", IT_ACTION, NULL, 0, 0, NULL, wifi_forget },
    };

    settings_page_run("SETUP \xE2\x80\xA2 WIFI", it, ARRAY_N(it), 1000);
}
