/* BlackDeck - Bluetooth LE on ESP-IDF (NimBLE): switching the stack on and off,
 * advertising and scanning.
 *
 * The stack is started only when Bluetooth is switched on and fully torn down when it is
 * switched off. While it runs the device advertises as connectable under the name given to
 * hal_bt_set(), offers the standard Device Information and Battery services and, if one was
 * chosen with hal_bt_link(), the service of a phone app (hal_ble_gatt.c). Anything that
 * changes the GATT table or the name restarts the stack: NimBLE cannot change them live.
 *
 * Advertisement layout (31 bytes each for the advertisement and the scan response):
 *   without a link service:  flags, Battery Service UUID, name
 *   with a link service:     flags, Battery Service UUID, the 128-bit service UUID the phone
 *                            app scans for; the name moves to the scan response, as in the
 *                            official Meshtastic firmware (NimbleBluetooth.cpp) */
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/esp/radio.h"
#ifdef CONFIG_ESP_HOSTED_HOST_FEAT_BT
#include "esp_hosted_bt_host_stack.h"
#endif
#include "hal/esp/hal_ble_i.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#define ADV_NAME_MAX      29                 /* longest name that fits a 31-byte scan response */
#define ADV_ITVL_IDLE     1600               /* advertising interval, no link service: 1 s (unit 0.625 ms) */
#define ADV_ITVL_LINK     800                /* with one: 0.5 s, so the phone app finds and reconnects fast */
#define BATTERY_SVC_UUID  0x180F
/* Largest ATT MTU: a 512-byte frame fits one read or write. The Meshtastic firmware asks for
 * the same (kPreferredBleMtu in NimbleBluetooth.cpp). */
#define ATT_MTU           517
#define SYNC_WAIT_MS      3000               /* how long a scan waits for a starting stack */

static bool bt_on;                           /* the stack is running */
static volatile bool bt_synced;              /* host and controller are in sync: the stack is usable */
static uint8_t own_addr_type;                /* address type NimBLE picked for us */
static int want_kind = BT_LINK_NONE;         /* link service asked for with hal_bt_link() */
static char adv_name[ADV_NAME_MAX + 1];      /* name being advertised, "" while off */
static hal_btdev_t *scan_out;                /* where a running scan stores its results, else NULL */
static volatile int scan_n, scan_max;        /* devices found so far / room in scan_out */

/* True while the stack is running. */
bool hal_ble_on(void)
{
    return bt_on;
}

/* Start advertising: connectable, generally discoverable. Does nothing useful (and no harm)
 * while a phone is connected or advertising is already running. */
void ble_advertise(void)
{
    static const ble_uuid16_t batt = BLE_UUID16_INIT(BATTERY_SVC_UUID);
    struct ble_hs_adv_fields adv, rsp;
    struct ble_gap_adv_params p;
    const ble_uuid128_t *link = ble_gatt_link_uuid();
    struct ble_hs_adv_fields *with_name = link ? &rsp : &adv;

    if (!bt_synced)
        return;
    memset(&adv, 0, sizeof adv);
    memset(&rsp, 0, sizeof rsp);
    adv.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    adv.uuids16 = &batt;
    adv.num_uuids16 = 1;
    adv.uuids16_is_complete = 1;
    if (link) {
        adv.uuids128 = link;
        adv.num_uuids128 = 1;
        adv.uuids128_is_complete = 1;
    }
    with_name->name = (const uint8_t *)adv_name;
    with_name->name_len = (uint8_t)strlen(adv_name);
    with_name->name_is_complete = 1;
    if (ble_gap_adv_set_fields(&adv) != 0)
        return;
    if (link && ble_gap_adv_rsp_set_fields(&rsp) != 0)
        return;
    memset(&p, 0, sizeof p);
    p.conn_mode = BLE_GAP_CONN_MODE_UND;      /* any phone may connect */
    p.disc_mode = BLE_GAP_DISC_MODE_GEN;
    p.itvl_min = p.itvl_max = link ? ADV_ITVL_LINK : ADV_ITVL_IDLE;
    ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &p, ble_conn_event, NULL);
}

/* NimBLE callback: the host is ready. Settle our address and start advertising. */
static void on_sync(void)
{
    if (ble_hs_util_ensure_addr(0) != 0 || ble_hs_id_infer_auto(0, &own_addr_type) != 0)
        return;
    bt_synced = true;
    ble_conn_synced();
    ble_advertise();
}

/* The NimBLE host task: runs the stack until nimble_port_stop(), then cleans up after itself. */
static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

/* Bring the stack up with the services for want_kind, advertising adv_name. */
static bool ble_start(void)
{
    if (nimble_port_init() != ESP_OK)
        return false;
    ble_hs_cfg.sync_cb = on_sync;
    ble_conn_setup();
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (!ble_gatt_register(want_kind)) {
        nimble_port_deinit();
        return false;
    }
    ble_svc_gap_device_name_set(adv_name);
    ble_att_set_preferred_mtu(ATT_MTU);
    bt_synced = false;
    nimble_port_freertos_init(host_task);
    bt_on = true;
    return true;
}

/* Stop the stack (dropping any connection) and release what it used. */
static void ble_stop(void)
{
    bt_on = false;
    bt_synced = false;
    if (nimble_port_stop() == 0)
        nimble_port_deinit();
    ble_conn_reset();
    ble_gatt_unregister();
#ifdef CONFIG_ESP_HOSTED_HOST_FEAT_BT
    esp_hosted_bt_host_stack_teardown();
#endif
}

/* Switch Bluetooth LE on, advertising `name` ("BlackDeck" if empty), or off. Switching on
 * while it is already on restarts the stack if the name or the link service changed.
 * Returns false if the stack could not be started. */
bool hal_bt_set(bool on, const char *name)
{
#ifdef BD_QEMU
    return !on;                               /* the emulator has no radio */
#endif
    if (!name || !*name)
        name = "BlackDeck";
    if (on && bt_on && !strncmp(name, adv_name, ADV_NAME_MAX) && ble_gatt_link_kind() == want_kind)
        return true;
    if (bt_on)
        ble_stop();
    adv_name[0] = 0;
    if (!on)
        return true;
    bd_strlcpy(adv_name, name, sizeof adv_name);
    if (!board_radio_ready())
        return false;
#ifdef CONFIG_ESP_HOSTED_HOST_FEAT_BT
    esp_hosted_bt_host_stack_cfg_t bt = ESP_HOSTED_BT_HOST_STACK_CONFIG_DEFAULT();
    if (esp_hosted_bt_host_stack_setup(&bt) != ESP_OK)
        return false;
#endif
    if (!ble_start()) {
#ifdef CONFIG_ESP_HOSTED_HOST_FEAT_BT
        esp_hosted_bt_host_stack_teardown();
#endif
        adv_name[0] = 0;
        return false;
    }
    return true;
}

/* Name being advertised, "" while Bluetooth is off. */
void hal_bt_name(char *buf, int n)
{
    bd_strlcpy(buf, adv_name, (size_t)n);
}

/* Choose the phone-app link service (BT_LINK_*). If Bluetooth is on with another one, the
 * stack restarts with the new GATT table. Returns false for an unknown kind or if the
 * restart failed. */
bool hal_bt_link(int kind)
{
    if (kind != BT_LINK_NONE && kind != BT_LINK_MESHTASTIC && kind != BT_LINK_MESHCORE)
        return false;
    want_kind = kind;
    if (!bt_on || ble_gatt_link_kind() == kind)
        return true;
    ble_stop();
    return ble_start();
}

/* NimBLE callback for every advertisement heard during a scan: add the device to scan_out,
 * or update its signal strength and name if it is already listed. */
static int on_disc(struct ble_gap_event *ev, void *arg)
{
    if (ev->type != BLE_GAP_EVENT_DISC || !scan_out)
        return 0;
    const uint8_t *a = ev->disc.addr.val;     /* little-endian on air */
    uint8_t addr[6] = { a[5], a[4], a[3], a[2], a[1], a[0] };
    struct ble_hs_adv_fields f;
    int idx = -1;
    for (int i = 0; i < scan_n; i++)
        if (!memcmp(scan_out[i].addr, addr, 6))
            idx = i;
    if (idx < 0) {                            /* new device */
        if (scan_n >= scan_max)
            return 0;
        idx = scan_n;
        memset(&scan_out[idx], 0, sizeof scan_out[idx]);
        memcpy(scan_out[idx].addr, addr, 6);
        scan_n = idx + 1;
    }
    scan_out[idx].rssi = ev->disc.rssi;
    if (ble_hs_adv_parse_fields(&f, ev->disc.data, ev->disc.length_data) == 0 && f.name && f.name_len) {
        int n = MIN((int)f.name_len, (int)sizeof scan_out[idx].name - 1);
        memcpy(scan_out[idx].name, f.name, (size_t)n);
        scan_out[idx].name[n] = 0;
        for (int i = 0; i < n; i++)           /* control characters would garble the screen */
            if ((uint8_t)scan_out[idx].name[i] < 0x20)
                scan_out[idx].name[i] = '?';
    }
    return 0;
}

/* Scan for Bluetooth LE devices for ms milliseconds (blocking). Fills devs with up to max
 * devices and returns how many, -1 if Bluetooth is off or not ready. */
int hal_bt_scan(hal_btdev_t *devs, int max, int ms)
{
    if (!bt_on)
        return -1;
    for (int waited = 0; waited < SYNC_WAIT_MS && !bt_synced; waited += 100)   /* the stack may be starting */
        vTaskDelay(pdMS_TO_TICKS(100));
    if (!bt_synced)
        return -1;
    struct ble_gap_disc_params p;
    memset(&p, 0, sizeof p);
    p.passive = 0;                            /* active: ask for scan responses (names) */
    p.filter_duplicates = 0;
    scan_n = 0;
    scan_max = max;
    scan_out = devs;
    if (ble_gap_disc(own_addr_type, ms, &p, on_disc, NULL) != 0) {
        scan_out = NULL;
        return -1;
    }
    vTaskDelay(pdMS_TO_TICKS(ms + 100));
    ble_gap_disc_cancel();
    vTaskDelay(pdMS_TO_TICKS(50));
    scan_out = NULL;
    return scan_n;
}
