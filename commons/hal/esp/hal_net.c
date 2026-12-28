/* BlackDeck - network: WiFi station + NTP. The WiFi driver is
 * started only on demand and fully torn down when switched off. (Bluetooth LE
 * lives in the hal_ble*.c files.)
 *
 * WiFi connects asynchronously: hal_wifi_join() starts the attempt, the event handler below
 * follows it (with a few retries) and hal_wifi_state() reports where it stands. */
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/esp/radio.h"
#include "hal/esp/hal_ble_i.h"

#include "esp_event.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* ------------------------------------------------------------------ wifi */
#define WIFI_MAX_RETRIES 4                   /* reconnect attempts before a join counts as failed */
#define WIFI_SCAN_MAX 24                     /* access points fetched from one scan */

static bool net_ready;                       /* netif, event loop and handlers exist (created once, kept) */
static bool wifi_on;                         /* the WiFi driver is running */
static volatile int wifi_st = WIFI_OFF;      /* WIFI_* state reported by hal_wifi_state() */
static volatile int retries;                 /* reconnect attempts used up in the current join */
static volatile bool want_conn;              /* a join is wanted: reconnect after a disconnect */
static esp_netif_t *netif;
static char cur_ssid[33], cur_ip[16];        /* network being joined; our address, "" while not connected */

/* True while WiFi or Bluetooth is on: hal_nap() then stays out of light sleep. */
bool hal_net_busy(void)
{
    return wifi_on || hal_ble_on();
}

/* WiFi / IP event handler (runs in the event loop task): tracks the connection state. */
static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        cur_ip[0] = 0;
        if (!want_conn) {                     /* we asked for it */
            wifi_st = WIFI_IDLE;
            return;
        }
        if (retries++ < WIFI_MAX_RETRIES) {
            wifi_st = WIFI_CONNECTING;
            esp_wifi_connect();
        } else {
            wifi_st = WIFI_FAILED;
            want_conn = false;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = data;
        snprintf(cur_ip, sizeof cur_ip, IPSTR, IP2STR(&ev->ip_info.ip));
        retries = 0;
        wifi_st = WIFI_CONNECTED;
    }
}

/* Switch the WiFi driver on (station mode, not connected) or off. Returns false if it could
 * not be started. */
bool hal_wifi_set(bool on)
{
#ifdef BD_QEMU
    return !on;                               /* the emulator has no radio */
#endif
    if (on == wifi_on)
        return true;
    if (on) {
        if (!board_radio_ready())
            return false;
        if (!net_ready) {
            if (esp_netif_init() != ESP_OK)
                return false;
            esp_err_t e = esp_event_loop_create_default();
            if (e != ESP_OK && e != ESP_ERR_INVALID_STATE)        /* INVALID_STATE: it exists already */
                return false;
            netif = esp_netif_create_default_wifi_sta();
            esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL);
            esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL);
            net_ready = true;
        }
        wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
        if (esp_wifi_init(&ic) != ESP_OK)
            return false;
        esp_wifi_set_storage(WIFI_STORAGE_RAM);                   /* IDF stores no credentials in flash */
        esp_wifi_set_mode(WIFI_MODE_STA);
        if (esp_wifi_start() != ESP_OK) {
            esp_wifi_deinit();
            return false;
        }
        esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
        wifi_on = true;
        wifi_st = WIFI_IDLE;
    } else {
        want_conn = false;
        esp_wifi_disconnect();
        esp_wifi_stop();
        esp_wifi_deinit();
        wifi_on = false;
        wifi_st = WIFI_OFF;
        cur_ip[0] = 0;
    }
    return true;
}

/* Scan for access points (blocks for a few seconds). Fills aps with up to max networks,
 * strongest first, one entry per name. Returns how many, -1 on error or if WiFi is off. */
int hal_wifi_scan(hal_ap_t *aps, int max)
{
    if (!wifi_on)
        return -1;
    if (wifi_st == WIFI_CONNECTING) {         /* a scan cannot run during a connection attempt */
        want_conn = false;
        esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (esp_wifi_scan_start(NULL, true) != ESP_OK)
        return -1;
    uint16_t n = WIFI_SCAN_MAX;
    wifi_ap_record_t *rec = calloc(n, sizeof *rec);
    if (!rec) {
        esp_wifi_clear_ap_list();
        return -1;
    }
    if (esp_wifi_scan_get_ap_records(&n, rec) != ESP_OK) {
        free(rec);
        return -1;
    }
    int out = 0;
    for (int i = 0; i < n && out < max; i++) {            /* sorted by signal; drop duplicates */
        bool dup = false;
        for (int k = 0; k < out; k++)
            if (!strcmp(aps[k].ssid, (const char *)rec[i].ssid))
                dup = true;
        if (dup)
            continue;
        bd_strlcpy(aps[out].ssid, (const char *)rec[i].ssid, sizeof aps[out].ssid);
        aps[out].rssi = rec[i].rssi;
        aps[out].secure = rec[i].authmode != WIFI_AUTH_OPEN;
        out++;
    }
    free(rec);
    return out;
}

/* Start connecting to the network ssid with password pass. Returns at once: true if the
 * attempt was started; follow it with hal_wifi_state(). */
bool hal_wifi_join(const char *ssid, const char *pass)
{
    if (!wifi_on)
        return false;
    wifi_config_t wc;
    memset(&wc, 0, sizeof wc);
    bd_strlcpy((char *)wc.sta.ssid, ssid, sizeof wc.sta.ssid);
    bd_strlcpy((char *)wc.sta.password, pass, sizeof wc.sta.password);
    wc.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;           /* with several access points, */
    wc.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;       /* pick the strongest */
    want_conn = false;
    esp_wifi_disconnect();
    if (esp_wifi_set_config(WIFI_IF_STA, &wc) != ESP_OK)
        return false;
    bd_strlcpy(cur_ssid, ssid, sizeof cur_ssid);
    retries = 0;
    want_conn = true;
    wifi_st = WIFI_CONNECTING;
    if (esp_wifi_connect() != ESP_OK) {
        want_conn = false;
        wifi_st = WIFI_FAILED;
        return false;
    }
    return true;
}

/* Disconnect from the current network (WiFi stays on). */
void hal_wifi_leave(void)
{
    if (!wifi_on)
        return;
    want_conn = false;
    esp_wifi_disconnect();
    wifi_st = WIFI_IDLE;
}

/* Current WIFI_* state. */
int hal_wifi_state(void)
{
    return wifi_st;
}

/* Details of the current connection: network name (sn bytes), our IP address as text (in
 * bytes) and the signal strength in dBm. Empty strings and 0 while not connected. */
void hal_wifi_info(char *ssid, int sn, char *ip, int in, int *rssi)
{
    wifi_ap_record_t ap;
    bool c = wifi_st == WIFI_CONNECTED;
    bd_strlcpy(ssid, c ? cur_ssid : "", (size_t)sn);
    bd_strlcpy(ip, c ? cur_ip : "", (size_t)in);
    *rssi = (c && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) ? ap.rssi : 0;
}

/* Start (or restart) fetching the time from pool.ntp.org; the system clock is set in the
 * background when an answer arrives. */
void hal_ntp_start(void)
{
    if (esp_sntp_enabled()) {
        esp_sntp_restart();
        return;
    }
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_init();
}
